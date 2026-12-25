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
 *
 * Persisting is driven from outside this task: EVT_TIME_TICK_15MIN arrives on
 * app_task, and health_worker_on_bucket_boundary() drains s_bucket_acc, builds
 * a health_pedo_record_t stamped with the closed bucket's start boundary, hands it
 * to health_db_append, snapshots today and notifies app_health — all on the
 * event dispatcher, so a sector erase there stalls event dispatch.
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

#include "app_health_internal.h"
#include "app_event.h"
#include "app_event_defs.h"
#include "posix.h"
#include "posix_port.h"
#include "ioctls/posix_ioctl_rtc.h"
#include "app_log.h"

#include <errno.h>
#include <string.h>

#include <os_sched.h>
#include <os_sync.h>
#include <os_task.h>
#include <os_mem.h>

static posix_fd_t s_rtc_fd = POSIX_FD_NULL;

/* Feed one sensor frame to the 0x17 debug ring buffer. The board carries a
 * 3-axis SC7A20-A, so gyro x/y/z stay zero and the wire layout stays 6-axis. */
static void publish_imu_sample(int16_t ax, int16_t ay, int16_t az)
{
    const int16_t sample[6] = { ax, ay, az, 0, 0, 0 };
    (void)app_event_publish(EVT_IMU_SAMPLE, sample, sizeof(sample));
}

/* Wall clock seconds from the POSIX RTC device; 0 when unreadable. */
static uint32_t rtc_now(void)
{
    if (s_rtc_fd == POSIX_FD_NULL)
    {
        (void)posix_port_init_all();
        s_rtc_fd = posix_open("/dev/rtc0");
    }

    uint32_t sec = 0u;
    if (s_rtc_fd == POSIX_FD_NULL ||
        posix_ioctl(s_rtc_fd, POSIX_RTC_IOCTL_GET_EPOCH, &sec) != POSIX_OK)
    {
        return 0u;
    }
    return sec;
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

static health_acc_t s_bucket_acc;
static uint8_t      s_bucket_last_mode;
static uint32_t     s_bucket_samples;
static uint32_t     s_last_today_publish_ms;

/* Zeroed by health_worker_on_day_changed(); app_period owns the notion of
 * "the wall-clock day rolled over", so no day index is tracked here. */
static health_acc_t s_today_acc;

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

/* Runs on app_task. A couple of stores under the state lock. */
void health_worker_on_day_changed(void)
{
    mutex_take(s_state_mutex);
    memset(&s_today_acc, 0, sizeof(s_today_acc));
    s_minute_steps   = 0u;
    s_active_minutes = 0u;
    s_today_hr_bpm   = 0u;
    s_today_hr_ts    = 0u;
    s_last_today_publish_ms = (uint32_t)os_sys_time_get();
    mutex_give(s_state_mutex);
    app_health_publish_steps_updated(0);
    APP_LOGI("wall-clock day changed: today totals reset");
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

    const uint32_t ts = rtc_now();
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

    if (publish_today)
    {
        app_health_publish_steps_updated(today_steps);
    }

    APP_LOGI("pedo update: +%u steps mode=%u dist=%ucm bucket=%u today=%u",
             (unsigned)info->steps, (unsigned)info->mode,
             (unsigned)dist_cm, (unsigned)bucket_steps, (unsigned)today_steps);
}

static bool health_algorithm_driver_init(uint32_t odr_hz)
{
    /* health_algorithm_init takes pointers that MUST outlive the SDK's use of them;
     * keep them file-static so the memory is trivially long-lived. */
    static health_profile_t profile =
    {
        .weight_q1 = 130, .height_q1 = 340,
        .age_years = 30, .male = true,
    };
    static health_sensor_t sensor =
    {
        .odr_q10 = HEALTH_ODR_HZ * 1024u,
        .x_position = 0,
        .z_position = 0,
    };
    static health_callbacks_t callbacks =
    {
        .pedometer = pedometer_update_cb,
    };
    sensor.odr_q10 = odr_hz * 1024u;
    health_result_t result = health_algorithm_init(&profile, &sensor, &callbacks);
    APP_LOGI("health_algorithm_init result=%d", (int)result);
    return result == HEALTH_OK || result == HEALTH_SLEEP_ONLY;
}

/* Put a failed flush's snapshot back into the bucket, folded in with whatever
 * the sample loop collected while the flush was in flight, so a rejected write
 * costs no steps. The today total is untouched here — it never lost the
 * samples in the first place, since flush does not drain it. */
static void bucket_merge_back(const health_acc_t *snap, uint8_t mode)
{
    mutex_take(s_state_mutex);
    s_bucket_acc.steps         += snap->steps;
    s_bucket_acc.distance_cm   += snap->distance_cm;
    s_bucket_acc.calories_x100 += snap->calories_x100;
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
 * Two callers: the bucket-boundary tick (on app_task, via
 * health_worker_on_bucket_boundary) and the worker's own stop path.
 *
 * @c boundary_sec is the closing boundary reported by app_period. A scheduled
 * flush uses the preceding natural-quarter boundary as the record timestamp.
 * A partial flush passes 0 and maps the current time to the start of its
 * natural-quarter bucket. Thus every record describes [ts, ts + 15 minutes),
 * even when PARTIAL_BUCKET says only part of that logical interval was sampled.
 *
 * Drains the bucket only — the today total is fed directly by the sample
 * callback and is never drained here, so a flush failure cannot make today's
 * step count go backwards.
 *
 * Empty buckets are skipped so a static device doesn't burn flash on
 * zero-value records. A rejected write puts the snapshot back into the bucket,
 * so no failure path loses steps.
 * -------------------------------------------------------------- */
static void flush_step_bucket(bool partial_bucket, uint32_t boundary_sec)
{
    mutex_take(s_flush_mutex);

    /* Snapshot and clear the current bucket before writing it. */
    health_acc_t snap;
    uint8_t      mode;
    mutex_take(s_state_mutex);
    snap = s_bucket_acc;
    mode = s_bucket_last_mode;
    memset(&s_bucket_acc, 0, sizeof(s_bucket_acc));
    s_bucket_samples = 0u;
    mutex_give(s_state_mutex);

    if (snap.steps == 0 && snap.distance_cm == 0 && snap.calories_x100 == 0)
    {
        mutex_give(s_flush_mutex);
        return;
    }

    /* Clip to record field widths. Overflow is impossible in practice for a
     * 15-minute bucket (200 steps/min * 15 = 3000 << 0xFFFF) but the clip
     * keeps the invariant explicit for future longer buckets. */
    uint32_t steps_clip = (snap.steps > 0xFFFF) ? 0xFFFF : snap.steps;
    uint32_t dist_m     = snap.distance_cm / 100u;
    if (dist_m > 0xFFFF) { dist_m = 0xFFFF; }
    /* calories_x100 units are 0.01 cal; 0.1 kcal is 100 cal = 10000 units. */
    uint32_t calories_dkcal = snap.calories_x100 / 10000u;
    if (calories_dkcal > 0xFFFF) { calories_dkcal = 0xFFFF; }

    const uint32_t bucket_sec = HEALTH_BUCKET_MIN * 60u;
    uint32_t ts;
    if (boundary_sec != 0u)
    {
        if (boundary_sec < bucket_sec)
        {
            APP_LOGE("flush rejected: bucket boundary is invalid");
            bucket_merge_back(&snap, mode);
            mutex_give(s_flush_mutex);
            return;
        }
        ts = boundary_sec - bucket_sec;
    }
    else
    {
        uint32_t now = rtc_now();
        if (now == 0u)
        {
            APP_LOGE("flush rejected: RTC time is invalid");
            bucket_merge_back(&snap, mode);
            mutex_give(s_flush_mutex);
            return;
        }
        ts = now - (now % bucket_sec);
    }
    if (ts == 0u)
    {
        APP_LOGE("flush rejected: bucket start is invalid");
        bucket_merge_back(&snap, mode);
        mutex_give(s_flush_mutex);
        return;
    }

    health_pedo_record_t rec =
    {
        .ts     = ts,
        .steps      = (uint16_t)steps_clip,
        .distance_m = (uint16_t)dist_m,
        .calories_dkcal = (uint16_t)calories_dkcal,
        .hr_avg     = 0,
        .bucket_min = (uint8_t)HEALTH_BUCKET_MIN,
        .mode       = mode,
        .flags      = partial_bucket ? HEALTH_RECORD_FLAG_PARTIAL_BUCKET : 0u,
    };

    int append_rc = health_db_append_pedo(&rec);
    if (append_rc != 0)
    {
        APP_LOGE("flush failed rc=%d; data retained in accumulator", append_rc);
        bucket_merge_back(&snap, mode);
        mutex_give(s_flush_mutex);
        return;
    }

    /* The today total already includes this bucket — it was accumulated as the
     * samples arrived — so just snapshot it for the event. */
    health_daily_rollup_t today;
    mutex_take(s_state_mutex);
    today_snapshot(&today);
    mutex_give(s_state_mutex);

    APP_LOGI("flushed: steps=%u dist=%um cal=%u.%u kcal (today: %u steps)",
             (unsigned)steps_clip, (unsigned)dist_m,
             (unsigned)(calories_dkcal / 10u),
             (unsigned)(calories_dkcal % 10u),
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
 * A no-op when no worker is running: there is no bucket being filled, and
 * flushing would write a record for a period nothing was sampled. */
void health_worker_on_bucket_boundary(uint32_t boundary_sec)
{
    if (boundary_sec == 0u) { return; }

    if (!health_worker_is_running())
    {
        return;
    }

    flush_step_bucket(false, boundary_sec);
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
    memset(&s_today_acc, 0, sizeof(s_today_acc));
    s_minute_steps   = 0u;
    s_active_minutes = 0u;
    s_today_hr_bpm   = 0u;
    s_today_hr_ts    = 0u;
    s_last_today_publish_ms = (uint32_t)os_sys_time_get();
    mutex_give(s_state_mutex);
    mutex_give(s_flush_mutex);
    app_health_publish_steps_updated(0);
}

/* --------------------------------------------------------------
 * Task body.
 * -------------------------------------------------------------- */

static void worker_fn(void *context)
{
    (void)context;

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
        goto done;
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
        goto done;
    }

    /* The worker is the only FIFO consumer; keep the batch buffers off the
     * 1536-byte task stack. */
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
        goto done;
    }
    /* Start the bucket clean; the today total is seeded by start() and must
     * survive a worker restart within the same day. */
    mutex_take(s_state_mutex);
    memset(&s_bucket_acc, 0, sizeof(s_bucket_acc));
    s_bucket_last_mode = 0u;
    s_bucket_samples   = 0u;
    mutex_give(s_state_mutex);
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
        health_input_t input =
        {
            .xyz = accs,
            .count = 1,
            .last_sample_ms = (uint32_t)os_sys_time_get(),
            .hr_bpm = 0,
            .hr_updated = false,
            .worn = true,
        };
        (void)health_algorithm_feed(&input);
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
                    app_health_set_accel_fault(true);
                }
                os_delay(HEALTH_GSENSOR_FIFO_POLL_MS);
                continue;
            }
            read_errors = 0u;
            app_health_set_accel_fault(false);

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
                health_input_t input =
                {
                    .xyz = s_fifo_xyz,
                    .count = s_fifo.count,
                    .last_sample_ms = (uint32_t)os_sys_time_get(),
                    .hr_bpm = 0,
                    .hr_updated = false,
                    .worn = true,
                };
                (void)health_algorithm_feed(&input);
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
                health_input_t input =
                {
                    .xyz = accs,
                    .count = 1,
                    .last_sample_ms = (uint32_t)os_sys_time_get(),
                    .hr_bpm = 0,
                    .hr_updated = false,
                    .worn = true,
                };
                (void)health_algorithm_feed(&input);
                publish_imu_sample(accs[0], accs[1], accs[2]);
            }
            else
            {
                if (++read_errors >= HEALTH_ACCEL_FAULT_ERRORS)
                {
                    app_health_set_accel_fault(true);
                }
            }
            os_delay(period_ms);
        }
#endif
    }

    if (discard_is_requested())
    {
        discard_today();
    }
    else
    {
        /* Stop path: one last flush so partial data isn't silently lost. */
        flush_step_bucket(true, 0u);
    }
#if !HEALTH_USE_SD001_SAMPLE
    posix_close(gs);
#endif
    APP_LOGI("worker stopped");

done:
    void *task_handle = s_worker_task_handle;
    s_worker_task_handle = NULL;
    uint32_t key = os_lock();
    s_stop_requested = false;
    s_discard_requested = false;
    s_worker_running = false;
    os_unlock(key);
    app_health_notify_accel();
    (void)os_task_delete(task_handle);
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
    os_unlock(key);

    /* Today's totals are RAM-only and start at zero: nothing is restored from
     * flash, so a reboot mid-day loses the running total by design. The
     * per-bucket records already in the TSDB remain the durable history. */
    mutex_take(s_state_mutex);
    memset(&s_today_acc, 0, sizeof(s_today_acc));
    s_minute_steps   = 0u;
    s_active_minutes = 0u;
    s_today_hr_bpm   = 0u;
    s_today_hr_ts    = 0u;
    s_last_today_publish_ms = (uint32_t)os_sys_time_get();
    mutex_give(s_state_mutex);

    key = os_lock();
    s_stop_requested = false;
    s_discard_requested = false;
    os_unlock(key);

    if (!os_task_create(&s_worker_task_handle, "health", worker_fn, NULL,
                        HEALTH_WORKER_STACK, HEALTH_WORKER_PRIO))
    {
        key = os_lock();
        s_worker_running = false;
        os_unlock(key);
        os_mem_peek_printf();
        APP_LOGE("health worker task creation failed");
        return -ENOMEM;
    }
    app_health_publish_steps_updated(0);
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
