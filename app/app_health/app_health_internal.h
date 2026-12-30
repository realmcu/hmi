#ifndef __APP_HEALTH_INTERNAL_H__
#define __APP_HEALTH_INTERNAL_H__

/*
 * app_health_internal.h
 *
 * Constants + record layout + cross-file (health_worker / health_db /
 * app_health) plumbing that stays inside the health module. Nothing here
 * is intended for consumers outside app/app_health/.
 *
 * Ownership summary
 * -----------------
 *  - health_worker.c : owns the private acquisition task, the gsa FSM,
 *                      the accumulator and the bucket deadline. Calls
 *                      into health_db on flush.
 *  - health_db.c     : owns the pedo/sleep/hr/spo2 TSDBs + per-domain watermarks; provides
 *                      read-only queries used by the shell.
 *  - app_health.c    : module lifecycle. Wires events (EVT_TIME_SYNCED
 *                      arms the worker, EVT_POWER_LOW disarms it) and
 *                      republishes flushed totals as EVT_HEALTH_STEPS_UPDATED.
 */

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include "app_health_types.h"
#include "app_workout.h"

#ifdef __cplusplus
extern "C" {
#endif

/* --------------------------------------------------------------
 * Product-fixed constants — NOT tunable at runtime.
 *
 * The 15-minute bucket comes from product spec; changing it invalidates
 * every historical record already on flash. Reserved as a compile-time
 * constant so nothing at runtime (settings, shell, BLE) can rewrite it.
 * -------------------------------------------------------------- */
#define HEALTH_BUCKET_MIN        15u

#define HEALTH_ODR_HZ            25u

/* FIFO drain cadence: five samples per batch at 25 Hz. */
#define HEALTH_GSENSOR_FIFO_POLL_MS  200u

/* Debug input source: feed the embedded SD_001 Q9 trace into GSA instead of
 * live sensor data. Disabled: the 527 KB trace does not fit alongside the
 * KWS model in the application partition, so GSA runs on the live sensor. */
#define HEALTH_USE_SD001_SAMPLE  0

/* OSIF uses larger numbers for higher priorities. Keep the worker below
 * app_task (priority 3) so sampling cannot preempt event dispatch. */
#define HEALTH_WORKER_PRIO       2
#define HEALTH_WORKER_STACK      2048u


/* --------------------------------------------------------------
 * health_db — TSDB / KV facade.
 *
 * Callers never touch flashdb_registry_* directly; all flash IO for the
 * health module funnels through here so the acquisition path stays
 * unaware of database types.
 * -------------------------------------------------------------- */

/* Lazy-init the underlying flashdb registry. Safe to call more than once.
 * Returns 0 on success, negative if the store is unusable (in which case
 * every other health_db_* call is a no-op returning failure). */
int  health_db_init(void);

/* Append one 18B pedometer record to the TSDB, using the record's ts as
 * the time key. A duplicate bucket is rejected with -EEXIST, and a clock
 * rollback is rejected with -ERANGE; timestamps are never adjusted.
 * Returns 0 on success, negative on failure. */
int  health_db_append_pedo(health_pedo_record_t *rec);

/* Append one record to the domain's own TSDB. The same timestamp ordering
 * rules as pedo apply; timestamps are never adjusted. */
int  health_db_append_sleep(health_sleep_record_t *rec);
int  health_db_append_hr(health_hr_record_t *rec);
int  health_db_append_spo2(health_spo2_record_t *rec);

/* Factory-reset all health TSDBs and sync watermarks. The worker must be
 * stopped by the caller before this runs. */
int  health_db_clear_all(void);

typedef void (*health_db_pedo_cb_t)(const health_pedo_record_t *rec,
                                    void *user);

/* Visit the pedometer records with from <= ts < to, oldest first, skipping
 * hidden ones. Read-only: the sync cursor and watermark are untouched. */
int  health_db_pedo_foreach(uint32_t from, uint32_t to,
                            health_db_pedo_cb_t cb, void *user);

typedef void (*health_db_sleep_cb_t)(const health_sleep_record_t *rec,
                                     void *user);

/* The same for sleep records. */
int  health_db_sleep_foreach(uint32_t from, uint32_t to,
                             health_db_sleep_cb_t cb, void *user);

/* Hide every record stored so far from the foreach functions above, so a later
 * user does not inherit them. Sync still sees them. */
int  health_db_hide_history(void);

/* Sleep in progress, kept so that a lost session can be closed later. */
typedef struct
{
    uint32_t onset;
    uint32_t alive; /* last time it was known to go on */
} health_open_sleep_t;

bool health_db_load_open_sleep(health_open_sleep_t *open);
int  health_db_save_open_sleep(const health_open_sleep_t *open);
void health_db_clear_open_sleep(void);

/* The bucket a stopped session left unfinished, kept until it is written. */
bool health_db_load_open_bucket(health_pedo_record_t *rec);
int  health_db_save_open_bucket(const health_pedo_record_t *rec);
void health_db_clear_open_bucket(void);

/* The sequential read cursor is NOT declared here: health_db.c defines
 * app_health_history_read() directly, since the batch cursor and the persisted
 * watermark it advances are both file-static there. See app_health.h. */

/* --------------------------------------------------------------
 * health_worker — private acquisition task.
 *
 * Serialised: only one instance runs at a time. start() is idempotent;
 * calling it again while already running is a no-op that returns 0.
 * -------------------------------------------------------------- */

/* Start a sampling session, restoring today's totals from the stored buckets.
 * The task is created on first use and kept. Returns 0 on success, -EBUSY if a
 * session is running, -ENOMEM if the task cannot be created. */
int  health_worker_start(void);

/* Create worker synchronization objects. Called once during module init. */
int  health_worker_init(void);

typedef enum
{
    HEALTH_STOP_FLUSH,
    HEALTH_STOP_DISCARD,
} health_stop_mode_t;

/* Request the worker to stop, either flushing or discarding pending data. */
void health_worker_stop(health_stop_mode_t mode);

/* health_db_hide_history(), serialised against flushes and queries. */
int  health_worker_hide_history(void);

/* True from successful start until the worker has completed cleanup. */
bool health_worker_is_running(void);
/* True once a stop was asked for, even while the task still runs. */
bool health_worker_is_stopping(void);

/* Read the current today-rollup snapshot (thread-safe copy). Used by
 * app_health to publish EVT_HEALTH_STEPS_UPDATED and to back
 * app_health_get_today(). */
void health_worker_get_today(health_daily_rollup_t *out);

/* Bucket boundary reached: write the closed bucket to the TSDB. @c boundary_sec
 * is its exclusive end in wall clock seconds; the preceding natural-quarter
 * boundary becomes the record timestamp. A no-op when the quarter was not
 * sampled. */
void health_worker_on_bucket_boundary(uint32_t boundary_sec);

/* Local day rolled over: restart today's totals. The bucket still being filled
 * belongs to the day that ended and is not counted. */
void health_worker_on_day_changed(void);

/* Rebuild today's totals if the clock has moved to another day without a
 * rollover event, e.g. a time sync across midnight. */
void health_worker_sync_day(void);

/* Wall-clock minute boundary reached (on app_task): close the current
 * minute's activity window and update the day's active-minute count. */
void health_worker_on_minute_tick(void);

/* Record the latest valid heart-rate sample into today's rollup. Called
 * from the HR measurement task; a zero bpm or an unreadable RTC is ignored. */
void health_worker_note_hr(uint8_t bpm);

/* --------------------------------------------------------------
 * Sleep (health_night.c). Worker task only, unless noted.
 * -------------------------------------------------------------- */

void health_night_session_begin(void);
/* Wear state to feed along with this sample batch. */
bool health_night_worn(const int16_t *xyz, uint16_t count, uint32_t now_ms);

/* Algorithm callbacks; @c clock_sec anchors @c offset_min. */
void health_night_on_live(uint8_t state, uint32_t clock_sec,
                          uint32_t offset_min);
void health_night_on_record(uint8_t state, uint32_t clock_sec,
                            uint32_t offset_min);

/* Store what the callbacks queued. Caller holds the worker's flush lock. */
bool health_night_needs_write(uint32_t now);
void health_night_write(uint32_t now);
/* Forget the sleep in progress. The worker must not be sampling. */
void health_night_discard(void);
/* Close a sleep an earlier boot lost. Before the worker starts sampling. */
void health_night_recover(void);
/* Note that sleep still goes on, ahead of a reset. Any task. */
void health_night_park(uint32_t now);

/* Stored nights or the day changed under the cached one: drop it and tell the
 * UI. Any task. */
void health_night_refresh(void);

/* Any task; @c day counts from 1970-01-01. */
int  health_night_load(uint32_t day, health_night_t *out);
int  health_night_load_cached(uint32_t day, health_night_t *out);
int  health_night_stages(const health_night_t *night, uint16_t first,
                         app_health_sleep_stage_t *out, size_t max);

/* --------------------------------------------------------------
 * Workout engine (health_workout.c) and its summary log.
 * -------------------------------------------------------------- */

/* Create the engine lock, load its settings and subscribe to its events. */
int  health_workout_init(void);

/* Worker task inputs: one pedometer result, one delivered sensor batch, and a
 * call on every loop pass (rate limited inside). */
void health_workout_on_motion(uint32_t steps, uint32_t distance_cm,
                              uint32_t calories_x100, uint8_t algo_mode);
void health_workout_on_sample(void);
void health_workout_poll(void);

/* Low battery finishes and saves; unbinding drops the session; a factory
 * reset also restores the settings. All on app_task. */
void health_workout_end_for_power(void);
void health_workout_discard(void);
int  health_workout_factory_reset(void);

int  health_workout_log_init(void);
int  health_workout_log_append(const app_workout_record_t *record);
int  health_workout_log_pending(uint32_t *out_count);
/* 1 = one record of 18 bytes copied, 0 = nothing left, negative errno. */
int  health_workout_log_read(void *out, size_t out_size);
int  health_workout_log_commit(void);
void health_workout_log_reset_uncommitted(void);
int  health_workout_log_overview(health_domain_overview_t *out);
int  health_workout_log_clear(void);

/* Publish that today's health rollup changed. The event payload is the step
 * total for compatibility, but consumers may snapshot all today metrics.
 * Implemented in app_health.c and callable from app_task or the worker task. */
void app_health_publish_steps_updated(uint32_t steps);

/* Report the accelerometer I2C state; callable from the worker task. */
void app_health_set_accel_fault(bool fault);

/* Re-notify health state after worker start/stop changes the accel state. */
void app_health_notify_accel(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_HEALTH_INTERNAL_H__ */
