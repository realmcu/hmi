#ifndef __APP_HEALTH_H__
#define __APP_HEALTH_H__

#include "app_module.h"
#include "app_health_types.h"      /* health_daily_rollup_t + health_pedo_record_t */

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Latest heart-rate result and whether a spot measurement is running. */
bool app_health_get_heart_rate(uint8_t *bpm, bool *measuring);

/** Seconds since the current heart-rate result was sampled. False when there
 * is no valid result. */
bool app_health_get_heart_rate_age(uint32_t *age_s);

/** Off-wrist detection by the heart-rate sensor. False means unknown: it is
 * only evaluated while a heart-rate measurement is running. */
bool app_health_get_wearing(bool *wearing);

/** Latest raw SpO2 red/IR sample pair, kept for diagnostics. */
bool app_health_get_spo2_raw(uint16_t *red, uint16_t *ir, bool *measuring);

/** Latest SpO2 percentage and whether a spot measurement is running.
 * max_pct / min_pct receive the highest / lowest valid value of the result.
 * Returns false when no validated percentage exists yet. */
bool app_health_get_spo2(uint8_t *current_pct, uint8_t *max_pct,
                         uint8_t *min_pct, bool *measuring);

/** Accelerometer and PPG assembly / runtime state (app_health_sensor_state_t). */
app_health_sensor_state_t app_health_get_accel_state(void);
app_health_sensor_state_t app_health_get_ppg_state(void);

/** Why the current heart-rate / SpO2 reading exists or not
 * (app_health_reading_status_t). Kept until the next measurement. */
app_health_reading_status_t app_health_get_heart_rate_status(void);
app_health_reading_status_t app_health_get_spo2_status(void);

void app_health_start_heart_rate(void);
void app_health_stop_heart_rate(void);
void app_health_start_spo2(void);
void app_health_stop_spo2(void);

/**
 * @file  app_health.h
 * @brief Aggregation layer for pedometer, heart rate, SpO2 and future
 *        sleep / workout data.
 *
 * Lifecycle
 * ---------
 * The module registers itself in app_modules.c. app_core calls its
 * init(); init() subscribes to time, binding and power events and returns
 * immediately. The gsa acquisition task starts only after both time sync
 * and user binding have completed.
 *
 * Persistence
 * -----------
 * Runtime samples are aggregated in a 15-minute bucket (fixed by product
 * spec) and appended to the "pedo" FlashDB TSDB — that is the durable
 * history, one record per sampled bucket even when nothing moved. A bucket left
 * unfinished by a stop or reboot is parked in KV until it can be written. Today's
 * totals are kept in RAM and rebuilt from both when the worker starts; app_health_get_today() reads them in O(1) without touching TSDB.
 *
 * Consumer API
 * ------------
 * Callers outside app_health should only use the read-only helpers
 * below plus the EVT_HEALTH_* events. Writes go through the acquisition
 * path and are internal.
 */

extern const app_module_t app_health_module;

/**
 * @brief  Copy of the current wall-clock-day rollup (steps/distance/calories).
 *
 * Copies the latest in-memory rollup. All zero until the worker has started
 * this boot; app_health_get_today_age() tells the two apart. */
void app_health_get_today(health_daily_rollup_t *out);

/**
 * @brief  Whether today's totals are established, and how current they are.
 *
 * @param age_s  Optional. Seconds since the totals were last current: 0 while
 *               the accelerometer is being sampled.
 * @return false before the worker has started this boot or after an unbind.
 */
bool app_health_get_today_age(uint32_t *age_s);

/**
 * @brief  Activity recorded in part of one local day, unflushed data included.
 *
 * A 15-minute bucket belongs to the range when its start does. Read-only: no
 * sync watermark moves.
 *
 * @param yyyymmdd  Local date.
 * @param start_min Minutes since midnight.
 * @param span_min  Length in minutes; the range must end within the day.
 * @return 0, -EINVAL on a bad date or range, other negative errno when the
 *         store is unusable.
 */
int app_health_activity_query(uint32_t yyyymmdd, uint16_t start_min,
                              uint16_t span_min, health_activity_span_t *out);

/**
 * @brief  The night woken up from on a local date.
 *
 * Takes the longest sleep that began between 18:00 the day before and noon,
 * if it lasted at least an hour.
 * Read-only: no sync watermark moves.
 *
 * @return 0 also when there was no sleep (state APP_HEALTH_NIGHT_NONE),
 *         -EINVAL on a bad date, other negative errno when the store is
 *         unusable.
 */
int app_health_sleep_query(uint32_t yyyymmdd, health_night_t *out);

/**
 * @brief  Stages of that night, oldest first.
 *
 * @param first  Index of the first stage wanted, for reading in parts.
 * @return Number of stages copied, or a negative errno as above.
 */
int app_health_sleep_stages(uint32_t yyyymmdd, uint16_t first,
                            app_health_sleep_stage_t *out, size_t max);

/** Last night, i.e. app_health_sleep_query() for today; cheap to poll. */
int app_health_sleep_today(health_night_t *out);

/** Write unfinished records to flash, ahead of a reset or power-off. */
void app_health_flush(void);

/** True once the clock has been set by the phone this boot. */
bool app_health_time_synced(void);

/**
 * @brief  Take the next unread activity record, oldest first.
 *
 * Records are handed out once and only once — the read position is a
 * watermark in env KV, so it survives reboot and a phone receives each
 * 15-minute bucket exactly once. Reading does not consume: the records
 * themselves stay in the TSDB until rollover overwrites them, so a full-range
 * iteration still sees everything regardless of the watermark.
 *
 * No open/close: the watermark is the session. Take as many or as few as
 * you like; stopping early leaves the rest for the next call.
 *
 * @warning The watermark never rewinds, and no API rewinds it: a record you
 *          take but fail to deliver cannot be re-read. Take one at a time if
 *          delivery can fail. Recovering from a bad watermark currently means
 *          erasing the env KV partition — there is no reset entry point.
 *
 * @param out  Receives the record; untouched unless the return value is 1.
 * @return 1 = got a record, 0 = nothing unread left, negative errno on a
 *         NULL argument or unusable store.
 */
int app_health_history_read(health_pedo_record_t *out);

/**
 * @brief  Count activity records newer than the persisted sync watermark.
 *
 * Used by CMD 0x05 sync-start (0x40) to report the snapshot denominator before
 * any records are consumed. The count includes records already prefetched by
 * app_health_history_read() but not yet handed to the caller.
 *
 * @return 0 on success, negative errno when the store is unusable.
 */
int app_health_history_pending_count(uint32_t *out_count);

/** Commit the newest record read in the current sync after the phone confirms
 *  with CMD 0x05 key 0x42. */
int app_health_history_commit(void);

/** Forget unconfirmed reads so the next sync restarts at the committed
 *  watermark. Called on disconnect or a failed transfer. */
void app_health_history_reset_uncommitted(void);

/**
 * @brief  Per-domain history APIs for heart rate, SpO2 and sleep.
 *
 * Each domain has an independent TSDB, read cursor and persisted watermark
 * (health.<domain>.synced). The caller supplies a buffer matching the domain's
 * record type from app_health_types.h:
 *   APP_HEALTH_DOMAIN_PEDO  -> health_pedo_record_t  (18 B)
 *   APP_HEALTH_DOMAIN_SLEEP -> health_sleep_record_t (8 B)
 *   APP_HEALTH_DOMAIN_HR    -> health_hr_record_t    (5 B)
 *   APP_HEALTH_DOMAIN_SPO2  -> health_spo2_record_t  (7 B)
 *   APP_HEALTH_DOMAIN_WORKOUT -> app_workout_record_t (18 B, app_workout.h)
 */
int app_health_history_pending_count_domain(app_health_domain_t domain,
                                            uint32_t *out_count);
int app_health_history_read_domain(app_health_domain_t domain,
                                   void *out, size_t out_size);
int app_health_history_commit_domain(app_health_domain_t domain);
void app_health_history_reset_uncommitted_domain(app_health_domain_t domain);

/** Record size in bytes for a history domain (0 for an unknown domain). */
size_t app_health_history_record_size(app_health_domain_t domain);

/**
 * @brief  Read-only per-domain overview for the sync status API.
 *
 * Returns the retained range, persisted confirmed watermark, first pending
 * timestamp, pending count and last successful commit wall time. This never
 * touches the sync read cursor or advances any watermark.
 */
int app_health_history_get_domain_overview(app_health_domain_t domain,
                                           health_domain_overview_t *out);

/**
 * @brief  Clear all persisted and in-memory health user data for factory reset.
 *
 * Stops the acquisition worker, discards today's RAM rollup, clears all health
 * TSDBs and removes their sync watermarks. Returns -EBUSY without
 * clearing storage if the worker does not stop in time.
 */
int app_health_factory_reset(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_HEALTH_H__ */
