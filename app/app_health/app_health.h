#ifndef __APP_HEALTH_H__
#define __APP_HEALTH_H__

#include "app_module.h"
#include "app_health_types.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file  app_health.h
 * @brief Aggregation layer for pedometer, heart rate and future sleep data.
 *
 * Lifecycle
 * ---------
 * app_core calls init(); init() subscribes to time, binding, power and health
 * request events and starts the IMU acquisition worker. The pedometer
 * algorithm is armed only once both EVT_TIME_SYNCED and EVT_USER_BOUND have
 * been seen; EVT_USER_UNBOUND disarms it and zeroes today's rollup.
 *
 * Persistence
 * -----------
 * Pedometer samples are aggregated into 15-minute buckets (HEALTH_BUCKET_MIN)
 * and appended to the pedo FlashDB TSDB by health_db.c. Today's running totals
 * are RAM-only. The history cursor and sync watermark live in health_db.c.
 */
extern const app_module_t app_health_module;

/** Latest heart-rate result and whether a measurement is running. */
bool app_health_get_heart_rate(uint8_t *bpm, bool *measuring);

/** Seconds since the current heart-rate result was sampled. False when there
 * is no valid result. */
bool app_health_get_heart_rate_age(uint32_t *age_s);

/** Off-wrist detection by the heart-rate sensor. False means unknown: it is
 * only evaluated while a heart-rate measurement is running. */
bool app_health_get_wearing(bool *wearing);

void app_health_start_heart_rate(void);
void app_health_stop_heart_rate(void);

/** Copy of the current wall-clock-day rollup (steps/distance/calories). */
void app_health_get_today(health_daily_rollup_t *out);

/** Take the next unread activity record, oldest first.
 * @return 1 = record returned, 0 = nothing unread, negative errno on error. */
int app_health_history_read(health_pedo_record_t *out);

/** Count activity records newer than the persisted sync watermark. */
int app_health_history_pending_count(uint32_t *out_count);

/** Commit the newest record read in the current sync. */
int app_health_history_commit(void);

/** Forget unconfirmed reads so the next sync restarts at the committed watermark. */
void app_health_history_reset_uncommitted(void);

/**
 * @brief  Clear all persisted and in-memory health user data for factory reset.
 *
 * Stops the acquisition worker, discards today's RAM rollup, clears the
 * pedometer TSDB and removes the sync watermark. Returns -EBUSY without
 * clearing storage if the worker does not stop in time.
 */
int app_health_factory_reset(void);

/** Latest accelerometer sample, 512 LSB = 1 g (+/-4 g full scale). */
bool app_health_get_accel(int16_t xyz[3]);

/** Latest gyroscope sample, 8.75 mdps/LSB (+/-250 dps full scale). */
bool app_health_get_gyro(int16_t xyz[3]);

#ifdef __cplusplus
}
#endif

#endif /* __APP_HEALTH_H__ */
