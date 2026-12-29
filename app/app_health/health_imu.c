/*
 * health_imu.c
 *
 * LSM6DSO six-axis transport on /dev/i2c0 (address 0x6B).
 *
 * The sensor runs accel + gyro at 104 Hz in FIFO continuous mode. The worker
 * drains the FIFO in batches via FIFO_DATA_OUT_TAG (7 bytes per word: one
 * tag byte + x/y/z low/high), then reconstructs per-sample timestamps from
 * the ODR. Register-level details follow the C18 reference
 * (module_gsensor_lsm6dso.c).
 */
#include "health_imu.h"
#include "app_log.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "posix.h"
#include "ioctls/posix_ioctl_i2c.h"
#include "posix_port.h"

APP_LOG_MODULE_REGISTER(health_imu);

#define IMU_I2C_DEV_PATH        "/dev/i2c0"
#define IMU_I2C_ADDR            0x6Bu    /* LSM6DSO, SA0 = 0 */

#define IMU_REG_FIFO_CTRL3      0x09u
#define IMU_REG_FIFO_CTRL4      0x0Au
#define IMU_REG_WHO_AM_I        0x0Fu
#define IMU_REG_CTRL1_XL        0x10u
#define IMU_REG_CTRL2_G         0x11u
#define IMU_REG_CTRL3_C         0x12u
#define IMU_REG_FIFO_STATUS1    0x3Au
#define IMU_REG_FIFO_DATA_TAG   0x78u

#define IMU_WHO_AM_I            0x6Cu
#define IMU_CTRL3_VALUE         0x44u    /* BDU + IF_INC */
#define IMU_CTRL1_104HZ_4G      0x48u    /* ODR_XL = 104 Hz, FS_XL = +/-4 g */
#define IMU_CTRL2_104HZ_250     0x40u    /* ODR_G  = 104 Hz, FS_G  = +/-250 dps */
#define IMU_FIFO_BDR_104HZ      0x04u
#define IMU_FIFO_CTRL3_VALUE    0x44u    /* BDR_GY = 104 Hz, BDR_XL = 104 Hz */
#define IMU_FIFO_CONTINUOUS     0x06u    /* FMode = continuous */

#define IMU_FIFO_TAG_GYRO       1u
#define IMU_FIFO_TAG_ACCEL      2u
#define IMU_FIFO_OVERRUN_MASK   0x48u

static posix_fd_t s_i2c_fd = POSIX_FD_NULL;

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
    uint8_t data = value;
    posix_i2c_msg_t msg =
    {
        .addr    = IMU_I2C_ADDR,
        .reg     = reg,
        .reg_len = 1u,
        .buf     = &data,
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

static void imu_close_fd(void)
{
    if (s_i2c_fd != POSIX_FD_NULL)
    {
        (void)posix_close(s_i2c_fd);
        s_i2c_fd = POSIX_FD_NULL;
    }
}

int health_imu_open(void)
{
    if (s_i2c_fd != POSIX_FD_NULL)
    {
        return 0;
    }

    (void)posix_port_init_all();
    s_i2c_fd = posix_open(IMU_I2C_DEV_PATH);
    if (s_i2c_fd == POSIX_FD_NULL)
    {
        APP_LOGE("open %s failed", TRACE_STRING(IMU_I2C_DEV_PATH));
        return -ENODEV;
    }

    posix_i2c_config_t cfg =
    {
        .speed_hz  = POSIX_I2C_SPEED_FAST,
        .addr_bits = POSIX_I2C_ADDR_7BIT,
    };
    if (posix_ioctl(s_i2c_fd, POSIX_I2C_IOCTL_SET_CONFIG, &cfg) != POSIX_OK)
    {
        APP_LOGE("i2c config failed");
        imu_close_fd();
        return -EIO;
    }

    uint8_t who = 0u;
    if (imu_read_reg(IMU_REG_WHO_AM_I, &who, 1u) != POSIX_OK ||
        who != IMU_WHO_AM_I)
    {
        APP_LOGE("LSM6DSO probe failed: who=0x%02x", (unsigned)who);
        imu_close_fd();
        return -ENODEV;
    }

    /* Bypass FIFO first so stale samples from a previous configuration are
     * discarded, then configure both outputs and enter continuous mode. */
    if (imu_write_reg(IMU_REG_FIFO_CTRL4, 0x00u) != POSIX_OK ||
        imu_write_reg(IMU_REG_CTRL3_C, IMU_CTRL3_VALUE) != POSIX_OK ||
        imu_write_reg(IMU_REG_CTRL1_XL, IMU_CTRL1_104HZ_4G) != POSIX_OK ||
        imu_write_reg(IMU_REG_CTRL2_G, IMU_CTRL2_104HZ_250) != POSIX_OK ||
        imu_write_reg(IMU_REG_FIFO_CTRL3, IMU_FIFO_CTRL3_VALUE) != POSIX_OK ||
        imu_write_reg(IMU_REG_FIFO_CTRL4, IMU_FIFO_CONTINUOUS) != POSIX_OK)
    {
        APP_LOGE("LSM6DSO configure failed");
        (void)imu_write_reg(IMU_REG_FIFO_CTRL4, 0x00u);
        (void)imu_write_reg(IMU_REG_CTRL2_G, 0x00u);
        (void)imu_write_reg(IMU_REG_CTRL1_XL, 0x00u);
        (void)imu_write_reg(IMU_REG_FIFO_CTRL3, 0x00u);
        imu_close_fd();
        return -EIO;
    }

    uint8_t check[2] = {0};
    uint8_t fifo_cfg = 0u;
    if (imu_read_reg(IMU_REG_CTRL1_XL, check, sizeof(check)) != POSIX_OK ||
        check[0] != IMU_CTRL1_104HZ_4G || check[1] != IMU_CTRL2_104HZ_250 ||
        imu_read_reg(IMU_REG_FIFO_CTRL4, &fifo_cfg, 1u) != POSIX_OK ||
        (fifo_cfg & 0x7Fu) != IMU_FIFO_CONTINUOUS)
    {
        APP_LOGE("LSM6DSO readback mismatch");
        imu_close_fd();
        return -EIO;
    }

    DBG_DIRECT("health: LSM6DSO FIFO ready who=0x%02x", (unsigned)who);
    return 0;
}

void health_imu_close(void)
{
    imu_close_fd();
}

int health_imu_read(health_imu_batch_t *out)
{
    if (out == NULL)
    {
        return -EINVAL;
    }
    memset(out, 0, sizeof(*out));
    if (s_i2c_fd == POSIX_FD_NULL)
    {
        return -ENODEV;
    }

    uint8_t status[2] = {0};
    if (imu_read_reg(IMU_REG_FIFO_STATUS1, status, sizeof(status)) != POSIX_OK)
    {
        return -EIO;
    }

    uint16_t pending = (uint16_t)(((uint16_t)(status[1] & 0x03u) << 8) |
                                  status[0]);
    out->overrun = (status[1] & IMU_FIFO_OVERRUN_MASK) != 0u;

    uint16_t limit = pending;
    if (limit > HEALTH_IMU_FIFO_MAX)
    {
        limit = HEALTH_IMU_FIFO_MAX;
    }

    for (uint16_t i = 0u; i < limit; i++)
    {
        uint8_t word[7] = {0};
        if (imu_read_reg(IMU_REG_FIFO_DATA_TAG, word, sizeof(word)) != POSIX_OK)
        {
            return -EIO;
        }

        const uint8_t tag = (uint8_t)(word[0] >> 3);
        health_imu_sample_t *sample = &out->samples[out->count];

        if (tag == IMU_FIFO_TAG_ACCEL)
        {
            sample->channel = HEALTH_IMU_CH_ACCEL;
            sample->axes.xyz[0] = imu_accel_to_512(imu_le16(&word[1]));
            sample->axes.xyz[1] = imu_accel_to_512(imu_le16(&word[3]));
            sample->axes.xyz[2] = imu_accel_to_512(imu_le16(&word[5]));
            out->count++;
        }
        else if (tag == IMU_FIFO_TAG_GYRO)
        {
            sample->channel = HEALTH_IMU_CH_GYRO;
            sample->axes.xyz[0] = imu_le16(&word[1]);
            sample->axes.xyz[1] = imu_le16(&word[3]);
            sample->axes.xyz[2] = imu_le16(&word[5]);
            out->count++;
        }
        else
        {
            out->skipped++;
        }
        pending--;
    }
    out->pending = pending;

    return (out->count > 0u) ? 1 : 0;
}
