/*
 * health_hrm.c
 *
 * VC930x heart-rate / SpO2 acquisition service, ported from the C18
 * reference (module/vcxx/vc930x + hub_vc930x): VC930x on I2C1 (P1_0/P1_1,
 * address 0x33), INT on P0_1, RC06 kernel algorithm fed with 25 Hz PPG and
 * matching accel motion from health_worker.
 *
 * Policy follows the watch health_hrm shape: a private task performs a first
 * spot measurement shortly after boot, repeats every five minutes, and also
 * answers on-demand start/stop requests from EVT_HEALTH_MEASURE_REQ.
 */

#include "health_hrm.h"
#include "app_health_internal.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"
#include "app_pinch.h"

#include "posix.h"
#include "posix_port.h"
#include "ioctls/posix_ioctl_i2c.h"

#include "rtl876x_gpio.h"
#include "rtl876x_pinmux.h"
#include "rtl876x_rcc.h"

#include "algo.h"
#include "driver_vc930x_common.h"
#include "driver_vc930x_config.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <os_sched.h>
#include <os_sync.h>
#include <os_task.h>

APP_LOG_MODULE_REGISTER(health_hrm);

#define HRM_I2C_DEV_PATH        "/dev/i2c1"
#define HRM_I2C_ADDR            0x33u
#define HRM_CHIP_ID             0x2Bu
#define HRM_DRIVER_VERSION      0x30u
#define HRM_INT_PIN             P0_1   /* J1-21 TP_INT -> P0_1 */
#define HRM_INT_IRQ             GPIO1_IRQn

#define HRM_TASK_STACK          3072u
#define HRM_TASK_PRIO           2u
#define HRM_ALGO_HZ             25u
#define HRM_GAP_MS              40u
#define HRM_FIFO_FALLBACK_MS    1500u
#define HRM_FIRST_SPOT_MS       5000u
#define HRM_SPOT_PERIOD_MS      (5u * 60u * 1000u)
#define HRM_SPOT_WINDOW_MS      60000u
#define HRM_SPOT_SETTLE_MS      15000u

/* The driver reports "worn" until several polls disagree; trust it only
 * after it has had time to settle. */
#define HRM_WEAR_SETTLE_POLLS   3u

typedef struct
{
    int x;
    int y;
    int z;
} hrm_motion_t;

/* Vendor kernel hooks; ms tick keeps the auto clock check functional. */
unsigned int VC930x_USER_API_CPUTICK_MAX = 0xFFFFFFu;
unsigned int VC930x_USER_API_CPUTICK_FRQ = 1000u;

static posix_fd_t s_i2c_fd = POSIX_FD_NULL;
static uint8_t s_write_buf[260u];
static uint32_t s_int_pin;
static void *s_task;

static volatile bool s_suspended;
static volatile bool s_hr_requested;
static volatile bool s_stop_hr;
static volatile bool s_continuous;   /* PPG kept on for pinch inference */
static app_health_hrm_state_t s_state;
static uint32_t s_next_hr_ms;
static uint32_t s_next_probe_ms;

static bool time_reached(uint32_t now, uint32_t due)
{
    return (int32_t)(now - due) >= 0;
}

static unsigned int vc930x_tick(void)
{
    return (unsigned int)(uint32_t)os_sys_time_get();
}

/* Called by the RC06 algorithm archive to read sensor registers directly.
 * The reference accepts 0x30/0x33 but always talks to the VC930x at 0x33. */
int vcare_read_register_common(unsigned char address, unsigned char reg,
                               unsigned char *data, unsigned short size)
{
    if ((address != 0x30u && address != HRM_I2C_ADDR) ||
        s_i2c_fd == POSIX_FD_NULL || data == NULL || size == 0u)
    {
        return -1;
    }
    posix_i2c_msg_t msg =
    {
        .addr    = HRM_I2C_ADDR,
        .reg     = reg,
        .reg_len = 1u,
        .buf     = data,
        .len     = size,
    };
    return posix_ioctl(s_i2c_fd, POSIX_I2C_IOCTL_READ_REG, &msg) == POSIX_OK
           ? 0 : -1;
}

/* The C18 reference does not persist factory calibration in this product. */
void vc930x_user_driver_param_save(VC930xDriver *driver)
{
    (void)driver;
}

void vc930x_user_driver_param_load(VC930xDriver *driver)
{
    (void)driver;
}

static int vc930x_i2c_read(unsigned char reg, unsigned char *data,
                           unsigned short size)
{
    if (s_i2c_fd == POSIX_FD_NULL || data == NULL || size == 0u)
    {
        return -1;
    }
    posix_i2c_msg_t msg =
    {
        .addr    = HRM_I2C_ADDR,
        .reg     = reg,
        .reg_len = 1u,
        .buf     = data,
        .len     = size,
    };
    return posix_ioctl(s_i2c_fd, POSIX_I2C_IOCTL_READ_REG, &msg) == POSIX_OK
           ? 0 : -1;
}

static int vc930x_i2c_write(unsigned char reg, unsigned char *data,
                            unsigned short size)
{
    if (s_i2c_fd == POSIX_FD_NULL || (size_t)size + 1u > sizeof(s_write_buf))
    {
        return -1;
    }
    s_write_buf[0] = reg;
    if (data != NULL && size > 0u)
    {
        memcpy(&s_write_buf[1], data, size);
    }
    posix_i2c_msg_t msg =
    {
        .addr    = HRM_I2C_ADDR,
        .reg_len = 0u,
        .buf     = s_write_buf,
        .len     = (size_t)size + 1u,
    };
    return posix_ioctl(s_i2c_fd, POSIX_I2C_IOCTL_RAW_WRITE, &msg) == POSIX_OK
           ? 0 : -1;
}

static int hrm_bus_open(void)
{
    if (s_i2c_fd != POSIX_FD_NULL)
    {
        return 0;
    }

    (void)posix_port_init_all();
    s_i2c_fd = posix_open(HRM_I2C_DEV_PATH);
    if (s_i2c_fd == POSIX_FD_NULL)
    {
        APP_LOGE("open %s failed", TRACE_STRING(HRM_I2C_DEV_PATH));
        return -ENODEV;
    }

    /* The C18 reference configures I2C1 at 100 kHz for the VC930x. */
    posix_i2c_config_t cfg =
    {
        .speed_hz = 100000u,
        .addr_bits = POSIX_I2C_ADDR_7BIT,
    };
    if (posix_ioctl(s_i2c_fd, POSIX_I2C_IOCTL_SET_CONFIG, &cfg) != POSIX_OK)
    {
        (void)posix_close(s_i2c_fd);
        s_i2c_fd = POSIX_FD_NULL;
        return -EIO;
    }
    return 0;
}

static bool hrm_probe(void)
{
    uint8_t id[2] = {0};
    return vc930x_i2c_read(0x00u, id, 2u) == 0 &&
           id[0] == HRM_CHIP_ID && id[1] == HRM_DRIVER_VERSION;
}

static void hrm_int_init(void)
{
    RCC_PeriphClockCmd(APBPeriph_GPIO, APBPeriph_GPIO_CLOCK, ENABLE);

    s_int_pin = GPIO_GetPin(HRM_INT_PIN);
    Pad_Config(HRM_INT_PIN, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_DISABLE, PAD_OUT_HIGH);
    Pinmux_Config(HRM_INT_PIN, DWGPIO);

    GPIO_InitTypeDef gpio;
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin = s_int_pin;
    gpio.GPIO_Mode = GPIO_Mode_IN;
    gpio.GPIO_ITCmd = ENABLE;
    gpio.GPIO_ITTrigger = GPIO_INT_Trigger_EDGE;
    gpio.GPIO_ITPolarity = GPIO_INT_POLARITY_ACTIVE_HIGH;
    GPIO_Init(&gpio);

    /* Poll the edge latch instead of installing a GPIO IRQ handler. */
    NVIC_DisableIRQ(HRM_INT_IRQ);
    GPIO_ClearINTPendingBit(s_int_pin);
    GPIO_INTConfig(s_int_pin, ENABLE);
    GPIO_MaskINTConfig(s_int_pin, DISABLE);
}

static void set_error(int error)
{
    const uint32_t key = os_lock();
    s_state.last_error = error;
    if (error != 0)
    {
        s_state.hr_valid = false;
        s_state.bpm = 0u;
        s_state.hr_sample_ms = 0u;
    }
    os_unlock(key);
}

static void set_measuring(bool measuring)
{
    const uint32_t key = os_lock();
    s_state.hr_measuring = measuring;
    os_unlock(key);
}

static void publish_hr(uint8_t bpm, bool valid)
{
    const uint32_t now = (uint32_t)os_sys_time_get();
    const uint32_t key = os_lock();
    const bool changed = s_state.hr_valid != valid ||
                         (valid && s_state.bpm != bpm);
    s_state.hr_valid = valid;
    s_state.bpm = valid ? bpm : 0u;
    s_state.hr_sample_ms = valid ? now : 0u;
    os_unlock(key);

    if (changed && valid)
    {
        (void)app_event_publish(EVT_HEALTH_HR_UPDATED, &bpm, sizeof(bpm));
    }
}

static void set_wear(bool known, bool worn)
{
    const uint32_t key = os_lock();
    s_state.wear_known = known;
    s_state.worn = known ? worn : false;
    os_unlock(key);
}

static int hrm_sensor_start(void)
{
    if (s_state.sensor_present && s_i2c_fd != POSIX_FD_NULL)
    {
        /* Probe every session: the sensor may have been hot-plugged. */
        if (!hrm_probe())
        {
            const uint32_t key = os_lock();
            s_state.sensor_present = false;
            os_unlock(key);
            set_error(-ENODEV);
            return -ENODEV;
        }
    }

    VC930x_USER_API_CPUTICK_MAX = 0xFFFFFFu;
    VC930x_USER_API_CPUTICK_FRQ = 1000u;
    driver_vc930x_register_communication(vc930x_i2c_read, vc930x_i2c_write,
                                         vc930x_tick);
    driver_vc930x_register_debug(NULL, NULL, NULL);
    const int rc = driver_vc930x_init(vc930x_match_mode_config(VCARE_PPGMODE_HR0));
    if (rc != 0)
    {
        (void)driver_vc930x_stop();
        return -EIO;
    }
    algo_init();
    return 0;
}

static void hrm_sensor_stop(void)
{
    driver_vc930x_register_communication(vc930x_i2c_read, vc930x_i2c_write, NULL);
    (void)driver_vc930x_stop();
}

static void hrm_process_ppg(uint32_t end_ms, bool *trained, uint32_t *phase,
                            uint32_t *first_valid_ms, uint32_t *wear_polls)
{
    VC930xDriver *drv = driver_vc930x_get_hdl();
    const int rc = driver_vc930x_interrupt();
    const bool fifo_error = drv->fifo_error_flag != 0u;
    const bool good = (rc == 0) && !fifo_error;
    const uint8_t count = drv->fifo_valid ? drv->fifo_sigframe_num : 0u;
    const uint32_t rate_hz = drv->ppg_div ? 20000u / drv->ppg_div : 0u;
    const bool worn = drv->wear_info.wear_status == VCARE_WEAR_STATUS_HOLD;

    /* Pinch inference consumes the PPG waveform regardless of the HR
     * wear/quality gate: the model gets the raw sample stream and its own
     * window normalisation. */
    if (good && count > 0u && rate_hz > 0u)
    {
        for (uint8_t i = 0u; i < count; i++)
        {
            const uint32_t sample_ms =
                end_ms - (uint32_t)(count - 1u - i) * 1000u / rate_hz;
            app_pinch_feed_ppg(driver_vc930x_get_sigppg(0, i), sample_ms);
        }
    }

    if (wear_polls != NULL)
    {
        (*wear_polls)++;
        if (*wear_polls >= HRM_WEAR_SETTLE_POLLS)
        {
            set_wear(true, worn);
        }
    }
    if (!good || !worn)
    {
        if (*trained)
        {
            algo_init();
            *trained = false;
            *phase = 0u;
        }
        publish_hr(0u, false);
    }
    else if (count > 0u && rate_hz >= HRM_ALGO_HZ)
    {
        bool fed = false;
        for (uint8_t i = 0u; i < count; i++)
        {
            const uint32_t sample_ms =
                end_ms - (uint32_t)(count - 1u - i) * 1000u / rate_hz;
            int16_t accel[3];
            if (!health_worker_get_motion(sample_ms, accel))
            {
                continue;
            }

            const hrm_motion_t motion =
            {
                .x = accel[0] / 2,   /* 512 LSB/g -> 256 LSB/g */
                .y = accel[1] / 2,
                .z = accel[2] / 2,
            };
            driver_vc930x_updata_acce_wear_status(motion.x, motion.y, motion.z);

            *phase += HRM_ALGO_HZ;
            if (*phase >= rate_hz)
            {
                *phase -= rate_hz;
                AlgoInputData_t input =
                {
                    .axes = { motion.x, motion.y, motion.z },
                    .ppgSample = (int)(driver_vc930x_get_sigppg(0, i) / 64u),
                };
                algo_input(&input, HRM_GAP_MS, SPORT_TYPE_NORMAL, 1, 0);
                fed = true;
                *trained = true;
            }
        }

        if (fed)
        {
            AlgoOutputData_t out = {0};
            algo_output(&out);
            driver_vc930x_updata_algo_wear_status(out.surfaceDetect == 1);
            const bool valid = out.hrData > 0 && out.hrData <= 255 &&
                               out.reliability > 0 && out.surfaceDetect != 1;
            if (valid)
            {
                publish_hr((uint8_t)out.hrData, true);
                if (*first_valid_ms == 0u)
                {
                    *first_valid_ms = end_ms;
                }
            }
            else if (*first_valid_ms != 0u)
            {
                publish_hr(0u, false);
            }
        }
    }

    (void)driver_vc930x_interrupt_sync_complete();
}

static void hr_spot(void)
{
    if (hrm_sensor_start() != 0)
    {
        const uint32_t key = os_lock();
        s_state.sensor_present = false;
        os_unlock(key);
        set_error(-EIO);
        APP_LOGW("VC930x start failed");
        return;
    }

    set_measuring(true);
    set_error(0);
    set_wear(false, false);
    APP_LOGI("HR spot started");

    const uint32_t started_ms = (uint32_t)os_sys_time_get();
    uint32_t last_ppg_ms = started_ms;
    uint32_t first_valid_ms = 0u;
    uint32_t phase = 0u;
    uint32_t wear_polls = 0u;
    bool trained = false;

    while (!s_suspended && !s_stop_hr)
    {
        const uint32_t now = (uint32_t)os_sys_time_get();
        if (!s_continuous &&
            ((uint32_t)(now - started_ms) >= HRM_SPOT_WINDOW_MS ||
             (first_valid_ms != 0u &&
              now - first_valid_ms >= HRM_SPOT_SETTLE_MS)))
        {
            break;
        }

        if (GPIO_GetINTStatus(s_int_pin) == SET ||
            (uint32_t)(now - last_ppg_ms) >= HRM_FIFO_FALLBACK_MS)
        {
            GPIO_ClearINTPendingBit(s_int_pin);
            last_ppg_ms = now;
            hrm_process_ppg(now, &trained, &phase, &first_valid_ms,
                            &wear_polls);
        }
        os_delay(10u);
    }

    hrm_sensor_stop();
    if (first_valid_ms == 0u)
    {
        publish_hr(0u, false);
    }
    set_wear(false, false);
    set_measuring(false);
    s_stop_hr = false;
    s_next_hr_ms = (uint32_t)os_sys_time_get() + HRM_SPOT_PERIOD_MS;
    APP_LOGI("HR spot stopped");
}

static void hrm_task(void *param)
{
    (void)param;
    (void)hrm_bus_open();
    hrm_int_init();
    s_next_hr_ms = (uint32_t)os_sys_time_get() + HRM_FIRST_SPOT_MS;
    s_next_probe_ms = 0u;

    for (;;)
    {
        if (s_suspended)
        {
            s_hr_requested = false;
            s_stop_hr = false;
            os_delay(200u);
            continue;
        }

        /* A stop request with no spot in flight applies to nothing; clear it
         * so the next scheduled spot is not aborted immediately. */
        s_stop_hr = false;

        if (s_i2c_fd == POSIX_FD_NULL)
        {
            (void)hrm_bus_open();
            if (s_i2c_fd == POSIX_FD_NULL)
            {
                os_delay(5000u);
                continue;
            }
        }

        uint32_t now = (uint32_t)os_sys_time_get();
        uint32_t key = os_lock();
        bool present = s_state.sensor_present;
        os_unlock(key);

        if (!present && time_reached(now, s_next_probe_ms))
        {
            present = hrm_probe();
            key = os_lock();
            s_state.sensor_present = present;
            os_unlock(key);
            if (present)
            {
                DBG_DIRECT("health: VC930x present");
            }
            else
            {
                DBG_DIRECT("health: VC930x not present");
                s_next_probe_ms = now + 5000u;
            }
        }

        if (!present)
        {
            s_next_hr_ms = now + 30000u;
            os_delay(500u);
            continue;
        }

        if (s_hr_requested || s_continuous || time_reached(now, s_next_hr_ms))
        {
            s_hr_requested = false;
            hr_spot();
            continue;
        }

        os_delay(200u);
    }
}

int health_hrm_start(void)
{
    set_wear(false, false);
    if (!os_task_create(&s_task, "health_hrm", hrm_task, NULL,
                        HRM_TASK_STACK, HRM_TASK_PRIO))
    {
        APP_LOGE("health_hrm task creation failed");
        return -ENOMEM;
    }
    return 0;
}

void health_hrm_set_suspended(bool suspended)
{
    s_suspended = suspended;
    if (suspended)
    {
        s_stop_hr = true;
    }
}

void health_hrm_set_continuous(bool continuous)
{
    s_continuous = continuous;
}

void health_hrm_start_heart_rate(void)
{
    /* A result from before this request must not read as the new one. */
    publish_hr(0u, false);
    s_hr_requested = true;
}

void health_hrm_stop_heart_rate(void)
{
    s_stop_hr = true;
    s_hr_requested = false;
}

void health_hrm_get_state(app_health_hrm_state_t *out)
{
    if (out == NULL)
    {
        return;
    }
    const uint32_t key = os_lock();
    *out = s_state;
    os_unlock(key);
}
