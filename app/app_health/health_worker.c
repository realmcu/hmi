/*
 * health_worker.c
 *
 * Private acquisition task for the health module.
 *
 * Runs at HEALTH_WORKER_PRIO (2), below APP_TASK_PRIORITY (3), so sensor
 * polling, double-tap classification and the HealthAlgorithm feed never
 * preempt the app_task event dispatcher.
 *
 * Data flow, per iteration:
 *
 *   health_imu_read()                       (LSM6DSO FIFO batch)
 *     -> accelerometer 512 LSB/g, gyro 8.75 mdps/LSB, in FIFO order
 *     -> gsensor_double_tap_feed() classifies impact / double tap
 *     -> latest frame + recent-motion history snapshotted under s_state_mutex
 *     -> EVT_IMU_SAMPLE published once per new accelerometer frame
 *     -> when armed (time synced + bound), health_algorithm_feed() updates
 *        the pedometer accumulator (bucket + today rollup)
 *
 * The worker always runs for the tap virtual key and the 0x17 debug stream.
 * Only the pedometer/HealthAlgorithm path is armed by app_health on
 * EVT_TIME_SYNCED + EVT_USER_BOUND and disarmed on EVT_USER_UNBOUND.
 */
#include "app_health_internal.h"
#include "health_hrm.h"
#include "health_imu.h"
#include "gsensor_double_tap.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"
#include "app_pinch.h"

#include "flashdb_registry.h"
#include "health_algorithm.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <os_sched.h>
#include <os_sync.h>
#include <os_task.h>

APP_LOG_MODULE_REGISTER(health_worker);

#define MOTION_HISTORY_N        64u
#define MOTION_MATCH_TOL_MS     40u     /* > one 26 Hz sample period */
#define TODAY_PUBLISH_MS        1000u
#define HEALTH_BUCKET_SEC       (HEALTH_BUCKET_MIN * 60u)
#define HEALTH_IMU_DECIM_RATIO  (HEALTH_IMU_ODR_HZ / HEALTH_ODR_HZ)

#if (HEALTH_IMU_ODR_HZ % HEALTH_ODR_HZ) != 0
#error "HEALTH_IMU_ODR_HZ must be an integer multiple of HEALTH_ODR_HZ"
#endif

/* C18 reference defaults (CUSTOM_XPOS=DOWN, CUSTOM_ZPOS=DOWN). */
#define HEALTH_XPOS             1u
#define HEALTH_ZPOS             1u

typedef struct
{
    uint32_t steps;
    uint32_t distance_cm;
    uint32_t calories_x100;
} health_acc_t;

typedef struct
{
    uint32_t ms;
    int16_t  xyz[3];
} motion_sample_t;

static void       *s_worker_task_handle;
static void       *s_state_mutex;

static bool        s_worker_running;
static bool        s_stop_requested;
static bool        s_discard_requested;

static bool        s_accel_valid;
static bool        s_gyro_valid;
static int16_t     s_accel[3];
static int16_t     s_gyro[3];
static uint32_t    s_read_errors;
static uint16_t    s_sample_count;

/* Pair accel and gyro FIFO words into one 6-axis EVT_IMU_SAMPLE frame. Both
 * channels share the same 26 Hz ODR, so at most one channel is pending. */
static bool        s_pair_accel_valid;
static int16_t     s_pair_accel[3];
static uint32_t    s_pair_accel_ms;
static bool        s_pair_gyro_valid;
static int16_t     s_pair_gyro[3];
static uint8_t     s_decim_phase;

static motion_sample_t s_history[MOTION_HISTORY_N];
static uint8_t         s_hist_head;
static uint8_t         s_hist_count;

static bool        s_armed;
static uint32_t    s_arm_generation;
static health_acc_t s_bucket_acc;
static health_acc_t s_today_acc;
static uint8_t     s_bucket_mode;
static uint32_t    s_bucket_samples;
static uint32_t    s_last_today_publish_ms;
static uint32_t    s_last_hr_bpm;

/* Only the acquisition task touches the classifier and algorithm state. */
static T_GDT_CONTEXT s_tap_ctx;
static bool          s_algo_active;
static uint32_t      s_seen_arm_generation;

static health_profile_t s_profile =
{
    .weight_q1 = 120u,   /* 60.0 kg in 0.5 kg units */
    .height_q1 = 340u,   /* 170.0 cm in 0.5 cm units */
    .age_years = 22u,
    .male = true,
};

static health_sensor_t s_sensor =
{
    .odr_q10 = HEALTH_ODR_HZ * 1024u,
    .x_position = HEALTH_XPOS,
    .z_position = HEALTH_ZPOS,
};

static void pedometer_update_cb(const health_pedometer_t *info, void *context);
static void flush_bucket(bool partial, uint32_t boundary_sec);

static health_callbacks_t s_callbacks =
{
    .pedometer = pedometer_update_cb,
};

static void mutex_take(void *mutex)
{
    if (mutex != NULL)
    {
        (void)os_mutex_take(mutex, 0xFFFFFFFFu);
    }
}

static void mutex_give(void *mutex)
{
    if (mutex != NULL)
    {
        (void)os_mutex_give(mutex);
    }
}

static bool stop_is_requested(void)
{
    const uint32_t key = os_lock();
    const bool requested = s_stop_requested;
    os_unlock(key);
    return requested;
}

static bool discard_is_requested(void)
{
    const uint32_t key = os_lock();
    const bool requested = s_discard_requested;
    os_unlock(key);
    return requested;
}

static void publish_tap(uint8_t kind, uint16_t jerk)
{
    (void)app_event_publish(EVT_IMU_TAP, &kind, sizeof(kind));
    DBG_DIRECT("health: %s jerk=%u",
               kind == 2u ? "double tap" : "impact", (unsigned)jerk);
}

static void pedometer_update_cb(const health_pedometer_t *info, void *context)
{
    (void)context;
    const uint32_t dist_cm = (uint32_t)info->distance_q4_cm >> 4;
    const uint32_t cal_x100 = ((uint32_t)info->calories_q2 * 100u) >> 2;
    uint32_t today_steps = 0u;
    bool publish = false;

    mutex_take(s_state_mutex);
    if (s_armed)
    {
        s_bucket_acc.steps         += info->steps;
        s_bucket_acc.distance_cm   += dist_cm;
        s_bucket_acc.calories_x100 += cal_x100;
        s_bucket_mode = info->mode;
        s_bucket_samples++;

        s_today_acc.steps         += info->steps;
        s_today_acc.distance_cm   += dist_cm;
        s_today_acc.calories_x100 += cal_x100;

        const uint32_t now = (uint32_t)os_sys_time_get();
        if (now - s_last_today_publish_ms >= TODAY_PUBLISH_MS)
        {
            s_last_today_publish_ms = now;
            today_steps = s_today_acc.steps;
            publish = true;
        }
    }
    mutex_give(s_state_mutex);

    if (publish)
    {
        app_health_publish_steps_updated(today_steps);
    }
}

static void reset_accumulators_locked(void)
{
    memset(&s_bucket_acc, 0, sizeof(s_bucket_acc));
    memset(&s_today_acc, 0, sizeof(s_today_acc));
    s_bucket_mode = 0u;
    s_bucket_samples = 0u;
    s_last_today_publish_ms = (uint32_t)os_sys_time_get();
}

static void motion_history_push(uint32_t ms, const int16_t xyz[3])
{
    s_history[s_hist_head].ms = ms;
    memcpy(s_history[s_hist_head].xyz, xyz, sizeof(s_history[0].xyz));
    s_hist_head = (uint8_t)((s_hist_head + 1u) % MOTION_HISTORY_N);
    if (s_hist_count < MOTION_HISTORY_N)
    {
        s_hist_count++;
    }
}

static void feed_algorithm(const int16_t accel[3], uint32_t sample_ms)
{
    app_health_hrm_state_t hr = {0};
    health_hrm_get_state(&hr);

    const bool hr_valid = hr.hr_valid && hr.bpm > 0u;
    const uint8_t hr_bpm = hr_valid ? hr.bpm : 0u;
    health_input_t input =
    {
        .xyz = accel,
        .count = 1u,
        .last_sample_ms = sample_ms,
        .hr_bpm = hr_bpm,
        .hr_updated = hr_valid && hr_bpm != s_last_hr_bpm,
        .worn = hr.sensor_present ? hr.worn : true,
    };
    s_last_hr_bpm = hr_bpm;
    (void)health_algorithm_feed(&input);
}

static void worker_fn(void *context)
{
    (void)context;
    void *task_handle = NULL;

    const int open_rc = health_imu_open();
    if (open_rc != 0)
    {
        APP_LOGE("health_imu_open failed rc=%d", open_rc);
        goto done;
    }

    gsensor_double_tap_reset(&s_tap_ctx);
    gsensor_double_tap_set_period(&s_tap_ctx, 1000000u / HEALTH_ODR_HZ);
    s_decim_phase = 0u;

    DBG_DIRECT("health: worker started LSM6DSO %uHz",
               (unsigned)HEALTH_IMU_ODR_HZ);

    while (!stop_is_requested())
    {
        health_imu_batch_t batch;
        const uint32_t now_ms = (uint32_t)os_sys_time_get();
        const int rc = health_imu_read(&batch);

        if (rc > 0)
        {
            if (batch.overrun)
            {
                APP_LOGW("LSM6DSO FIFO overrun");
                gsensor_double_tap_reset(&s_tap_ctx);
                s_pair_accel_valid = false;
                s_pair_gyro_valid = false;
                s_decim_phase = 0u;
            }

            uint32_t accel_total = 0u;
            for (uint8_t i = 0u; i < batch.count; i++)
            {
                if (batch.samples[i].channel == HEALTH_IMU_CH_ACCEL)
                {
                    accel_total++;
                }
            }
            /* Both channels are in the FIFO, so ~2 words per sample period. */
            const uint32_t backlog_accel = (batch.pending + 1u) / 2u;
            const uint32_t timeline_accel = accel_total + backlog_accel;
            uint32_t accel_index = 0u;

            for (uint8_t i = 0u; i < batch.count; i++)
            {
                const health_imu_sample_t *s = &batch.samples[i];

                if (s->channel == HEALTH_IMU_CH_GYRO)
                {
                    mutex_take(s_state_mutex);
                    memcpy(s_gyro, s->axes.xyz, sizeof(s_gyro));
                    s_gyro_valid = true;
                    mutex_give(s_state_mutex);
                    memcpy(s_pair_gyro, s->axes.xyz, sizeof(s_pair_gyro));
                    s_pair_gyro_valid = true;
                }
                else if (s->channel == HEALTH_IMU_CH_ACCEL)
                {
                    const uint32_t age = timeline_accel - 1u - accel_index;
                    const uint32_t sample_ms =
                        now_ms - (age * 1000u) / HEALTH_IMU_ODR_HZ;
                    accel_index++;

                    mutex_take(s_state_mutex);
                    memcpy(s_accel, s->axes.xyz, sizeof(s_accel));
                    s_accel_valid = true;
                    mutex_give(s_state_mutex);

                    memcpy(s_pair_accel, s->axes.xyz, sizeof(s_pair_accel));
                    s_pair_accel_ms = sample_ms;
                    s_pair_accel_valid = true;
                }

                if (s_pair_accel_valid && s_pair_gyro_valid)
                {
                    /* Full-rate 104 Hz pair: the pinch 100 Hz grid is
                     * resampled from this stream (not the 26 Hz decimated
                     * debug/algorithm path). */
                    app_pinch_feed_imu(s_pair_accel, s_pair_gyro,
                                       s_pair_accel_ms);

                    const int16_t sample[6] =
                    {
                        s_pair_accel[0], s_pair_accel[1], s_pair_accel[2],
                        s_pair_gyro[0],  s_pair_gyro[1],  s_pair_gyro[2],
                    };
                    const uint8_t phase = s_decim_phase;
                    s_decim_phase = (uint8_t)((s_decim_phase + 1u) %
                                              HEALTH_IMU_DECIM_RATIO);

                    if (phase == 0u)
                    {
                        const uint32_t sample_ms = s_pair_accel_ms;
                        bool armed;
                        uint32_t arm_gen;
                        mutex_take(s_state_mutex);
                        motion_history_push(sample_ms, s_pair_accel);
                        armed = s_armed;
                        arm_gen = s_arm_generation;
                        mutex_give(s_state_mutex);

                        const uint8_t prev_state = s_tap_ctx.state;
                        if (gsensor_double_tap_feed(&s_tap_ctx,
                                                    s_pair_accel[0],
                                                    s_pair_accel[1],
                                                    s_pair_accel[2]))
                        {
                            publish_tap(2u, s_tap_ctx.last_jerk);
                        }
                        else if (prev_state == GDT_STATE_IDLE &&
                                 s_tap_ctx.state == GDT_STATE_RING1)
                        {
                            publish_tap(1u, s_tap_ctx.last_jerk);
                        }

                        if (arm_gen != s_seen_arm_generation)
                        {
                            s_seen_arm_generation = arm_gen;
                            s_algo_active = false;
                        }
                        if (armed && !s_algo_active)
                        {
                            health_result_t result =
                                health_algorithm_init(&s_profile, &s_sensor,
                                                      &s_callbacks);
                            APP_LOGI("health_algorithm_init result=%d",
                                     (int)result);
                            s_algo_active = (result == HEALTH_OK ||
                                             result == HEALTH_SLEEP_ONLY);
                            if (s_algo_active)
                            {
                                app_health_publish_steps_updated(0u);
                            }
                            else
                            {
                                APP_LOGE("health_algorithm_init failed rc=%d",
                                         (int)result);
                            }
                        }
                        if (armed && s_algo_active)
                        {
                            feed_algorithm(s_pair_accel, sample_ms);
                        }

                        (void)app_event_publish(EVT_IMU_SAMPLE, sample,
                                                sizeof(sample));
                        if (++s_sample_count >= HEALTH_ODR_HZ)
                        {
                            s_sample_count = 0u;
                            DBG_DIRECT("health: accel %d %d %d gyro %d %d %d",
                                       sample[0], sample[1], sample[2],
                                       sample[3], sample[4], sample[5]);
                        }
                    }
                    s_pair_accel_valid = false;
                    s_pair_gyro_valid = false;
                }
            }
            s_read_errors = 0u;
        }
        else if (rc < 0)
        {
            /* A transient bus error must not kill the task; log occasional
             * failures instead of flooding the log at the poll rate. */
            if ((s_read_errors++ % 10u) == 0u)
            {
                APP_LOGW("health_imu_read failed rc=%d", rc);
            }
        }

        os_delay(HEALTH_IMU_FIFO_POLL_MS);
    }

    if (discard_is_requested())
    {
        mutex_take(s_state_mutex);
        reset_accumulators_locked();
        mutex_give(s_state_mutex);
        s_algo_active = false;
    }
    else if (s_algo_active && health_worker_is_armed())
    {
        /* Stop path: one last flush so partial data is not lost. */
        flush_bucket(true, 0u);
    }
    s_algo_active = false;
    health_imu_close();
    DBG_DIRECT("health: worker stopped");

done:
    task_handle = s_worker_task_handle;
    s_worker_task_handle = NULL;
    const uint32_t key = os_lock();
    s_stop_requested = false;
    s_discard_requested = false;
    s_worker_running = false;
    os_unlock(key);
    (void)os_task_delete(task_handle);
}

int health_worker_init(void)
{
    if (s_state_mutex == NULL && !os_mutex_create(&s_state_mutex))
    {
        APP_LOGE("state mutex create failed");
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
        return 0;
    }
    s_worker_running = true;
    s_stop_requested = false;
    s_discard_requested = false;
    os_unlock(key);

    if (!os_task_create(&s_worker_task_handle, "health", worker_fn, NULL,
                        HEALTH_WORKER_STACK, HEALTH_WORKER_PRIO))
    {
        key = os_lock();
        s_worker_running = false;
        os_unlock(key);
        APP_LOGE("health worker task creation failed");
        return -ENOMEM;
    }
    return 0;
}

static void flush_bucket(bool partial, uint32_t boundary_sec)
{
    health_acc_t snap;
    uint8_t snap_mode;

    mutex_take(s_state_mutex);
    if (!s_armed)
    {
        mutex_give(s_state_mutex);
        return;
    }
    snap = s_bucket_acc;
    snap_mode = s_bucket_mode;
    memset(&s_bucket_acc, 0, sizeof(s_bucket_acc));
    s_bucket_samples = 0u;
    mutex_give(s_state_mutex);

    if (snap.steps == 0u && snap.distance_cm == 0u && snap.calories_x100 == 0u)
    {
        return;
    }

    uint32_t ts;
    if (boundary_sec != 0u)
    {
        if (boundary_sec < HEALTH_BUCKET_SEC)
        {
            APP_LOGE("flush rejected: bad boundary %u", (unsigned)boundary_sec);
            goto merge_back;
        }
        ts = boundary_sec - HEALTH_BUCKET_SEC;
    }
    else
    {
        const uint32_t now = (uint32_t)flashdb_get_time();
        if (now == 0u)
        {
            APP_LOGE("flush rejected: RTC time invalid");
            goto merge_back;
        }
        ts = now - (now % HEALTH_BUCKET_SEC);
    }

    uint32_t steps = snap.steps > 0xFFFFu ? 0xFFFFu : snap.steps;
    uint32_t dist_m = snap.distance_cm / 100u;
    if (dist_m > 0xFFFFu) { dist_m = 0xFFFFu; }
    uint32_t cal = snap.calories_x100 / 10000u;
    if (cal > 0xFFFFu) { cal = 0xFFFFu; }

    health_pedo_record_t rec =
    {
        .ts = ts,
        .steps = (uint16_t)steps,
        .distance_m = (uint16_t)dist_m,
        .calories_dkcal = (uint16_t)cal,
        .hr_avg = 0u,
        .bucket_min = (uint8_t)HEALTH_BUCKET_MIN,
        .mode = snap_mode,
        .flags = partial ? HEALTH_RECORD_FLAG_PARTIAL_BUCKET : 0u,
    };
    const int rc = health_db_append_pedo(&rec);
    if (rc != 0)
    {
        APP_LOGE("flush failed rc=%d; data retained", rc);
        goto merge_back;
    }

    health_daily_rollup_t today;
    health_worker_get_today(&today);
    APP_LOGI("flushed: steps=%u dist=%um cal=%u.%u kcal (today %u)",
             (unsigned)steps, (unsigned)dist_m,
             (unsigned)(cal / 10u), (unsigned)(cal % 10u),
             (unsigned)today.steps);
    app_health_publish_steps_updated(today.steps);
    return;

merge_back:
    mutex_take(s_state_mutex);
    s_bucket_acc.steps += snap.steps;
    s_bucket_acc.distance_cm += snap.distance_cm;
    s_bucket_acc.calories_x100 += snap.calories_x100;
    if (s_bucket_samples == 0u)
    {
        s_bucket_mode = snap_mode;
    }
    mutex_give(s_state_mutex);
}

void health_worker_stop(health_stop_mode_t mode)
{
    const bool discard = (mode == HEALTH_STOP_DISCARD);
    uint32_t key = os_lock();
    const bool running = s_worker_running;
    if (running)
    {
        s_stop_requested = true;
        if (discard)
        {
            s_discard_requested = true;
        }
    }
    os_unlock(key);

    if (!running && discard)
    {
        mutex_take(s_state_mutex);
        reset_accumulators_locked();
        mutex_give(s_state_mutex);
        s_algo_active = false;
        app_health_publish_steps_updated(0u);
    }
}

void health_worker_set_armed(bool armed)
{
    mutex_take(s_state_mutex);
    if (s_armed == armed)
    {
        mutex_give(s_state_mutex);
        return;
    }
    s_armed = armed;
    s_arm_generation++;
    reset_accumulators_locked();
    mutex_give(s_state_mutex);
    if (!armed)
    {
        app_health_publish_steps_updated(0u);
    }
}

bool health_worker_is_armed(void)
{
    mutex_take(s_state_mutex);
    const bool armed = s_armed;
    mutex_give(s_state_mutex);
    return armed;
}

void health_worker_on_bucket_boundary(uint32_t boundary_sec)
{
    if (boundary_sec == 0u || !health_worker_is_running() ||
        !health_worker_is_armed())
    {
        return;
    }
    flush_bucket(false, boundary_sec);
}

void health_worker_on_day_changed(void)
{
    mutex_take(s_state_mutex);
    memset(&s_today_acc, 0, sizeof(s_today_acc));
    s_last_today_publish_ms = (uint32_t)os_sys_time_get();
    mutex_give(s_state_mutex);
    app_health_publish_steps_updated(0u);
}

void health_worker_get_today(health_daily_rollup_t *out)
{
    if (out == NULL)
    {
        return;
    }
    mutex_take(s_state_mutex);
    out->steps = s_today_acc.steps;
    out->distance_m = s_today_acc.distance_cm / 100u;
    out->calories_dkcal = s_today_acc.calories_x100 / 10000u;
    mutex_give(s_state_mutex);
}

bool health_worker_is_running(void)
{
    const uint32_t key = os_lock();
    const bool running = s_worker_running;
    os_unlock(key);
    return running;
}

bool health_worker_get_accel(int16_t xyz[3])
{
    if (xyz == NULL)
    {
        return false;
    }
    mutex_take(s_state_mutex);
    const bool valid = s_accel_valid;
    if (valid)
    {
        memcpy(xyz, s_accel, sizeof(s_accel));
    }
    mutex_give(s_state_mutex);
    return valid;
}

bool health_worker_get_gyro(int16_t xyz[3])
{
    if (xyz == NULL)
    {
        return false;
    }
    mutex_take(s_state_mutex);
    const bool valid = s_gyro_valid;
    if (valid)
    {
        memcpy(xyz, s_gyro, sizeof(s_gyro));
    }
    mutex_give(s_state_mutex);
    return valid;
}

bool health_worker_get_motion(uint32_t ms, int16_t xyz[3])
{
    if (xyz == NULL)
    {
        return false;
    }

    bool found = false;
    int32_t best = (int32_t)MOTION_MATCH_TOL_MS + 1;
    int16_t best_xyz[3];

    mutex_take(s_state_mutex);
    for (uint8_t i = 0u; i < s_hist_count; i++)
    {
        const uint8_t slot = (uint8_t)((s_hist_head + MOTION_HISTORY_N - 1u - i) %
                                       MOTION_HISTORY_N);
        int32_t delta = (int32_t)(s_history[slot].ms - ms);
        if (delta < 0) { delta = -delta; }
        if (delta < best)
        {
            best = delta;
            memcpy(best_xyz, s_history[slot].xyz, sizeof(best_xyz));
            found = true;
        }
    }
    mutex_give(s_state_mutex);

    if (found)
    {
        memcpy(xyz, best_xyz, sizeof(best_xyz));
    }
    return found;
}
