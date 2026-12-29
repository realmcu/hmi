#ifndef __APP_HEALTH_INTERNAL_H__
#define __APP_HEALTH_INTERNAL_H__

/*
 * app_health_internal.h
 *
 * Plumbing shared between app_health.c (module lifecycle), health_worker.c
 * (acquisition + pedometer), health_hrm.c (VC930x HR service) and health_db.c
 * (FlashDB facade). Nothing here is intended for consumers outside
 * app/app_health/.
 *
 * Ownership summary
 * -----------------
 *  - health_imu.c    : LSM6DSO register protocol on /dev/i2c0. Opens the bus,
 *                      configures both outputs at 104 Hz and converts each
 *                      sample to the 512 LSB/g accelerometer scale and the
 *                      native 8.75 mdps/LSB gyroscope scale. The worker
 *                      decimates 4:1 to the 26 Hz health algorithm path.
 *  - health_worker.c : owns the private acquisition task, double-tap
 *                      classifier, HealthAlgorithm feed, 15-minute bucket and
 *                      today accumulators. Publishes EVT_IMU_SAMPLE /
 *                      EVT_IMU_TAP / EVT_HEALTH_STEPS_UPDATED.
 *  - health_hrm.c    : VC930x heart-rate service (I2C1 + RC06 algorithm).
 *  - health_db.c     : pedo TSDB + sync watermark + sequential read cursor.
 *  - app_health.c    : module lifecycle, event-bus wiring, consumer getters
 *                      and the L2 health-data request/response service.
 */

#include <stdbool.h>
#include <stdint.h>

#include "app_health_types.h"

#ifdef __cplusplus
extern "C" {
#endif

/* OSIF uses larger numbers for higher priorities. Keep the worker below
 * app_task (priority 3) so sensor polling cannot preempt event dispatch. */
#define HEALTH_WORKER_PRIO        2u
#define HEALTH_WORKER_STACK       1536u
#define HEALTH_ODR_HZ             26u
#define HEALTH_BUCKET_MIN         15u

/* --------------------------------------------------------------
 * health_worker -- private acquisition task.
 *
 * Serialised: only one task runs at a time. start() is idempotent and
 * returns 0 while already running.
 * -------------------------------------------------------------- */

/* Create worker synchronisation objects. Called once during module init. */
int  health_worker_init(void);

/* Start the acquisition task. Returns 0 on success, negative errno on task
 * creation failure. */
int  health_worker_start(void);

typedef enum
{
    HEALTH_STOP_FLUSH,
    HEALTH_STOP_DISCARD,
} health_stop_mode_t;

/* Request the worker to stop, either flushing or discarding pending data. */
void health_worker_stop(health_stop_mode_t mode);

/* True from successful start until the worker has completed cleanup. */
bool health_worker_is_running(void);

/* Arm/disarm the pedometer algorithm. Arming resets the algorithm session and
 * today's totals; disarming zeroes today's totals. */
void health_worker_set_armed(bool armed);
bool health_worker_is_armed(void);

/* 15-minute bucket closed (wall clock boundary in seconds): flush the bucket
 * to health_db. No-op while disarmed. */
void health_worker_on_bucket_boundary(uint32_t boundary_sec);

/* Local day rolled over: zero today's running totals. */
void health_worker_on_day_changed(void);

/* Thread-safe copy of today's rollup. */
void health_worker_get_today(health_daily_rollup_t *out);

/* Thread-safe copies of the latest IMU frame. Return false until the first
 * sample (accelerometer / gyroscope respectively) has been read. */
bool health_worker_get_accel(int16_t xyz[3]);
bool health_worker_get_gyro(int16_t xyz[3]);

/* Nearest 512 LSB/g accelerometer sample to @c ms (within one 26 Hz sample).
 * Used by the VC930x algorithm to pair PPG and motion samples. */
bool health_worker_get_motion(uint32_t ms, int16_t xyz[3]);

/* --------------------------------------------------------------
 * health_db -- TSDB / KV facade.
 * -------------------------------------------------------------- */
int health_db_init(void);
int health_db_append_pedo(health_pedo_record_t *rec);

/* Factory-reset the pedometer TSDB and sync watermark. The worker must be
 * stopped by the caller before this runs. */
int health_db_clear_all(void);

/* Publish today's step total (EVT_HEALTH_STEPS_UPDATED); implemented in
 * app_health.c and callable from the worker task. */
void app_health_publish_steps_updated(uint32_t steps);

#ifdef __cplusplus
}
#endif

#endif /* __APP_HEALTH_INTERNAL_H__ */
