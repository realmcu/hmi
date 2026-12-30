/*
 * health_worker.c
 *
 * Private acquisition task for the health module.
 *
 * Runs at HEALTH_WORKER_PRIO (2), below APP_TASK_PRIORITY (3) in OSIF,
 * so the 25 Hz sample loop never preempts the app_task event dispatcher.
 *
 * Data flow, per iteration:
 *
 *   posix_ioctl(/dev/gsensor0, POSIX_GSENSOR_IOCTL_READ_FIFO)
 *     -> scale mg -> Q9 counts (1g ~ 512 in the 2g range)
 *     -> health_algorithm_feed() per drained FIFO batch
 *        -> pedometer_update_cb accumulates into BOTH s_bucket_acc (what gets
 *           persisted) and s_today_acc (what a watch face reads). Feeding the
 *           day total here rather than at flush time is why "today" tracks a
 *           walk in progress instead of lagging up to HEALTH_BUCKET_MIN.
 *        -> sleep callbacks queue stages in health_night.c, which stores them
 *           from this task once the feed returns.
 *
 * Persisting steps is driven from outside this task: EVT_TIME_TICK_15MIN arrives on
 * app_task, and health_worker_on_bucket_boundary() drains s_bucket_acc, builds
 * a health_pedo_record_t stamped with the closed bucket's start boundary, hands it
 * to health_db_append, snapshots today and notifies app_health — all on the
 * event dispatcher, so a sector erase there stalls event dispatch.
 *
 * Today's totals always equal today's stored records plus s_bucket_acc, which
 * is how they are rebuilt after a restart.
 *
 * Boundary ownership: this module no longer decides when a bucket ends.
 * app_period publishes the :00/:15/:30/:45 boundaries off the RTC,
 * so every consumer agrees on which bucket
 * is current and two devices booted at different moments still align — which
 * is what makes cross-device aggregation on the phone possible. The wall-clock
 * day rollover arrives the same way, as EVT_TIME_DAY_CHANGED.
 *
 * The worker is owned entirely by this module and uses the platform OSIF
 * task abstraction rather than an RTOS-specific API.
 */

#include "app_health.h"
#include "app_health_internal.h"
#include "health_hrm.h"
#include "app_event.h"
#include "app_event_defs.h"
#include "app_period.h"
#include "app_setting.h"
#include "app_log.h"

#include <errno.h>
#include <string.h>
#include <time.h>

#include <zephyr/sys/timeutil.h>

#include <os_sched.h>
#include <os_sync.h>
#include <os_task.h>
#include <os_mem.h>

/* Feed one sensor frame to the 0x17 debug ring buffer. The board carries a
 * 3-axis SC7A20-A, so gyro x/y/z stay zero and the wire layout stays 6-axis. */
static void publish_imu_sample(int16_t ax, int16_t ay, int16_t az)
{
    const int16_t sample[6] = { ax, ay, az, 0, 0, 0 };
    (void)app_event_publish(EVT_IMU_SAMPLE, sample, sizeof(sample));
}

#include <os_sched.h>

#include "health_algorithm.h"
#if HEALTH_USE_SD001_SAMPLE
#include "sample_25hz_sd001.h"
#endif

#include "posix.h"
#include "posix_port.h"
#include "ioctls/posix_ioctl_gsensor.h"

APP_LOG_MODULE_REGISTER(health_worker);

/* Consecutive failed FIFO reads before the accelerometer reads as faulted. */
#define HEALTH_ACCEL_FAULT_ERRORS  3u

/* --------------------------------------------------------------
 * Accumulators, both fed directly by gsa's pedo_cb.
 *
 * Fine-grained units (cm, 0.01 kcal) rather than the record's coarse ones
 * (m, 0.1 kcal): rounding happens once, when a total is read out, instead of
 * on every callback. At ~1 callback/s that difference is the whole reason the
 * today total is kept here in raw form rather than as a health_daily_rollup_t.
 *
 *  - s_bucket_acc is drained by the flush routine every HEALTH_BUCKET_MIN.
 *  - s_today_acc spans the whole wall-clock day and is NOT touched by flush, so
 *    "today" reflects the walk in progress, not just what has been persisted.
 *
 * Both are updated in the same critical section as the sample that produced
 * them, so no reader can observe a step counted in neither.
 * -------------------------------------------------------------- */
typedef struct
{
    uint32_t steps;
    uint32_t distance_cm;   /* Q4 cm collapsed to cm (>>4) */
    uint32_t calories_x100; /* Q2 collapsed and scaled by 100 */
} health_acc_t;

#define HEALTH_BUCKET_SEC  (HEALTH_BUCKET_MIN * 60u)
#define HEALTH_DAY_SEC     86400u

static health_acc_t s_bucket_acc;
static uint8_t      s_bucket_last_mode;
static uint32_t     s_bucket_samples;
static bool         s_bucket_sampled; /* the sensor delivered data */
static bool         s_bucket_partial; /* part of the bucket was not sampled */
static uint32_t     s_last_today_publish_ms;

static health_acc_t s_today_acc;
static bool         s_today_valid;
static uint32_t     s_today_day;     /* wall-clock day of the totals */
static uint32_t     s_today_asof_ms; /* monotonic, last time they were current */

/* A wall-clock minute counts as "active" when the pedometer accumulates at
 * least this many steps during it. HoneyProtocol leaves the exact activity
 * duration algorithm to firmware; 60 steps/min is a moderate walking cadence
 * and is the single tunable constant if product defines a different rule. */
#define HEALTH_ACTIVE_MINUTE_STEPS  60u

static uint32_t s_minute_steps;
static uint32_t s_active_minutes;
static uint8_t  s_today_hr_bpm;
static uint32_t s_today_hr_ts;

static bool s_stop_requested;
static bool s_discard_requested;
static bool s_worker_running;
static void *s_worker_task_handle;
static void *s_wake_sem; /* one token per sampling session */
static void *s_state_mutex;
static void *s_flush_mutex;
#if HEALTH_USE_SD001_SAMPLE
static uint32_t s_sample_index;
#endif

static void mutex_take(void *mutex)
{
    (void)os_mutex_take(mutex, 0xFFFFFFFFu);
}

static void mutex_give(void *mutex)
{
    (void)os_mutex_give(mutex);
}

static bool stop_is_requested(void)
{
    uint32_t key = os_lock();
    bool requested = s_stop_requested;
    os_unlock(key);
    return requested;
}

static bool discard_is_requested(void)
{
    uint32_t key = os_lock();
    bool requested = s_discard_requested;
    os_unlock(key);
    return requested;
}

void health_worker_on_minute_tick(void)
{
    uint32_t minute_steps;
    uint32_t active_minutes = 0u;

    mutex_take(s_state_mutex);
    minute_steps = s_minute_steps;
    s_minute_steps = 0u;
    if (minute_steps >= HEALTH_ACTIVE_MINUTE_STEPS)
    {
        if (s_active_minutes < UINT16_MAX)
        {
            s_active_minutes++;
        }
        active_minutes = s_active_minutes;
    }
    mutex_give(s_state_mutex);

    if (active_minutes != 0u)
    {
        APP_LOGI("active minute: steps=%u today_active_min=%u",
                 (unsigned)minute_steps, (unsigned)active_minutes);
    }
}

void health_worker_note_hr(uint8_t bpm)
{
    if (bpm == 0u || s_state_mutex == NULL)
    {
        return;
    }

    const uint32_t ts = app_period_now();
    if (ts == 0u)
    {
        return;
    }

    mutex_take(s_state_mutex);
    s_today_hr_bpm = bpm;
    s_today_hr_ts  = ts;
    mutex_give(s_state_mutex);
}

static void pedometer_update_cb(const health_pedometer_t *info, void *context)
{
    (void)context;
    uint32_t dist_cm  = (uint32_t)info->distance_q4_cm >> 4;
    uint32_t cal_x100 = ((uint32_t)info->calories_q2 * 100u) >> 2;

    mutex_take(s_state_mutex);

    /* Feed both totals from the same sample, under one lock, so no reader can
     * see a step counted in neither. The bucket is what gets persisted; the day
     * total is what a watch face shows, and it must not wait for the next
     * flush to move.
     *
     * No day-rollover check here: this runs inside the 25 Hz sample path and
     * reading the RTC costs three posix calls. Rollover is detected when a
     * total is read or flushed instead, which is where it was always handled. */
    s_bucket_acc.steps         += info->steps;
    s_bucket_acc.distance_cm   += dist_cm;
    s_bucket_acc.calories_x100 += cal_x100;
    s_bucket_last_mode          = (uint8_t)info->mode;
    s_bucket_samples++;

    s_today_acc.steps         += info->steps;
    s_today_acc.distance_cm   += dist_cm;
    s_today_acc.calories_x100 += cal_x100;
    s_minute_steps            += info->steps;

    uint32_t bucket_steps = s_bucket_acc.steps;
    uint32_t today_steps  = s_today_acc.steps;
    uint32_t now_ms = (uint32_t)os_sys_time_get();
    bool publish_today = (now_ms - s_last_today_publish_ms) >= 1000u;
    if (publish_today)
    {
        s_last_today_publish_ms = now_ms;
    }
    mutex_give(s_state_mutex);

    health_workout_on_motion(info->steps, dist_cm, cal_x100,
                             (uint8_t)info->mode);

    if (publish_today)
    {
        app_health_publish_steps_updated(today_steps);
    }

    APP_LOGI("pedo update: +%u steps mode=%u dist=%ucm bucket=%u today=%u",
             (unsigned)info->steps, (unsigned)info->mode,
             (unsigned)dist_cm, (unsigned)bucket_steps, (unsigned)today_steps);
}

/* health_algorithm_init takes pointers that MUST outlive the SDK's use of them. */
static health_profile_t s_profile;

/* True when the profile in effect differs from the one last handed over. */
static bool refresh_profile(void)
{
    app_setting_body_profile_t user;
    app_setting_get_body_profile(&user);
    /* The algorithm counts in 0.5 cm and 0.5 kg. */
    const uint16_t height_q1 = (uint16_t)((user.height_mm + 2u) / 5u);
    const uint16_t weight_q1 = (uint16_t)((user.weight_hg + 2u) / 5u);
    if (s_profile.weight_q1 == weight_q1 &&
        s_profile.height_q1 == height_q1 &&
        s_profile.age_years == user.age &&
        s_profile.male == user.male)
    {
        return false;
    }
    s_profile.weight_q1 = weight_q1;
    s_profile.height_q1 = height_q1;
    s_profile.age_years = user.age;
    s_profile.male = user.male;
    APP_LOGI("profile: height_q1=%u weight_q1=%u age=%u male=%u rev=%u",
             (unsigned)height_q1, (unsigned)weight_q1, (unsigned)user.age,
             (unsigned)user.male, (unsigned)user.revision);
    return true;
}

static void sleep_live_cb(health_sleep_state_t state, uint32_t emit_ms,
                          uint32_t offset_min, void *context)
{
    (void)emit_ms;
    (void)context;
    health_night_on_live((uint8_t)state, health_algorithm_sleep_clock(0u),
                         offset_min);
}

static void sleep_record_cb(health_sleep_state_t state, uint32_t emit_ms,
                            uint32_t offset_min, void *context)
{
    (void)emit_ms;
    (void)context;
    health_night_on_record((uint8_t)state, health_algorithm_sleep_clock(0u),
                           offset_min);
}

static bool health_algorithm_driver_init(uint32_t odr_hz)
{
    static health_sensor_t sensor =
    {
        .odr_q10 = HEALTH_ODR_HZ * 1024u,
        .x_position = 0,
        .z_position = 0,
    };
    static health_callbacks_t callbacks =
    {
        .pedometer = pedometer_update_cb,
        .sleep = sleep_live_cb,
        .sleep_record = sleep_record_cb,
    };
    sensor.odr_q10 = odr_hz * 1024u;
    (void)refresh_profile();
    health_result_t result = health_algorithm_init(&s_profile, &sensor,
                                                   &callbacks);
    APP_LOGI("health_algorithm_init result=%d", (int)result);
    return result == HEALTH_OK || result == HEALTH_SLEEP_ONLY;
}

/* Put a failed flush's snapshot back into the bucket, folded in with whatever
 * the sample loop collected while the flush was in flight, so a rejected write
 * costs no steps. The today total is untouched here — it never lost the
 * samples in the first place, since flush does not drain it. */
static void bucket_merge_back(const health_acc_t *snap, uint8_t mode,
                              bool sampled, bool partial)
{
    mutex_take(s_state_mutex);
    s_bucket_acc.steps         += snap->steps;
    s_bucket_acc.distance_cm   += snap->distance_cm;
    s_bucket_acc.calories_x100 += snap->calories_x100;
    s_bucket_sampled |= sampled;
    s_bucket_partial |= partial;
    if (s_bucket_samples == 0u)
    {
        s_bucket_last_mode = mode;
    }
    mutex_give(s_state_mutex);
}

/* Render the today accumulator into the record-facing units the rollup uses.
 * Rounding happens here, once per read, rather than on every callback.
 * Caller must hold s_state_mutex. */
static void today_snapshot(health_daily_rollup_t *out)
{
    out->steps          = s_today_acc.steps;
    out->distance_m     = s_today_acc.distance_cm / 100u;
    out->calories_dkcal = s_today_acc.calories_x100 / 10000u;
    out->active_minutes = (s_active_minutes > UINT16_MAX)
                              ? UINT16_MAX
                              : (uint16_t)s_active_minutes;
    out->hr_bpm = (s_today_hr_bpm != 0u) ? s_today_hr_bpm
                                         : HEALTH_ROLLUP_HR_NONE;
    out->hr_ts  = (s_today_hr_ts != 0u) ? s_today_hr_ts
                                        : HEALTH_ROLLUP_HR_TS_NONE;
}

/* --------------------------------------------------------------
 * Flush path.
 *
 * A TSDB record cannot be extended, so only a closed quarter is written there,
 * by the bucket-boundary tick. A session that stops early parks its bucket in
 * KV, and the next one picks it up.
 *
 * Both describe [ts, ts + 15 minutes), even when PARTIAL_BUCKET says only part
 * of that interval was sampled. The today total is fed directly by the sample
 * callback and is never drained here.
 *
 * A sampled bucket is written even when nothing moved: a missing record means
 * "not sampled". A rejected write puts the snapshot back into the bucket.
 * -------------------------------------------------------------- */
static health_pedo_record_t make_record(uint32_t ts, const health_acc_t *acc,
                                        uint8_t mode, bool partial)
{
    /* Clip to the record field widths. calories_x100 units are 0.01 cal, so
     * 0.1 kcal is 10000 of them. */
    const uint32_t dist_m = acc->distance_cm / 100u;
    const uint32_t dkcal = acc->calories_x100 / 10000u;
    const health_pedo_record_t rec =
    {
        .ts     = ts,
        .steps      = (uint16_t)((acc->steps > 0xFFFFu) ? 0xFFFFu : acc->steps),
        .distance_m = (uint16_t)((dist_m > 0xFFFFu) ? 0xFFFFu : dist_m),
        .calories_dkcal = (uint16_t)((dkcal > 0xFFFFu) ? 0xFFFFu : dkcal),
        .hr_avg     = 0,
        .bucket_min = (uint8_t)HEALTH_BUCKET_MIN,
        .mode       = mode,
        .flags      = partial ? HEALTH_RECORD_FLAG_PARTIAL_BUCKET : 0u,
    };
    return rec;
}

static void flush_step_bucket(uint32_t boundary_sec)
{
    mutex_take(s_flush_mutex);
    if (discard_is_requested())
    {
        mutex_give(s_flush_mutex);
        return;
    }

    /* Snapshot and clear the current bucket before writing it. */
    health_acc_t snap;
    uint8_t      mode;
    bool         sampled;
    bool         partial;
    mutex_take(s_state_mutex);
    snap = s_bucket_acc;
    mode = s_bucket_last_mode;
    sampled = s_bucket_sampled;
    partial = s_bucket_partial;
    memset(&s_bucket_acc, 0, sizeof(s_bucket_acc));
    s_bucket_samples = 0u;
    s_bucket_sampled = false;
    s_bucket_partial = false;
    mutex_give(s_state_mutex);

    if (!sampled && snap.steps == 0u && snap.distance_cm < 100u &&
        snap.calories_x100 < 10000u)
    {
        bucket_merge_back(&snap, mode, false, false);
        mutex_give(s_flush_mutex);
        return;
    }

    if (boundary_sec < HEALTH_BUCKET_SEC)
    {
        APP_LOGE("flush rejected: bucket start is invalid");
        bucket_merge_back(&snap, mode, sampled, partial);
        mutex_give(s_flush_mutex);
        return;
    }

    health_pedo_record_t rec =
        make_record(boundary_sec - HEALTH_BUCKET_SEC, &snap, mode, partial);

    int append_rc = health_db_append_pedo(&rec);
    if (append_rc != 0)
    {
        APP_LOGE("flush failed rc=%d; data retained in accumulator", append_rc);
        bucket_merge_back(&snap, mode, sampled,
                          partial && append_rc != -EEXIST);
        mutex_give(s_flush_mutex);
        return;
    }

    health_db_clear_open_bucket();

    /* Carry what the record units cannot hold, so that the records plus the
     * bucket still add up to today's totals. */
    const health_acc_t rest =
    {
        .distance_cm = snap.distance_cm % 100u,
        .calories_x100 = snap.calories_x100 % 10000u,
    };
    bucket_merge_back(&rest, mode, false, false);

    /* The today total already includes this bucket — it was accumulated as the
     * samples arrived — so just snapshot it for the event. */
    health_daily_rollup_t today;
    mutex_take(s_state_mutex);
    today_snapshot(&today);
    mutex_give(s_state_mutex);

    APP_LOGI("flushed: steps=%u dist=%um cal=%u.%u kcal (today: %u steps)",
             (unsigned)rec.steps, (unsigned)rec.distance_m,
             (unsigned)(rec.calories_dkcal / 10u),
             (unsigned)(rec.calories_dkcal % 10u),
             (unsigned)today.steps);

    app_health_publish_steps_updated(today.steps);
    mutex_give(s_flush_mutex);
}

/* Bucket boundary reached — write the closed bucket to the TSDB now.
 *
 * Runs on app_task, i.e. the flash write happens on the event dispatcher.
 * That is deliberate: the caller sees the record land as a direct consequence
 * of the tick, with no latch or hand-off in between. The cost is that a TSDB
 * append which happens to trigger a 4 KB sector erase stalls event dispatch
 * for the duration of the erase.
 *
 * A stopped session's bucket is written here too, at the end of its quarter. */
void health_worker_on_bucket_boundary(uint32_t boundary_sec)
{
    if (boundary_sec == 0u) { return; }

    flush_step_bucket(boundary_sec);
}

/* The bucket stays in RAM; the KV copy is for the next boot. */
static void park_bucket(void)
{
    const uint32_t now = app_period_now();
    mutex_take(s_flush_mutex);
    mutex_take(s_state_mutex);
    const bool sampled = s_bucket_sampled;
    s_bucket_partial = true;
    const health_pedo_record_t rec =
        make_record(now - (now % HEALTH_BUCKET_SEC), &s_bucket_acc,
                    s_bucket_last_mode, true);
    mutex_give(s_state_mutex);
    if (now != 0u && sampled && !discard_is_requested() &&
        health_db_save_open_bucket(&rec) != 0)
    {
        APP_LOGE("could not park the open bucket");
    }
    mutex_give(s_flush_mutex);
}

/* After a reboot: continue the parked bucket, or write it if its quarter has
 * ended. A rejected write carries the steps into the current bucket, as a
 * rejected flush does, unless they belong to another day. Caller holds
 * s_flush_mutex. */
static void restore_open_bucket(uint32_t now)
{
    health_pedo_record_t rec;
    mutex_take(s_state_mutex);
    const bool have_bucket = s_bucket_sampled;
    mutex_give(s_state_mutex);
    if (have_bucket || !health_db_load_open_bucket(&rec))
    {
        return;
    }

    bool carry = (rec.ts == now - (now % HEALTH_BUCKET_SEC));
    if (!carry)
    {
        const int rc = health_db_append_pedo(&rec);
        if (rc != 0)
        {
            APP_LOGE("parked bucket not stored rc=%d", rc);
            carry = (rc == -EEXIST || rc == -ERANGE) &&
                    rec.ts / HEALTH_DAY_SEC == now / HEALTH_DAY_SEC;
        }
        if (rc == 0 || (rc != -EIO && !carry))
        {
            health_db_clear_open_bucket();
        }
    }
    if (carry)
    {
        const health_acc_t acc =
        {
            .steps = rec.steps,
            .distance_cm = (uint32_t)rec.distance_m * 100u,
            .calories_x100 = (uint32_t)rec.calories_dkcal * 10000u,
        };
        bucket_merge_back(&acc, rec.mode, true, true);
    }
}

void app_health_flush(void)
{
    park_bucket();
    health_night_park(app_period_now());
}

/* --------------------------------------------------------------
 * Stored activity: today's totals and range queries.
 * -------------------------------------------------------------- */

typedef struct
{
    health_acc_t acc;
    uint32_t     first_ts; /* 0 when no record */
    uint32_t     last_ts;
    uint16_t     buckets;
} range_sum_t;

static void range_add_record(const health_pedo_record_t *rec, void *user)
{
    range_sum_t *sum = (range_sum_t *)user;
    sum->acc.steps         += rec->steps;
    sum->acc.distance_cm   += (uint32_t)rec->distance_m * 100u;
    sum->acc.calories_x100 += (uint32_t)rec->calories_dkcal * 10000u;
    if (sum->first_ts == 0u)
    {
        sum->first_ts = rec->ts;
    }
    sum->last_ts = rec->ts;
    sum->buckets++;
}

static void acc_add(health_acc_t *to, const health_acc_t *from)
{
    to->steps         += from->steps;
    to->distance_cm   += from->distance_cm;
    to->calories_x100 += from->calories_x100;
}

/* Rebuild the totals of @p day. @c include_bucket is false at a rollover, when
 * the bucket still belongs to the day before. Caller holds s_flush_mutex. */
static bool today_load(uint32_t day, bool include_bucket)
{
    range_sum_t sum = {0};
    const uint32_t from = day * HEALTH_DAY_SEC;
    const int rc = health_db_pedo_foreach(from, from + HEALTH_DAY_SEC,
                                          range_add_record, &sum);
    if (rc != 0)
    {
        APP_LOGE("today restore failed rc=%d", rc);
        return false;
    }

    const bool sampling = health_worker_is_running();
    mutex_take(s_state_mutex);
    if (include_bucket)
    {
        acc_add(&sum.acc, &s_bucket_acc);
    }
    if (!s_today_valid || day != s_today_day)
    {
        s_minute_steps   = 0u;
        s_active_minutes = 0u;
        s_today_hr_bpm   = 0u;
        s_today_hr_ts    = 0u;
    }
    s_today_acc = sum.acc;
    s_today_day = day;
    s_today_valid = true;
    s_last_today_publish_ms = (uint32_t)os_sys_time_get();
    if (sampling)
    {
        s_today_asof_ms = s_last_today_publish_ms;
    }
    mutex_give(s_state_mutex);

    APP_LOGI("today totals: day=%u records=%u steps=%u",
             (unsigned)day, (unsigned)sum.buckets, (unsigned)sum.acc.steps);
    return true;
}

/* Reload the totals if the wall clock has left the day they belong to, or if a
 * running session has none yet. */
static void today_follow_clock(bool include_bucket)
{
    const uint32_t now = app_period_now();
    if (now == 0u || s_flush_mutex == NULL)
    {
        return;
    }

    const uint32_t day = now / HEALTH_DAY_SEC;
    health_daily_rollup_t today;
    const bool running = health_worker_is_running() && !stop_is_requested();
    bool loaded = false;
    mutex_take(s_flush_mutex);
    mutex_take(s_state_mutex);
    const bool stale = s_today_valid ? (day != s_today_day) : running;
    mutex_give(s_state_mutex);
    if (stale && today_load(day, include_bucket))
    {
        loaded = true;
        mutex_take(s_state_mutex);
        today_snapshot(&today);
        mutex_give(s_state_mutex);
    }
    mutex_give(s_flush_mutex);

    if (loaded)
    {
        app_health_publish_steps_updated(today.steps);
    }
}

void health_worker_on_day_changed(void)
{
    today_follow_clock(false);
}

void health_worker_sync_day(void)
{
    today_follow_clock(true);
}

/* Days since 1970-01-01 of a YYYYMMDD date; false if there is no such date. */
static bool date_to_day(uint32_t yyyymmdd, uint32_t *day)
{
    struct tm calendar =
    {
        .tm_year = (int)(yyyymmdd / 10000u) - 1900,
        .tm_mon = (int)((yyyymmdd / 100u) % 100u) - 1,
        .tm_mday = (int)(yyyymmdd % 100u),
    };
    if (yyyymmdd < 20000101u || yyyymmdd > 21001231u)
    {
        return false;
    }

    const time_t when = (time_t)timeutil_timegm64(&calendar);
    struct tm check;
    if (gmtime_r(&when, &check) == NULL ||
        check.tm_mon != (int)((yyyymmdd / 100u) % 100u) - 1 ||
        check.tm_mday != (int)(yyyymmdd % 100u))
    {
        return false;
    }
    *day = (uint32_t)((uint64_t)when / HEALTH_DAY_SEC);
    return true;
}

int app_health_activity_query(uint32_t yyyymmdd, uint16_t start_min,
                              uint16_t span_min, health_activity_span_t *out)
{
    uint32_t day = 0u;
    if (out == NULL || span_min == 0u ||
        (uint32_t)start_min + span_min > HEALTH_DAY_SEC / 60u ||
        !date_to_day(yyyymmdd, &day))
    {
        return -EINVAL;
    }
    if (s_flush_mutex == NULL)
    {
        return -EIO;
    }

    const uint32_t day_start = day * HEALTH_DAY_SEC;
    const uint32_t from = day_start + (uint32_t)start_min * 60u;
    const uint32_t to = from + (uint32_t)span_min * 60u;
    range_sum_t sum = {0};

    /* Holding off flushes keeps the bucket from being counted twice. */
    mutex_take(s_flush_mutex);
    const int rc = health_db_pedo_foreach(from, to, range_add_record, &sum);
    if (rc == 0)
    {
        const uint32_t now = app_period_now();
        const uint32_t current = now - (now % HEALTH_BUCKET_SEC);
        mutex_take(s_state_mutex);
        if (s_bucket_sampled && current >= from && current < to)
        {
            acc_add(&sum.acc, &s_bucket_acc);
            if (sum.last_ts != current)
            {
                sum.buckets++;
            }
            if (sum.first_ts == 0u)
            {
                sum.first_ts = current;
            }
        }
        mutex_give(s_state_mutex);
    }
    mutex_give(s_flush_mutex);
    if (rc != 0)
    {
        return rc;
    }

    out->steps = sum.acc.steps;
    out->distance_m = sum.acc.distance_cm / 100u;
    out->calories_dkcal = sum.acc.calories_x100 / 10000u;
    out->buckets = sum.buckets;
    out->first_min = (sum.first_ts == 0u)
                         ? -1
                         : (int16_t)((sum.first_ts - day_start) / 60u);
    return 0;
}

int app_health_sleep_query(uint32_t yyyymmdd, health_night_t *out)
{
    uint32_t day = 0u;
    if (out == NULL || !date_to_day(yyyymmdd, &day))
    {
        return -EINVAL;
    }
    return health_night_load(day, out);
}

int app_health_sleep_stages(uint32_t yyyymmdd, uint16_t first,
                            app_health_sleep_stage_t *out, size_t max)
{
    health_night_t night;
    if (out == NULL)
    {
        return -EINVAL;
    }
    const int rc = app_health_sleep_query(yyyymmdd, &night);
    return rc != 0 ? rc : health_night_stages(&night, first, out, max);
}

int app_health_sleep_today(health_night_t *out)
{
    const uint32_t now = app_period_now();
    if (out == NULL || now == 0u)
    {
        return -EINVAL;
    }
    return health_night_load_cached(now / HEALTH_DAY_SEC, out);
}

/* Throw away everything accumulated for today. Used by the explicit-unbind
 * path so a later bind by a different user cannot inherit a stranger's step
 * count. Reached both from the worker's own exit path and from
 * health_worker_stop() when no worker is running. */
static void discard_today(void)
{
    mutex_take(s_flush_mutex);
    mutex_take(s_state_mutex);
    memset(&s_bucket_acc, 0, sizeof(s_bucket_acc));
    s_bucket_last_mode = 0u;
    s_bucket_samples   = 0u;
    s_bucket_sampled   = false;
    s_bucket_partial   = false;
    memset(&s_today_acc, 0, sizeof(s_today_acc));
    s_today_valid    = false;
    s_minute_steps   = 0u;
    s_active_minutes = 0u;
    s_today_hr_bpm   = 0u;
    s_today_hr_ts    = 0u;
    s_last_today_publish_ms = (uint32_t)os_sys_time_get();
    mutex_give(s_state_mutex);
    health_db_clear_open_bucket();
    health_night_discard();
    mutex_give(s_flush_mutex);
    app_health_publish_steps_updated(0);
}

/* --------------------------------------------------------------
 * Task body.
 * -------------------------------------------------------------- */

/* One successful sensor read; @c fed when it carried samples. */
static void note_sensor_read(bool fed)
{
    mutex_take(s_state_mutex);
    s_today_asof_ms = (uint32_t)os_sys_time_get();
    s_bucket_sampled |= fed;
    mutex_give(s_state_mutex);
    if (fed)
    {
        health_workout_on_sample();
    }
}

static void note_sensor_fault(void)
{
    mutex_take(s_state_mutex);
    s_bucket_partial = true;
    mutex_give(s_state_mutex);
    app_health_set_accel_fault(true);
}

/* Applied between feeds, which keeps the algorithm calls serialised. */
static void apply_profile_changes(void)
{
    if (refresh_profile() &&
        health_algorithm_update_profile(&s_profile) != HEALTH_OK)
    {
        APP_LOGW("profile not applied to the step algorithm");
    }
}

/* Written on this task rather than on the event dispatcher: a night can be
 * released in one go. */
static void store_sleep(uint32_t now)
{
    if (!health_night_needs_write(now))
    {
        return;
    }
    mutex_take(s_flush_mutex);
    if (!discard_is_requested())
    {
        health_night_write(now);
    }
    mutex_give(s_flush_mutex);
}

static void feed_algorithm(const int16_t *xyz, uint16_t count)
{
    /* Sampling only starts on a set clock, so one unreadable moment is bridged
     * by the last value. */
    static uint32_t s_wall_sec;
    const uint32_t now = app_period_now();
    if (now != 0u)
    {
        s_wall_sec = now;
    }

    const uint32_t now_ms = (uint32_t)os_sys_time_get();
    uint8_t bpm = 0u;
    const bool hr_updated = health_hrm_take_reading(&bpm);
    const health_input_t input =
    {
        .xyz = xyz,
        .count = count,
        .last_sample_ms = now_ms,
        .hr_bpm = bpm,
        .hr_updated = hr_updated,
        .worn = health_night_worn(xyz, count, now_ms),
    };
    (void)health_algorithm_feed_at(&input, s_wall_sec);
    store_sleep(s_wall_sec);
}

/* Sampling stops: whatever sleep is in progress ends here. */
static void end_sleep_session(void)
{
    const uint32_t now = app_period_now();
    if (now == 0u || discard_is_requested())
    {
        return;
    }
    health_algorithm_end_sleep(now, true);
    store_sleep(now);
}

/* Sample until a stop is requested. */
static void worker_session(void)
{
#if !HEALTH_USE_SD001_SAMPLE
    /* posix_port_init_all is idempotent internally in every example we've
     * seen, but the health path may be the first caller; leave the guard
     * here so we don't depend on that. */
    static bool s_posix_inited = false;
    if (!s_posix_inited) { posix_port_init_all(); s_posix_inited = true; }

    posix_fd_t gs = posix_open("/dev/gsensor0");
    if (gs == POSIX_FD_NULL)
    {
        APP_LOGE("open /dev/gsensor0 failed");
        app_health_set_accel_fault(true);
        return;
    }

    posix_gsensor_config_t cfg =
    {
        .range     = POSIX_GSENSOR_RANGE_2G,
        .odr_hz    = HEALTH_ODR_HZ,
        .low_power = 0,
        .use_irq   = 0,
    };
    if (posix_ioctl(gs, POSIX_GSENSOR_IOCTL_SET_CONFIG, &cfg) != 0)
    {
        APP_LOGE("gsensor SET_CONFIG failed");
        app_health_set_accel_fault(true);
        posix_close(gs);
        return;
    }

    /* The worker is the only FIFO consumer; keep the batch buffers off the
     * task stack. */
    static posix_gsensor_fifo_t s_fifo;
    static int16_t s_fifo_xyz[POSIX_GSENSOR_FIFO_MAX * 3u];
    bool use_fifo = true;
    uint32_t read_errors = 0u;
#endif

    if (!health_algorithm_driver_init(HEALTH_ODR_HZ))
    {
        APP_LOGE("health_algorithm_init failed");
#if !HEALTH_USE_SD001_SAMPLE
        posix_close(gs);
#endif
        return;
    }
    uint8_t stale_bpm;
    (void)health_hrm_take_reading(&stale_bpm);
    health_night_session_begin();
#if HEALTH_USE_SD001_SAMPLE
    s_sample_index = 0u;
    APP_LOGW("using embedded SD_001 sample as pedometer input");
#endif

    const uint32_t period_ms = 1000u / HEALTH_ODR_HZ;

    /* The loop only samples; persisting a bucket is driven from outside, by
     * EVT_TIME_TICK_15MIN landing in health_worker_on_bucket_boundary(). */
    APP_LOGI("worker started: %uHz, bucket=%umin (flush driven by "
             "EVT_TIME_TICK_15MIN)",
             (unsigned)HEALTH_ODR_HZ, (unsigned)HEALTH_BUCKET_MIN);

    while (!stop_is_requested())
    {
        apply_profile_changes();
        health_workout_poll();
#if HEALTH_USE_SD001_SAMPLE
        int16_t accs[3] =
        {
            gsa_sample_25hz_sd001[s_sample_index][0],
            gsa_sample_25hz_sd001[s_sample_index][1],
            gsa_sample_25hz_sd001[s_sample_index][2],
        };
        s_sample_index++;
        if (s_sample_index >= GSA_SAMPLE_25HZ_SD001_N)
        {
            s_sample_index = 0u;
            APP_LOGI("SD_001 sample restarted");
        }
        feed_algorithm(accs, 1u);
        note_sensor_read(true);
        os_delay(period_ms);
#else
        if (use_fifo)
        {
            int rc = posix_ioctl(gs, POSIX_GSENSOR_IOCTL_READ_FIFO, &s_fifo);
            if (rc == POSIX_ERR_NOSUPP)
            {
                APP_LOGW("gsensor FIFO unsupported; falling back to polling");
                use_fifo = false;
                continue;
            }
            if (rc != POSIX_OK)
            {
                if ((read_errors++ % 10u) == 0u)
                {
                    APP_LOGE("gsensor FIFO read failed rc=%d", rc);
                }
                if (read_errors >= HEALTH_ACCEL_FAULT_ERRORS)
                {
                    note_sensor_fault();
                }
                os_delay(HEALTH_GSENSOR_FIFO_POLL_MS);
                continue;
            }
            read_errors = 0u;
            app_health_set_accel_fault(false);
            note_sensor_read(s_fifo.count > 0u);

            if (s_fifo.overrun)
            {
                APP_LOGW("gsensor FIFO overrun: oldest samples dropped");
            }
            if (s_fifo.count > 0u)
            {
                for (uint8_t i = 0u; i < s_fifo.count; i++)
                {
                    s_fifo_xyz[3u * i + 0u] = (int16_t)((s_fifo.samples[i].x * 512) / 1000);
                    s_fifo_xyz[3u * i + 1u] = (int16_t)((s_fifo.samples[i].y * 512) / 1000);
                    s_fifo_xyz[3u * i + 2u] = (int16_t)((s_fifo.samples[i].z * 512) / 1000);
                }
                feed_algorithm(s_fifo_xyz, s_fifo.count);
                for (uint8_t i = 0u; i < s_fifo.count; i++)
                {
                    publish_imu_sample(s_fifo_xyz[3u * i + 0u],
                                       s_fifo_xyz[3u * i + 1u],
                                       s_fifo_xyz[3u * i + 2u]);
                }
            }
            os_delay(HEALTH_GSENSOR_FIFO_POLL_MS);
        }
        else
        {
            posix_gsensor_axis_t axis = {0};
            if (posix_read(gs, &axis, sizeof(axis)) == (posix_ssize_t)sizeof(axis))
            {
                read_errors = 0u;
                app_health_set_accel_fault(false);
                int16_t accs[3] =
                {
                    (int16_t)((axis.x * 512) / 1000),
                    (int16_t)((axis.y * 512) / 1000),
                    (int16_t)((axis.z * 512) / 1000),
                };
                feed_algorithm(accs, 1u);
                note_sensor_read(true);
                publish_imu_sample(accs[0], accs[1], accs[2]);
            }
            else
            {
                if (++read_errors >= HEALTH_ACCEL_FAULT_ERRORS)
                {
                    note_sensor_fault();
                }
            }
            os_delay(period_ms);
        }
#endif
    }

    /* No-ops when the session is being discarded. */
    end_sleep_session();
    park_bucket();
#if !HEALTH_USE_SD001_SAMPLE
    posix_close(gs);
#endif
    APP_LOGI("worker stopped");
}

/* The task outlives its sessions: a task that deletes itself does not give its
 * OSIF slot back, so it could not be created again. */
static void worker_fn(void *context)
{
    (void)context;

    for (;;)
    {
        (void)os_sem_take(s_wake_sem, 0xFFFFFFFFu);
        worker_session();

        bool discard;
        do
        {
            uint32_t key = os_lock();
            discard = s_discard_requested;
            s_discard_requested = false;
            if (!discard)
            {
                s_stop_requested = false;
                s_worker_running = false;
            }
            os_unlock(key);
            if (discard)
            {
                discard_today();
            }
        }
        while (discard);
        app_health_notify_accel();
    }
}

/* --------------------------------------------------------------
 * Public API.
 * -------------------------------------------------------------- */

int health_worker_init(void)
{
    if (s_state_mutex == NULL && !os_mutex_create(&s_state_mutex))
    {
        return -ENOMEM;
    }
    if (s_flush_mutex == NULL && !os_mutex_create(&s_flush_mutex))
    {
        return -ENOMEM;
    }
    if (s_wake_sem == NULL && !os_sem_create(&s_wake_sem, "health", 0u, 1u))
    {
        return -ENOMEM;
    }
    return 0;
}

int health_worker_start(void)
{
    uint32_t key = os_lock();
    if (s_worker_running)
    {
        os_unlock(key);
        APP_LOGW("health worker already running");
        return -EBUSY;
    }
    s_worker_running = true;
    s_stop_requested = false;
    s_discard_requested = false;
    os_unlock(key);

    if (s_worker_task_handle == NULL &&
        !os_task_create(&s_worker_task_handle, "health", worker_fn, NULL,
                        HEALTH_WORKER_STACK, HEALTH_WORKER_PRIO))
    {
        key = os_lock();
        s_worker_running = false;
        os_unlock(key);
        os_mem_peek_printf();
        APP_LOGE("health worker task creation failed");
        return -ENOMEM;
    }

    health_daily_rollup_t today;
    const uint32_t now = app_period_now();
    mutex_take(s_flush_mutex);
    if (now != 0u)
    {
        health_night_recover();
        restore_open_bucket(now);
        today_load(now / HEALTH_DAY_SEC, true);
    }
    mutex_take(s_state_mutex);
    s_bucket_partial = true; /* sampling starts inside the bucket */
    today_snapshot(&today);
    mutex_give(s_state_mutex);
    mutex_give(s_flush_mutex);

    (void)os_sem_give(s_wake_sem);
    app_health_publish_steps_updated(today.steps);
    app_health_notify_accel();
    return 0;
}

void health_worker_stop(health_stop_mode_t mode)
{
    bool discard = (mode == HEALTH_STOP_DISCARD);
    uint32_t key = os_lock();
    bool running = s_worker_running;
    if (running)
    {
        if (discard) { s_discard_requested = true; }
        s_stop_requested = true;
    }
    os_unlock(key);

    /* A running worker discards on its way out; if none is running there is
     * nobody to do it, so clear the state here. */
    if (!running && discard)
    {
        discard_today();
    }
}

int health_worker_hide_history(void)
{
    /* Keeps a flush or a query from straddling the cut-off. */
    mutex_take(s_flush_mutex);
    const int rc = health_db_hide_history();
    mutex_give(s_flush_mutex);
    health_night_refresh();
    return rc;
}

bool health_worker_is_stopping(void)
{
    return stop_is_requested();
}

bool health_worker_is_running(void)
{
    uint32_t key = os_lock();
    bool running = s_worker_running;
    os_unlock(key);
    return running;
}


/* Today's totals, current as of the last sample — the accumulator behind this
 * is fed by pedometer_update_cb, not by flush, so a walk in progress is
 * already reflected here. */
void health_worker_get_today(health_daily_rollup_t *out)
{
    if (out == NULL) { return; }
    mutex_take(s_state_mutex);
    today_snapshot(out);
    mutex_give(s_state_mutex);
}

bool app_health_get_today_age(uint32_t *age_s)
{
    if (s_state_mutex == NULL)
    {
        return false;
    }
    mutex_take(s_state_mutex);
    const bool valid = s_today_valid;
    if (valid && age_s != NULL)
    {
        *age_s = ((uint32_t)os_sys_time_get() - s_today_asof_ms) / 1000u;
    }
    mutex_give(s_state_mutex);
    return valid;
}
