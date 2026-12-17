/*
 * app_health.c
 *
 * Six-axis sensor (LSM6DSO on I2C0, addr 0x6B) of the C18 screenless band
 * plus the tap ("click") virtual key.
 *
 * The LSM6DSO is polled at 26 Hz from an OS timer.  Accelerometer samples
 * are converted to 512 LSB/g and fed to the C18 double-tap classifier
 * (gsensor_double_tap.h); gyro data stays in its native 8.75 mdps/LSB.
 * Every sample is published as EVT_IMU_SAMPLE, taps as EVT_IMU_TAP.
 */
#include "app_health.h"
#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"

#include "gsensor_double_tap.h"

#include "posix.h"
#include "ioctls/posix_ioctl_i2c.h"
#include "posix_port.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <os_timer.h>

APP_LOG_MODULE_REGISTER(app_health);

#define IMU_I2C_DEV_PATH    "/dev/i2c0"
#define IMU_I2C_ADDR        0x6Bu        /* LSM6DSO, SA0 = 0 */

#define IMU_REG_WHO_AM_I    0x0Fu
#define IMU_REG_CTRL1_XL    0x10u
#define IMU_REG_CTRL2_G     0x11u
#define IMU_REG_CTRL3_C     0x12u
#define IMU_REG_STATUS      0x1Eu
#define IMU_REG_OUTX_L_G    0x22u
#define IMU_REG_OUTX_L_A    0x28u

#define IMU_WHO_AM_I        0x6Cu
#define IMU_CTRL3_VALUE     0x44u        /* BDU + IF_INC */
#define IMU_CTRL1_26HZ_4G   0x28u        /* ODR_XL = 26 Hz, FS_XL = +/-4 g */
#define IMU_CTRL2_26HZ_250  0x20u        /* ODR_G  = 26 Hz, FS_G  = +/-250 dps */

#define IMU_POLL_MS         40u          /* ~26 Hz */
#define IMU_POLL_PERIOD_US  40000u
#define IMU_TIMER_ID        1u
#define IMU_STATUS_XLDA     0x01u
#define IMU_STATUS_GDA      0x02u
#define IMU_LOG_EVERY_N     26u          /* ~1 s */

#define HEALTH_RSP_LEN      26u          /* EVT_HEALTH_DATA_RSP layout */

static posix_fd_t s_i2c_fd = POSIX_FD_NULL;
static void      *s_timer;

static bool     s_accel_valid;
static bool     s_gyro_valid;
static int16_t  s_accel[3];              /* 512 LSB/g */
static int16_t  s_gyro[3];               /* 8.75 mdps/LSB */

static T_GDT_CONTEXT s_tap_ctx;
static uint16_t      s_sample_count;

static int16_t imu_le16(const uint8_t *p)
{
    return (int16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

/* LSM6DSO +/-4 g is 122 ug/LSB; round to the 512 LSB/g scale the algorithm
 * and the double-tap classifier expect (same conversion as the C18 hub). */
static int16_t imu_accel_to_512(int16_t raw)
{
    const int32_t scaled = (int32_t)raw * 7808;
    return (int16_t)((scaled + (scaled < 0 ? -62500 : 62500)) / 125000);
}

static int imu_write_reg(uint8_t reg, uint8_t value)
{
    posix_i2c_msg_t msg =
    {
        .addr    = IMU_I2C_ADDR,
        .reg     = reg,
        .reg_len = 1u,
        .buf     = &value,
        .len     = 1u,
    };
    return posix_ioctl(s_i2c_fd, POSIX_I2C_IOCTL_WRITE_REG, &msg);
}

static int imu_read_reg(uint8_t reg, uint8_t *buf, size_t len)
{
    posix_i2c_msg_t msg =
    {
        .addr    = IMU_I2C_ADDR,
        .reg     = reg,
        .reg_len = 1u,
        .buf     = buf,
        .len     = len,
    };
    return posix_ioctl(s_i2c_fd, POSIX_I2C_IOCTL_READ_REG, &msg);
}

static int imu_open_and_configure(void)
{
    posix_port_init_all();
    s_i2c_fd = posix_open(IMU_I2C_DEV_PATH);
    if (s_i2c_fd == POSIX_FD_NULL)
    {
        APP_LOGE("open %s failed", TRACE_STRING(IMU_I2C_DEV_PATH));
        return -1;
    }

    posix_i2c_config_t cfg =
    {
        .speed_hz  = POSIX_I2C_SPEED_FAST,
        .addr_bits = POSIX_I2C_ADDR_7BIT,
    };
    if (posix_ioctl(s_i2c_fd, POSIX_I2C_IOCTL_SET_CONFIG, &cfg) != POSIX_OK)
    {
        APP_LOGE("i2c config failed");
        return -1;
    }

    uint8_t who = 0u;
    if (imu_read_reg(IMU_REG_WHO_AM_I, &who, 1u) != POSIX_OK || who != IMU_WHO_AM_I)
    {
        APP_LOGE("LSM6DSO probe failed: who=0x%02x", (unsigned)who);
        return -1;
    }

    if (imu_write_reg(IMU_REG_CTRL3_C, IMU_CTRL3_VALUE) != POSIX_OK ||
        imu_write_reg(IMU_REG_CTRL1_XL, IMU_CTRL1_26HZ_4G) != POSIX_OK ||
        imu_write_reg(IMU_REG_CTRL2_G, IMU_CTRL2_26HZ_250) != POSIX_OK)
    {
        APP_LOGE("LSM6DSO configure failed");
        return -1;
    }

    gsensor_double_tap_reset(&s_tap_ctx);
    gsensor_double_tap_set_period(&s_tap_ctx, IMU_POLL_PERIOD_US);

    DBG_DIRECT("health: LSM6DSO ready who=0x%02x", (unsigned)who);
    return 0;
}

static void imu_tap_publish(uint8_t kind, uint16_t jerk)
{
    (void)app_event_publish(EVT_IMU_TAP, &kind, sizeof(kind));
    DBG_DIRECT("health: %s jerk=%u",
               (kind == 2u) ? "double tap" : "impact", (unsigned)jerk);
}

static void imu_sample(void)
{
    uint8_t status = 0u;
    if (imu_read_reg(IMU_REG_STATUS, &status, 1u) != POSIX_OK)
    {
        return;
    }

    if (status & IMU_STATUS_XLDA)
    {
        uint8_t raw[6];
        if (imu_read_reg(IMU_REG_OUTX_L_A, raw, sizeof(raw)) == POSIX_OK)
        {
            const int16_t x = imu_accel_to_512(imu_le16(&raw[0]));
            const int16_t y = imu_accel_to_512(imu_le16(&raw[2]));
            const int16_t z = imu_accel_to_512(imu_le16(&raw[4]));
            s_accel[0] = x;
            s_accel[1] = y;
            s_accel[2] = z;
            s_accel_valid = true;

            const uint8_t prev_state = s_tap_ctx.state;
            if (gsensor_double_tap_feed(&s_tap_ctx, x, y, z))
            {
                imu_tap_publish(2u, s_tap_ctx.last_jerk);
            }
            else if (prev_state == GDT_STATE_IDLE &&
                     s_tap_ctx.state == GDT_STATE_RING1)
            {
                imu_tap_publish(1u, s_tap_ctx.last_jerk);
            }
        }
    }

    if (status & IMU_STATUS_GDA)
    {
        uint8_t raw[6];
        if (imu_read_reg(IMU_REG_OUTX_L_G, raw, sizeof(raw)) == POSIX_OK)
        {
            s_gyro[0] = imu_le16(&raw[0]);
            s_gyro[1] = imu_le16(&raw[2]);
            s_gyro[2] = imu_le16(&raw[4]);
            s_gyro_valid = true;
        }
    }

    if (s_accel_valid && s_gyro_valid)
    {
        const int16_t sample[6] =
        {
            s_accel[0], s_accel[1], s_accel[2],
            s_gyro[0],  s_gyro[1],  s_gyro[2],
        };
        (void)app_event_publish(EVT_IMU_SAMPLE, sample, sizeof(sample));

        if (++s_sample_count >= IMU_LOG_EVERY_N)
        {
            s_sample_count = 0u;
            DBG_DIRECT("health: accel %d %d %d gyro %d %d %d",
                       s_accel[0], s_accel[1], s_accel[2],
                       s_gyro[0], s_gyro[1], s_gyro[2]);
        }
    }
}

static void imu_timer_cb(void *param)
{
    (void)param;
    imu_sample();
}

/*
 * L2 health-data service (EVT_HEALTH_DATA_REQ -> EVT_HEALTH_DATA_RSP).
 *
 * Activity history and the pedometer algorithm are not wired in yet, so the
 * history cursor is empty (COUNT 0, NEXT returns no record) and today's
 * rollup is zero.  This still completes the phone's 0x05 sync cleanly.
 */
static void on_health_data_req(app_event_id_t id, const void *payload,
                               size_t len, void *user)
{
    (void)id;
    (void)user;
    if (payload == NULL || len < sizeof(uint8_t))
    {
        return;
    }

    const uint8_t op = *(const uint8_t *)payload;
    uint8_t rsp[HEALTH_RSP_LEN] = {0};
    int16_t status = 0;
    uint32_t count = 0u;
    uint8_t data_len = 0u;

    rsp[0] = op;
    switch (op)
    {
    case APP_HEALTH_OP_RESET:
    case APP_HEALTH_OP_COMMIT:
        break;
    case APP_HEALTH_OP_COUNT:
        count = 0u;
        break;
    case APP_HEALTH_OP_NEXT:
        /* Nothing unread left: status 0 and data_len 0 ends the page. */
        break;
    case APP_HEALTH_OP_TODAY:
        /* steps / distance_m / calories_dkcal stay zero for now (rsp[8..19]). */
        break;
    default:
        status = -1;
        break;
    }

    memcpy(&rsp[1], &status, sizeof(status));
    memcpy(&rsp[3], &count, sizeof(count));
    rsp[7] = data_len;
    (void)app_event_publish(EVT_HEALTH_DATA_RSP, rsp, sizeof(rsp));
}

static int app_health_init(void)
{
    if (imu_open_and_configure() != 0)
    {
        return -1;
    }

    if (!os_timer_create(&s_timer, "imu", IMU_TIMER_ID,
                         IMU_POLL_MS, true, imu_timer_cb) ||
        !os_timer_start(&s_timer))
    {
        APP_LOGE("imu timer create/start failed");
        return -1;
    }

    if (app_event_subscribe(EVT_HEALTH_DATA_REQ,
                            on_health_data_req, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_HEALTH_DATA_REQ failed");
        return -1;
    }
    return 0;
}

bool app_health_get_accel(int16_t xyz[3])
{
    if (xyz == NULL || !s_accel_valid)
    {
        return false;
    }
    memcpy(xyz, s_accel, sizeof(s_accel));
    return true;
}

bool app_health_get_gyro(int16_t xyz[3])
{
    if (xyz == NULL || !s_gyro_valid)
    {
        return false;
    }
    memcpy(xyz, s_gyro, sizeof(s_gyro));
    return true;
}

const app_module_t app_health_module =
{
    .name = "health",
    .init = app_health_init,
};

APP_MODULE_REGISTER(app_health_module, 130);
