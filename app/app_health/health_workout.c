/*
 * Workout session engine.
 *
 * Callers arrive on four tasks (L2 handler, GUI, app_task, health worker), so
 * all session state sits behind s_lock and events are published after it is
 * released. Session summaries are normally stored from app_task.
 */

#include "app_workout.h"
#include "app_health.h"
#include "app_health_internal.h"
#include "app_period.h"
#include "health_hrm.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"
#include "flashdb_registry.h"

#include <flashdb.h>
#include <os_sched.h>
#include <os_sync.h>
#include <string.h>

APP_LOG_MODULE_REGISTER(health_workout);

#define WORKOUT_KV_AUTO             "health.workout.auto"

#define WORKOUT_POLL_MS             1000u
#define WORKOUT_MIN_SAVE_S          10u
/* A countdown the UI abandoned must not block the phone forever. */
#define WORKOUT_COUNTDOWN_MS        60000u
#define WORKOUT_AUTO_PAUSE_MS       10000u
#define WORKOUT_DETECT_MS           180000u
#define WORKOUT_DETECT_GAP_MS       10000u
#define WORKOUT_HR_FRESH_MS         10000u
/* The accelerometer counts as delivering while a batch is this recent. */
#define WORKOUT_SAMPLE_FRESH_MS     2000u

#define ALGO_MODE_WALK              0u
#define ALGO_MODE_RUN               1u

typedef struct
{
    uint8_t  state;
    uint8_t  mode;          /* of the current or last session */
    uint8_t  selected_mode; /* for the next one */
    bool     auto_paused;
    bool     motion_seen;
    uint32_t start_ts;
    uint32_t start_ms;
    uint32_t mark_ms;       /* when the running segment began */
    uint32_t active_ms;
    uint32_t paused_ms;
    uint32_t steps;
    uint32_t distance_cm;
    uint32_t calories_x100;
    uint32_t last_step_ms;
    uint32_t hr_sum;
    uint32_t hr_count;
    uint32_t hr_last_ms;
    uint8_t  hr_min;
    uint8_t  hr_max;
} workout_session_t;

typedef struct
{
    bool     running;
    uint8_t  candidate;
    uint32_t first_ms;
    uint32_t last_ms;
    uint32_t walk_steps;
    uint32_t run_steps;
} workout_detect_t;

static void *s_lock;
static workout_session_t s_session;
static workout_detect_t s_detect;
static bool s_auto_pause;
static bool s_auto_detect;
static uint32_t s_sample_ms;
static uint32_t s_poll_ms;

static void lock(void)
{
    (void)os_mutex_take(s_lock, 0xFFFFFFFFu);
}

static void unlock(void)
{
    (void)os_mutex_give(s_lock);
}

static uint32_t now_ms(void)
{
    return (uint32_t)os_sys_time_get();
}

static void publish_changes(uint8_t changes)
{
    if (changes != 0u &&
        app_event_publish(EVT_WORKOUT_UPDATED, &changes, sizeof(changes)) != 0)
    {
        APP_LOGW("publish EVT_WORKOUT_UPDATED failed");
    }
}

static bool in_session(uint8_t state)
{
    return state == APP_WORKOUT_ACTIVE || state == APP_WORKOUT_PAUSED;
}

static bool mode_valid(app_workout_mode_t mode)
{
    return mode == APP_WORKOUT_MODE_RUNNING ||
           mode == APP_WORKOUT_MODE_WALKING ||
           mode == APP_WORKOUT_MODE_CYCLING;
}

static bool mode_counts_steps(uint8_t mode)
{
    return mode == APP_WORKOUT_MODE_RUNNING ||
           mode == APP_WORKOUT_MODE_WALKING;
}

/* The accelerometer state folds in binding, time sync and low battery. */
static app_workout_result_t start_allowed(void)
{
    switch (app_health_get_accel_state())
    {
    case APP_HEALTH_SENSOR_ACQUIRING:
        /* An unbind asks the worker to stop before it drops the session. */
        return health_worker_is_stopping() ? APP_WORKOUT_NOT_READY
               : APP_WORKOUT_OK;
    case APP_HEALTH_SENSOR_SUSPENDED:
        return APP_WORKOUT_SUSPENDED;
    case APP_HEALTH_SENSOR_FAULT:
        return APP_WORKOUT_SENSOR_FAULT;
    default:
        return APP_WORKOUT_NOT_READY;
    }
}

/* Add the running segment to the total it belongs to. Locked. */
static void close_segment(uint32_t now)
{
    const uint32_t elapsed = now - s_session.mark_ms;
    if (s_session.state == APP_WORKOUT_ACTIVE)
    {
        s_session.active_ms += elapsed;
    }
    else if (s_session.state == APP_WORKOUT_PAUSED)
    {
        s_session.paused_ms += elapsed;
    }
    s_session.mark_ms = now;
}

/* Locked. */
static void enter_state(uint8_t state, uint32_t now)
{
    close_segment(now);
    s_session.state = state;
    if (state == APP_WORKOUT_ACTIVE)
    {
        s_session.last_step_ms = now;
    }
}

static uint8_t clear_candidate_locked(void)
{
    const bool had = s_detect.candidate != APP_WORKOUT_MODE_NONE;
    memset(&s_detect, 0, sizeof(s_detect));
    return had ? APP_WORKOUT_CHANGE_CANDIDATE : 0u;
}

static void put_u24(uint8_t out[3], uint32_t value)
{
    out[0] = (uint8_t)value;
    out[1] = (uint8_t)(value >> 8);
    out[2] = (uint8_t)(value >> 16);
}

static uint32_t clip(uint32_t value, uint32_t limit)
{
    return value < limit ? value : limit;
}

static bool motion_valid_locked(void)
{
    return mode_counts_steps(s_session.mode) &&
           (s_session.motion_seen || in_session(s_session.state) ||
            s_session.state == APP_WORKOUT_COUNTDOWN);
}

/* Locked, after the last segment was closed. */
static void build_record_locked(app_workout_record_t *out)
{
    const bool motion = mode_counts_steps(s_session.mode) &&
                        s_session.motion_seen;
    const uint32_t total_s =
        (s_session.active_ms + s_session.paused_ms) / 1000u;

    memset(out, 0, sizeof(*out));
    out->start_ts = s_session.start_ts;
    out->total_s = (uint16_t)clip(total_s, UINT16_MAX);
    out->active_s = (uint16_t)clip(s_session.active_ms / 1000u,
                                       UINT16_MAX);
    out->mode = s_session.mode;
    out->hr_avg = s_session.hr_count == 0u ? 0u :
                      (uint8_t)(s_session.hr_sum / s_session.hr_count);
    put_u24(out->steps,
            motion ? clip(s_session.steps, APP_WORKOUT_MISSING_U24 - 1u)
            : APP_WORKOUT_MISSING_U24);
    put_u24(out->distance_m,
            motion ? clip(s_session.distance_cm / 100u,
                          APP_WORKOUT_MISSING_U24 - 1u)
            : APP_WORKOUT_MISSING_U24);
    out->calories_dkcal =
        motion ? (uint16_t)clip(s_session.calories_x100 / 10000u,
                                APP_WORKOUT_MISSING_U16 - 1u)
        : APP_WORKOUT_MISSING_U16;
}

void app_workout_get(app_workout_snapshot_t *out)
{
    if (out == NULL)
    {
        return;
    }
    memset(out, 0, sizeof(*out));
    out->hr_now = APP_WORKOUT_HR_NONE;
    if (s_lock == NULL)
    {
        return;
    }

    app_health_hrm_state_t hrm;
    health_hrm_get_state(&hrm);

    lock();
    const uint32_t now = now_ms();
    uint32_t active_ms = s_session.active_ms;
    uint32_t paused_ms = s_session.paused_ms;
    if (s_session.state == APP_WORKOUT_ACTIVE)
    {
        active_ms += now - s_session.mark_ms;
    }
    else if (s_session.state == APP_WORKOUT_PAUSED)
    {
        paused_ms += now - s_session.mark_ms;
    }
    out->state = s_session.state;
    out->mode = s_session.state == APP_WORKOUT_COUNTDOWN ||
                s_session.state == APP_WORKOUT_IDLE
                ? s_session.selected_mode : s_session.mode;
    if (s_session.state != APP_WORKOUT_COUNTDOWN)
    {
        out->start_ts = s_session.start_ts;
        out->active_s = active_ms / 1000u;
        out->paused_s = paused_ms / 1000u;
        out->motion_valid = motion_valid_locked();
        out->steps = s_session.steps;
        out->distance_m = s_session.distance_cm / 100u;
        /* The accumulator is in 0.01 cal, as in health_worker.c. */
        out->calories_dkcal = s_session.calories_x100 / 10000u;
        if (s_session.hr_count != 0u)
        {
            out->hr_avg = (uint8_t)(s_session.hr_sum / s_session.hr_count);
            out->hr_min = s_session.hr_min;
            out->hr_max = s_session.hr_max;
        }
        if (in_session(s_session.state) && hrm.hr_valid &&
            now - hrm.hr_sample_ms <= WORKOUT_HR_FRESH_MS)
        {
            out->hr_now = hrm.bpm;
        }
    }
    unlock();
}

app_workout_result_t app_workout_set_mode(app_workout_mode_t mode)
{
    if (s_lock == NULL || !mode_valid(mode))
    {
        return APP_WORKOUT_INVALID;
    }

    app_workout_result_t result = APP_WORKOUT_OK;
    uint8_t changes = 0u;
    lock();
    if (in_session(s_session.state))
    {
        result = s_session.mode == mode ? APP_WORKOUT_OK : APP_WORKOUT_BUSY;
    }
    else
    {
        s_session.selected_mode = (uint8_t)mode;
        if (s_session.state == APP_WORKOUT_COUNTDOWN)
        {
            changes = APP_WORKOUT_CHANGE_STATE;
        }
    }
    unlock();
    publish_changes(changes);
    return result;
}

app_workout_mode_t app_workout_get_selected_mode(void)
{
    return (app_workout_mode_t)s_session.selected_mode;
}

app_workout_result_t app_workout_countdown(void)
{
    if (s_lock == NULL)
    {
        return APP_WORKOUT_NOT_READY;
    }

    app_workout_result_t result = APP_WORKOUT_OK;
    uint8_t changes = 0u;
    lock();
    /* Checked under the lock: app_task ends sessions after blocking starts. */
    const app_workout_result_t ready = start_allowed();
    if (in_session(s_session.state))
    {
        result = APP_WORKOUT_BUSY;
    }
    else if (s_session.state != APP_WORKOUT_COUNTDOWN)
    {
        if (!mode_valid((app_workout_mode_t)s_session.selected_mode))
        {
            result = APP_WORKOUT_INVALID;
        }
        else if (ready != APP_WORKOUT_OK)
        {
            result = ready;
        }
        else
        {
            s_session.state = APP_WORKOUT_COUNTDOWN;
            s_session.mark_ms = now_ms();
            changes = (uint8_t)(APP_WORKOUT_CHANGE_STATE |
                                clear_candidate_locked());
        }
    }
    unlock();
    publish_changes(changes);
    return result;
}

app_workout_result_t app_workout_start(app_workout_mode_t mode,
                                       app_workout_origin_t origin)
{
    if (s_lock == NULL)
    {
        return APP_WORKOUT_NOT_READY;
    }
    if (!mode_valid(mode))
    {
        return APP_WORKOUT_INVALID;
    }
    const uint32_t start_ts = app_period_now();

    app_workout_result_t result = APP_WORKOUT_OK;
    uint8_t changes = 0u;
    lock();
    const app_workout_result_t ready = start_allowed();
    if (in_session(s_session.state) ||
        (s_session.state == APP_WORKOUT_COUNTDOWN &&
         origin == APP_WORKOUT_BY_PHONE))
    {
        result = APP_WORKOUT_BUSY;
    }
    else if (ready != APP_WORKOUT_OK)
    {
        result = ready;
    }
    else if (start_ts == 0u)
    {
        result = APP_WORKOUT_NOT_READY;
    }
    else
    {
        const uint32_t now = now_ms();
        const uint8_t selected = s_session.selected_mode;
        memset(&s_session, 0, sizeof(s_session));
        s_session.selected_mode = selected;
        s_session.mode = (uint8_t)mode;
        s_session.state = APP_WORKOUT_ACTIVE;
        s_session.start_ts = start_ts;
        s_session.start_ms = now;
        s_session.mark_ms = now;
        s_session.last_step_ms = now;
        changes = (uint8_t)(APP_WORKOUT_CHANGE_STATE |
                            APP_WORKOUT_CHANGE_METRICS |
                            clear_candidate_locked());
        if (origin == APP_WORKOUT_BY_WATCH)
        {
            changes |= APP_WORKOUT_CHANGE_WATCH_START;
        }
    }
    unlock();

    if (result == APP_WORKOUT_OK)
    {
        APP_LOGI("start mode=%u origin=%u", (unsigned)mode, (unsigned)origin);
    }
    publish_changes(changes);
    return result;
}

app_workout_result_t app_workout_pause(void)
{
    if (s_lock == NULL)
    {
        return APP_WORKOUT_INVALID;
    }

    app_workout_result_t result = APP_WORKOUT_OK;
    uint8_t changes = 0u;
    lock();
    if (s_session.state == APP_WORKOUT_ACTIVE)
    {
        enter_state(APP_WORKOUT_PAUSED, now_ms());
        changes = APP_WORKOUT_CHANGE_STATE | APP_WORKOUT_CHANGE_METRICS;
    }
    else if (s_session.state != APP_WORKOUT_PAUSED)
    {
        result = APP_WORKOUT_INVALID;
    }
    /* An explicit pause also takes over from an automatic one. */
    s_session.auto_paused = false;
    unlock();
    publish_changes(changes);
    return result;
}

app_workout_result_t app_workout_resume(void)
{
    if (s_lock == NULL)
    {
        return APP_WORKOUT_INVALID;
    }

    app_workout_result_t result = APP_WORKOUT_OK;
    uint8_t changes = 0u;
    lock();
    if (s_session.state == APP_WORKOUT_PAUSED)
    {
        enter_state(APP_WORKOUT_ACTIVE, now_ms());
        s_session.auto_paused = false;
        changes = APP_WORKOUT_CHANGE_STATE | APP_WORKOUT_CHANGE_METRICS;
    }
    else if (s_session.state != APP_WORKOUT_ACTIVE)
    {
        result = APP_WORKOUT_INVALID;
    }
    unlock();
    publish_changes(changes);
    return result;
}

static void store_session(app_workout_end_t *end)
{
    end->saved = 0u;
    if (end->record.active_s >= WORKOUT_MIN_SAVE_S)
    {
        const int rc = health_workout_log_append(&end->record);
        if (rc != 0)
        {
            APP_LOGE("save session rc=%d", rc);
        }
        end->saved = rc == 0 ? 1u : 0u;
    }
    else
    {
        APP_LOGI("session shorter than %us, not saved",
                 (unsigned)WORKOUT_MIN_SAVE_S);
    }
    if (app_event_publish(EVT_WORKOUT_SAVED, end, sizeof(*end)) != 0)
    {
        APP_LOGW("publish EVT_WORKOUT_SAVED failed");
    }
}

app_workout_result_t app_workout_finish(app_workout_origin_t origin)
{
    if (s_lock == NULL)
    {
        return APP_WORKOUT_INVALID;
    }

    app_workout_result_t result = APP_WORKOUT_OK;
    bool ended = false;
    app_workout_end_t end = { .origin = (uint8_t)origin };
    lock();
    if (in_session(s_session.state))
    {
        close_segment(now_ms());
        s_session.state = APP_WORKOUT_FINISHED;
        s_session.auto_paused = false;
        build_record_locked(&end.record);
        ended = true;
    }
    else if (s_session.state != APP_WORKOUT_FINISHED)
    {
        result = APP_WORKOUT_INVALID;
    }
    unlock();

    if (ended)
    {
        APP_LOGI("finish origin=%u active=%us", (unsigned)origin,
                 (unsigned)end.record.active_s);
        publish_changes(APP_WORKOUT_CHANGE_STATE | APP_WORKOUT_CHANGE_METRICS);
        /* app_task cannot wait for room in its own queue: store it here. */
        if (app_event_publish(EVT_WORKOUT_ENDED, &end, sizeof(end)) != 0)
        {
            APP_LOGW("publish EVT_WORKOUT_ENDED failed, storing inline");
            store_session(&end);
        }
    }
    return result;
}

app_workout_result_t app_workout_reset(void)
{
    if (s_lock == NULL)
    {
        return APP_WORKOUT_OK;
    }

    app_workout_result_t result = APP_WORKOUT_OK;
    uint8_t changes = 0u;
    lock();
    if (in_session(s_session.state))
    {
        /* Dropping a running session would lose it: it has to be finished. */
        result = APP_WORKOUT_INVALID;
    }
    else if (s_session.state != APP_WORKOUT_IDLE)
    {
        s_session.state = APP_WORKOUT_IDLE;
        changes = APP_WORKOUT_CHANGE_STATE;
    }
    unlock();
    publish_changes(changes);
    return result;
}

app_workout_mode_t app_workout_candidate(void)
{
    return (app_workout_mode_t)s_detect.candidate;
}

/* --------------------------------------------------------------
 * Automatic pause and detection settings.
 * -------------------------------------------------------------- */

static void load_settings(void)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    uint8_t stored[2] = { 0u, 0u };
    struct fdb_blob blob;
    if (kvdb != NULL &&
        fdb_kv_get_blob(kvdb, WORKOUT_KV_AUTO,
                        fdb_blob_make(&blob, stored, sizeof(stored))) ==
        sizeof(stored))
    {
        s_auto_pause = stored[0] != 0u;
        s_auto_detect = stored[1] != 0u;
    }
}

static bool save_settings(bool auto_pause, bool auto_detect)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    uint8_t stored[2] = { auto_pause ? 1u : 0u, auto_detect ? 1u : 0u };
    struct fdb_blob blob;
    return kvdb != NULL &&
           fdb_kv_set_blob(kvdb, WORKOUT_KV_AUTO,
                           fdb_blob_make(&blob, stored, sizeof(stored))) ==
           FDB_NO_ERR;
}

bool app_workout_auto_pause_enabled(void)
{
    return s_auto_pause;
}

bool app_workout_auto_detect_enabled(void)
{
    return s_auto_detect;
}

bool app_workout_set_auto_pause(bool enabled)
{
    if (s_lock == NULL)
    {
        return false;
    }
    lock();
    const bool changed = s_auto_pause != enabled;
    const bool ok = !changed || save_settings(enabled, s_auto_detect);
    if (ok)
    {
        s_auto_pause = enabled;
        if (!enabled)
        {
            s_session.auto_paused = false;
        }
    }
    unlock();
    publish_changes(ok && changed ? APP_WORKOUT_CHANGE_SETTINGS : 0u);
    return ok;
}

bool app_workout_set_auto_detect(bool enabled)
{
    if (s_lock == NULL)
    {
        return false;
    }
    uint8_t changes = 0u;
    lock();
    const bool changed = s_auto_detect != enabled;
    const bool ok = !changed || save_settings(s_auto_pause, enabled);
    if (ok && changed)
    {
        s_auto_detect = enabled;
        changes = APP_WORKOUT_CHANGE_SETTINGS;
        if (!enabled)
        {
            changes |= clear_candidate_locked();
        }
    }
    unlock();
    publish_changes(changes);
    return ok;
}

/* --------------------------------------------------------------
 * Inputs from the health worker.
 * -------------------------------------------------------------- */

/* Locked. Walking or running long enough while idle becomes a candidate. */
static uint8_t detect_locked(uint32_t steps, uint8_t algo_mode, uint32_t now)
{
    if (!s_auto_detect || steps == 0u ||
        (s_session.state != APP_WORKOUT_IDLE &&
         s_session.state != APP_WORKOUT_FINISHED))
    {
        return 0u;
    }

    const bool typed = algo_mode == ALGO_MODE_WALK ||
                       algo_mode == ALGO_MODE_RUN;
    if (!s_detect.running)
    {
        if (!typed)
        {
            return 0u;
        }
        s_detect.running = true;
        s_detect.first_ms = now;
    }
    s_detect.last_ms = now;
    if (algo_mode == ALGO_MODE_WALK)
    {
        s_detect.walk_steps += steps;
    }
    else if (algo_mode == ALGO_MODE_RUN)
    {
        s_detect.run_steps += steps;
    }

    if (s_detect.candidate != APP_WORKOUT_MODE_NONE ||
        now - s_detect.first_ms < WORKOUT_DETECT_MS)
    {
        return 0u;
    }
    s_detect.candidate = s_detect.run_steps > s_detect.walk_steps
                         ? APP_WORKOUT_MODE_RUNNING : APP_WORKOUT_MODE_WALKING;
    return APP_WORKOUT_CHANGE_CANDIDATE;
}

void health_workout_on_motion(uint32_t steps, uint32_t distance_cm,
                              uint32_t calories_x100, uint8_t algo_mode)
{
    if (s_lock == NULL)
    {
        return;
    }

    uint8_t changes = 0u;
    lock();
    const uint32_t now = now_ms();
    if (s_session.state == APP_WORKOUT_PAUSED && s_session.auto_paused &&
        steps > 0u)
    {
        enter_state(APP_WORKOUT_ACTIVE, now);
        s_session.auto_paused = false;
        changes = APP_WORKOUT_CHANGE_STATE;
    }
    if (s_session.state == APP_WORKOUT_ACTIVE &&
        mode_counts_steps(s_session.mode))
    {
        s_session.motion_seen = true;
        s_session.steps += steps;
        s_session.distance_cm += distance_cm;
        s_session.calories_x100 += calories_x100;
        if (steps > 0u)
        {
            s_session.last_step_ms = now;
        }
    }
    changes |= detect_locked(steps, algo_mode, now);
    unlock();
    publish_changes(changes);
}

void health_workout_on_sample(void)
{
    if (s_lock == NULL)
    {
        return;
    }
    lock();
    s_sample_ms = now_ms();
    if (s_session.state == APP_WORKOUT_ACTIVE)
    {
        s_session.motion_seen = true;
    }
    unlock();
}

/* Locked. */
static void take_heart_rate(const app_health_hrm_state_t *hrm)
{
    if (s_session.state != APP_WORKOUT_ACTIVE || !hrm->hr_valid ||
        hrm->bpm == 0u || hrm->hr_sample_ms == s_session.hr_last_ms ||
        (int32_t)(hrm->hr_sample_ms - s_session.start_ms) < 0)
    {
        return;
    }
    s_session.hr_last_ms = hrm->hr_sample_ms;
    s_session.hr_sum += hrm->bpm;
    s_session.hr_count++;
    if (s_session.hr_min == 0u || hrm->bpm < s_session.hr_min)
    {
        s_session.hr_min = hrm->bpm;
    }
    if (hrm->bpm > s_session.hr_max)
    {
        s_session.hr_max = hrm->bpm;
    }
}

void health_workout_poll(void)
{
    if (s_lock == NULL || now_ms() - s_poll_ms < WORKOUT_POLL_MS)
    {
        return;
    }
    s_poll_ms = now_ms();

    app_health_hrm_state_t hrm;
    health_hrm_get_state(&hrm);

    uint8_t changes = 0u;
    lock();
    const uint32_t now = now_ms();
    take_heart_rate(&hrm);
    if (s_session.state == APP_WORKOUT_ACTIVE && s_auto_pause &&
        mode_counts_steps(s_session.mode) &&
        now - s_sample_ms <= WORKOUT_SAMPLE_FRESH_MS &&
        now - s_session.last_step_ms >= WORKOUT_AUTO_PAUSE_MS)
    {
        enter_state(APP_WORKOUT_PAUSED, now);
        s_session.auto_paused = true;
        changes |= APP_WORKOUT_CHANGE_STATE;
    }
    if (s_session.state == APP_WORKOUT_COUNTDOWN &&
        now - s_session.mark_ms >= WORKOUT_COUNTDOWN_MS)
    {
        s_session.state = APP_WORKOUT_IDLE;
        changes |= APP_WORKOUT_CHANGE_STATE;
    }
    if (s_detect.running && now - s_detect.last_ms > WORKOUT_DETECT_GAP_MS)
    {
        changes |= clear_candidate_locked();
    }
    if (in_session(s_session.state))
    {
        changes |= APP_WORKOUT_CHANGE_METRICS;
    }
    unlock();
    publish_changes(changes);
}

/* --------------------------------------------------------------
 * Lifecycle, all on app_task.
 * -------------------------------------------------------------- */

void health_workout_end_for_power(void)
{
    if (app_workout_finish(APP_WORKOUT_BY_WATCH) != APP_WORKOUT_OK)
    {
        (void)app_workout_reset();
    }
}

void health_workout_discard(void)
{
    if (s_lock == NULL)
    {
        return;
    }
    lock();
    const uint8_t candidate = clear_candidate_locked();
    memset(&s_session, 0, sizeof(s_session));
    unlock();
    publish_changes((uint8_t)(APP_WORKOUT_CHANGE_STATE | candidate));
}

int health_workout_factory_reset(void)
{
    health_workout_discard();
    if (s_lock == NULL)
    {
        return 0;
    }
    lock();
    s_auto_pause = false;
    s_auto_detect = false;
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    fdb_err_t err = FDB_NO_ERR;
    if (kvdb != NULL)
    {
        err = fdb_kv_del(kvdb, WORKOUT_KV_AUTO);
    }
    unlock();
    publish_changes(APP_WORKOUT_CHANGE_SETTINGS);
    return (kvdb != NULL && (err == FDB_NO_ERR || err == FDB_KV_NAME_ERR))
           ? 0 : -1;
}

static void on_workout_ended(app_event_id_t id, const void *payload,
                             size_t len, void *user)
{
    (void)id;
    (void)user;
    if (payload == NULL || len != sizeof(app_workout_end_t))
    {
        return;
    }
    app_workout_end_t end = *(const app_workout_end_t *)payload;
    store_session(&end);
}

int health_workout_init(void)
{
    if (s_lock == NULL && !os_mutex_create(&s_lock))
    {
        return -1;
    }
    load_settings();
    if (health_workout_log_init() != 0)
    {
        return -1;
    }
    return app_event_subscribe(EVT_WORKOUT_ENDED, on_workout_ended, NULL);
}
