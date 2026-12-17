/*
 * POSIX PWM device (/dev/pwm0) on the RTL8762D TIM2 peripheral.
 *
 * Channel 0 is the C18 motor control net (P3_5 / MOT_EN).  TIM2 runs from
 * the 10 MHz divided clock (40 MHz / 4), and the period/duty are programmed
 * as a high/low count pair.  The motor driver builds on this device rather
 * than touching the timer registers itself.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <trace.h>

#include "posix.h"
#include "ioctls/posix_ioctl_pwm.h"

#include "rtl876x_pinmux.h"
#include "rtl876x_rcc.h"
#include "rtl876x_tim.h"

#include "posix_port_internal.h"

#define PWM_DEV_PATH        "/dev/pwm0"
#define PWM_FD_MAX          4
#define PWM_CHANNEL_COUNT   1

#define PWM_PIN             P3_5
#define PWM_PIN_FUNC        timer_pwm2
#define PWM_TIM             TIM2
#define PWM_TIMER_HZ        10000000u   /* 40 MHz / 4 */
#define PWM_COUNTS_PER_US   (PWM_TIMER_HZ / 1000000u)
#define PWM_PERIOD_MIN      2u
#define PWM_PERIOD_MAX      0xFFFFFFFFu

typedef struct
{
    bool     in_use;
    bool     running;
    int      channel;
    uint32_t period_counts;
    uint32_t pulse_counts;
    uint8_t  polarity;
} pwm_file_t;

static pwm_file_t s_files[PWM_FD_MAX];
static char       s_priv;
static bool       s_hw_ready;
static bool       s_registered;

static void pwm_park_off(uint8_t polarity)
{
    Pinmux_Config(PWM_PIN, IDLE_MODE);
    if (polarity == POSIX_PWM_POLARITY_INVERTED)
    {
        Pad_Config(PWM_PIN, PAD_SW_MODE, PAD_IS_PWRON, PAD_PULL_UP,
                   PAD_OUT_ENABLE, PAD_OUT_HIGH);
    }
    else
    {
        Pad_Config(PWM_PIN, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_DOWN,
                   PAD_OUT_DISABLE, PAD_OUT_LOW);
    }
}

static void pwm_hw_init(void)
{
    if (s_hw_ready)
    {
        return;
    }

    RCC_PeriphClockCmd(APBPeriph_TIMER, APBPeriph_TIMER_CLOCK, ENABLE);
    TIM_Cmd(PWM_TIM, DISABLE);
    pwm_park_off(POSIX_PWM_POLARITY_NORMAL);
    s_hw_ready = true;
}

static void pwm_program(const pwm_file_t *f, bool enable)
{
    TIM_Cmd(PWM_TIM, DISABLE);

    uint32_t period = f->period_counts;
    if (period < PWM_PERIOD_MIN)
    {
        period = PWM_PERIOD_MIN;
    }

    uint32_t pulse = f->pulse_counts;
    if (pulse > period)
    {
        pulse = period;
    }
    if (!enable || pulse == 0u)
    {
        pwm_park_off(f->polarity);
        return;
    }

    uint32_t on_counts = pulse;
    uint32_t off_counts = period - pulse;
    if (f->polarity == POSIX_PWM_POLARITY_INVERTED)
    {
        const uint32_t tmp = on_counts;
        on_counts = off_counts;
        off_counts = tmp;
    }

    TIM_TimeBaseInitTypeDef init;
    TIM_StructInit(&init);
    init.TIM_Mode           = TIM_Mode_UserDefine;
    init.TIM_PWM_En         = PWM_ENABLE;
    init.TIM_PWM_High_Count = on_counts ? on_counts - 1u : 0u;
    init.TIM_PWM_Low_Count  = off_counts ? off_counts - 1u : 0u;
    init.TIM_SOURCE_DIV     = TIM_CLOCK_DIVIDER_4;
    TIM_TimeBaseInit(PWM_TIM, &init);

    if (f->polarity == POSIX_PWM_POLARITY_INVERTED)
    {
        Pad_Config(PWM_PIN, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_UP,
                   PAD_OUT_DISABLE, PAD_OUT_LOW);
    }
    else
    {
        Pad_Config(PWM_PIN, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_NONE,
                   PAD_OUT_ENABLE, PAD_OUT_LOW);
    }
    Pinmux_Config(PWM_PIN, PWM_PIN_FUNC);
    TIM_Cmd(PWM_TIM, ENABLE);
}

static int pwm_resolve_channel(const pwm_file_t *f, int channel)
{
    const int ch = (channel >= 0) ? channel : f->channel;
    return (ch >= 0 && ch < PWM_CHANNEL_COUNT) ? ch : -1;
}

static uint32_t pwm_period_from_config(const pwm_file_t *f,
                                       const posix_pwm_config_t *cfg,
                                       bool *valid)
{
    *valid = true;
    if (cfg->period_us > 0u)
    {
        const uint64_t counts = (uint64_t)cfg->period_us * PWM_COUNTS_PER_US;
        return (counts > PWM_PERIOD_MAX) ? PWM_PERIOD_MAX : (uint32_t)counts;
    }
    if (cfg->freq_hz > 0u)
    {
        uint32_t counts = PWM_TIMER_HZ / cfg->freq_hz;
        if (counts < PWM_PERIOD_MIN)
        {
            counts = PWM_PERIOD_MIN;
        }
        return counts;
    }
    *valid = false;
    return f->period_counts;
}

static uint32_t pwm_pulse_from_config(const posix_pwm_config_t *cfg,
                                      uint32_t period)
{
    if (cfg->pulse_us > 0u)
    {
        const uint64_t counts = (uint64_t)cfg->pulse_us * PWM_COUNTS_PER_US;
        return (counts > period) ? period : (uint32_t)counts;
    }

    float duty = cfg->duty_cycle;
    if (duty < 0.0f)
    {
        duty = 0.0f;
    }
    if (duty > 1.0f)
    {
        duty = 1.0f;
    }
    const uint32_t pulse = (uint32_t)((float)period * duty + 0.5f);
    return (pulse > period) ? period : pulse;
}

static void *pwm_open(void *drv_data, const char *path)
{
    (void)drv_data;

    int channel = 0;
    const char *suffix = strstr(path, "/ch");
    if (suffix != NULL)
    {
        channel = atoi(suffix + 3);
    }
    if (channel < 0 || channel >= PWM_CHANNEL_COUNT)
    {
        return POSIX_OPEN_ERR;
    }

    pwm_file_t *file = NULL;
    for (int i = 0; i < PWM_FD_MAX; i++)
    {
        if (!s_files[i].in_use)
        {
            file = &s_files[i];
            break;
        }
    }
    if (file == NULL)
    {
        return POSIX_OPEN_ERR;
    }

    pwm_hw_init();

    memset(file, 0, sizeof(*file));
    file->in_use        = true;
    file->channel       = channel;
    file->period_counts = PWM_TIMER_HZ / 1000u;   /* 1 kHz default */
    file->pulse_counts  = 0u;
    file->polarity      = POSIX_PWM_POLARITY_NORMAL;
    return file;
}

static int pwm_close(void *drv_data, void *file_priv)
{
    (void)drv_data;
    pwm_file_t *file = (pwm_file_t *)file_priv;
    if (file == NULL)
    {
        return POSIX_ERR_INVAL;
    }
    if (file->running)
    {
        file->running = false;
        pwm_program(file, false);
    }
    file->in_use = false;
    return POSIX_OK;
}

static posix_ssize_t pwm_read(void *drv_data, void *file_priv,
                              void *buf, size_t count)
{
    (void)drv_data;
    (void)file_priv;
    (void)buf;
    (void)count;
    return POSIX_ERR_NOSUPP;
}

static posix_ssize_t pwm_write(void *drv_data, void *file_priv,
                               const void *buf, size_t count)
{
    (void)drv_data;
    (void)file_priv;
    (void)buf;
    (void)count;
    return POSIX_ERR_NOSUPP;
}

static int pwm_ioctl(void *drv_data, void *file_priv,
                     unsigned long cmd, void *arg)
{
    (void)drv_data;
    pwm_file_t *file = (pwm_file_t *)file_priv;
    if (file == NULL)
    {
        return POSIX_ERR_INVAL;
    }

    switch (cmd)
    {
    case POSIX_PWM_IOCTL_SET_CONFIG:
        {
            if (arg == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            const posix_pwm_config_t *cfg = (const posix_pwm_config_t *)arg;
            const int channel = pwm_resolve_channel(file, cfg->channel);
            if (channel < 0)
            {
                return POSIX_ERR_INVAL;
            }
            bool valid = false;
            const uint32_t period = pwm_period_from_config(file, cfg, &valid);
            if (!valid)
            {
                return POSIX_ERR_INVAL;
            }
            file->channel       = channel;
            file->period_counts = period;
            file->pulse_counts  = pwm_pulse_from_config(cfg, period);
            file->polarity      = (cfg->polarity == POSIX_PWM_POLARITY_INVERTED)
                                  ? POSIX_PWM_POLARITY_INVERTED
                                  : POSIX_PWM_POLARITY_NORMAL;
            if (file->running)
            {
                pwm_program(file, true);
            }
            return POSIX_OK;
        }

    case POSIX_PWM_IOCTL_SET_DUTY:
        {
            if (arg == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            const posix_pwm_config_t *cfg = (const posix_pwm_config_t *)arg;
            const int channel = pwm_resolve_channel(file, cfg->channel);
            if (channel < 0)
            {
                return POSIX_ERR_INVAL;
            }
            file->channel = channel;
            file->pulse_counts = pwm_pulse_from_config(cfg, file->period_counts);
            if (file->running)
            {
                pwm_program(file, true);
            }
            return POSIX_OK;
        }

    case POSIX_PWM_IOCTL_SET_PULSE:
        {
            if (arg == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            const posix_pwm_config_t *cfg = (const posix_pwm_config_t *)arg;
            const int channel = pwm_resolve_channel(file, cfg->channel);
            if (channel < 0)
            {
                return POSIX_ERR_INVAL;
            }
            file->channel = channel;
            file->pulse_counts = pwm_pulse_from_config(cfg, file->period_counts);
            if (file->running)
            {
                pwm_program(file, true);
            }
            return POSIX_OK;
        }

    case POSIX_PWM_IOCTL_START:
        {
            const int requested = (arg != NULL) ? *(const int *)arg : -1;
            const int channel = pwm_resolve_channel(file, requested);
            if (channel < 0)
            {
                return POSIX_ERR_INVAL;
            }
            file->channel = channel;
            file->running = true;
            pwm_program(file, true);
            return POSIX_OK;
        }

    case POSIX_PWM_IOCTL_STOP:
        {
            const int requested = (arg != NULL) ? *(const int *)arg : -1;
            const int channel = pwm_resolve_channel(file, requested);
            if (channel < 0)
            {
                return POSIX_ERR_INVAL;
            }
            file->channel = channel;
            file->running = false;
            pwm_program(file, false);
            return POSIX_OK;
        }

    case POSIX_PWM_IOCTL_CAPTURE_START:
    case POSIX_PWM_IOCTL_CAPTURE_STOP:
        return POSIX_ERR_NOSUPP;

    default:
        return POSIX_ERR_NOSUPP;
    }
}

static const posix_driver_ops_t s_pwm_ops =
{
    .open  = pwm_open,
    .close = pwm_close,
    .read  = pwm_read,
    .write = pwm_write,
    .ioctl = pwm_ioctl,
};

void posix_port_pwm_init(void)
{
    if (s_registered)
    {
        return;
    }
    if (posix_device_register(PWM_DEV_PATH, &s_pwm_ops, &s_priv) != POSIX_OK)
    {
        APP_PRINT_ERROR0("posix: pwm device register failed");
        return;
    }
    s_registered = true;
}
