#ifndef __HEALTH_IMU_H__
#define __HEALTH_IMU_H__

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* LSM6DSO output configuration: both channels at 104 Hz, accelerometer
 * +/-4 g (512 LSB/g after conversion), gyroscope +/-250 dps (8.75 mdps/LSB).
 * Both outputs are pushed into the on-chip FIFO in continuous mode and drained
 * in batches. */
#define HEALTH_IMU_ODR_HZ        104u
#define HEALTH_IMU_PERIOD_US     9615u   /* 1 / 104 Hz */
#define HEALTH_IMU_FIFO_POLL_MS  100u    /* drain cadence, ~21 words/batch */
#define HEALTH_IMU_FIFO_MAX      32u     /* FIFO words drained per call */

typedef enum
{
    HEALTH_IMU_CH_ACCEL = 0,
    HEALTH_IMU_CH_GYRO,
} health_imu_channel_t;

typedef struct
{
    int16_t xyz[3];
} health_imu_axes_t;

typedef struct
{
    health_imu_channel_t channel;
    health_imu_axes_t axes;     /* accel 512 LSB/g; gyro 8.75 mdps/LSB */
} health_imu_sample_t;

typedef struct
{
    health_imu_sample_t samples[HEALTH_IMU_FIFO_MAX];
    uint8_t count;              /* samples decoded in this batch */
    uint16_t pending;           /* FIFO words still unread after this call */
    uint16_t skipped;           /* unknown FIFO tags skipped */
    bool overrun;               /* FIFO overrun flag was set */
} health_imu_batch_t;

/* Open /dev/i2c0, probe the LSM6DSO and configure continuous FIFO mode for
 * accel + gyro at 104 Hz. Returns 0 on success, negative errno on failure. */
int  health_imu_open(void);

/* Close the I2C bus. Safe to call when not open. */
void health_imu_close(void);

/* Drain pending FIFO words (up to HEALTH_IMU_FIFO_MAX). Returns 1 when at
 * least one sample was decoded, 0 when the FIFO was empty, negative errno on
 * a bus error. */
int  health_imu_read(health_imu_batch_t *out);

#ifdef __cplusplus
}
#endif

#endif /* __HEALTH_IMU_H__ */
