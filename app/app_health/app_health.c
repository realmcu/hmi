/*
 * app_health.c
 *
 * Health module lifecycle. Owns the plumbing that ties health_worker
 * (private acquisition task) and health_db (FlashDB facade) into the
 * app-layer event bus.
 *
 * Arming sequence
 * ---------------
 * The acquisition worker only starts after BOTH preconditions have been
 * satisfied since boot:
 *
 *   A) EVT_TIME_SYNCED — the phone has set the wall clock, so every
 *      persisted record can carry a valid wall clock timestamp.
 *   B) EVT_USER_BOUND  — the phone has completed the bind handshake,
 *      i.e. the user has explicitly opted in to letting the device
 *      collect and store their activity data.
 *
 * Either event may arrive first; each handler records its own flag and
 * then attempts to arm. The subscriptions remain active so a later bind
 * can start a worker that has already stopped.
 *
 * A low battery stops the worker until the level is back at
 * HEALTH_RESUME_PERCENT.
 *
 * Responsibilities:
 *  1. init() — subscribe to the two arming events plus EVT_POWER_LOW,
 *              warm up the store, and return. No worker is running yet.
 *  2. on_evt_time_synced() — mark s_time_synced, attempt arm.
 *  3. on_evt_user_bound()  — mark s_user_bound, attempt arm.
 *  4. on_evt_power_low()   — stop the worker; a graceful stop parks the open
 *              bucket in KV.
 *  5. app_health_publish_steps_updated() — publishes the latest daily step
 *              total after each successful TSDB append.
 *
 * Deliberately NOT here: the history read cursor (health_db.c, next to the
 * append path whose timestamp ordering it depends on) and the today rollup
 * (health_worker.c, which owns the accumulator). This file only forwards to
 * them so outside consumers include app_health.h alone.
 */

#include "app_health.h"
#include "app_health_internal.h"
#include "health_hrm.h"
#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"
#include "app_setting.h"
#include "posix.h"
#include "posix_port.h"
#include "ioctls/posix_ioctl_gsensor.h"

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <os_sched.h>
#include <os_sync.h>

APP_LOG_MODULE_REGISTER(app_health);

/* Above the low-battery threshold of app_power, to leave some hysteresis. */
#define HEALTH_RESUME_PERCENT 25u

/* Both events land on app_task, so these lifecycle flags are serialised. */
static bool s_time_synced;
static bool s_user_bound;
static bool s_low_power;
static bool s_accel_fault;

static void publish_health_changed(void)
{
    uint8_t bpm = 0u;
    if (!app_health_get_heart_rate(&bpm, NULL))
    {
        bpm = 0u;
    }
    int rc = app_event_publish(EVT_HEALTH_HR_UPDATED, &bpm, sizeof(bpm));
    if (rc != 0)
    {
        APP_LOGW("publish EVT_HEALTH_HR_UPDATED rc=%d", rc);
    }
}

void app_health_set_accel_fault(bool fault)
{
    uint32_t key = os_lock();
    bool changed = s_accel_fault != fault;
    s_accel_fault = fault;
    os_unlock(key);
    if (changed)
    {
        publish_health_changed();
    }
}

void app_health_notify_accel(void)
{
    publish_health_changed();
}

app_health_sensor_state_t app_health_get_accel_state(void)
{
    uint32_t key = os_lock();
    const bool fault = s_accel_fault;
    const bool suspended = s_low_power;
    os_unlock(key);

    if (suspended)
    {
        return APP_HEALTH_SENSOR_SUSPENDED;
    }
    if (fault)
    {
        return APP_HEALTH_SENSOR_FAULT;
    }
    if (health_worker_is_running())
    {
        return APP_HEALTH_SENSOR_ACQUIRING;
    }
    return APP_HEALTH_SENSOR_NOT_STARTED;
}

app_health_sensor_state_t app_health_get_ppg_state(void)
{
    app_health_hrm_state_t state;
    health_hrm_get_state(&state);

    if (state.suspended)
    {
        return APP_HEALTH_SENSOR_SUSPENDED;
    }
    if (state.hr_measuring || state.spo2_measuring)
    {
        return APP_HEALTH_SENSOR_ACQUIRING;
    }
    if (state.probed && (!state.sensor_present || state.last_error != 0))
    {
        return APP_HEALTH_SENSOR_FAULT;
    }
    return APP_HEALTH_SENSOR_NOT_STARTED;
}

app_health_reading_status_t app_health_get_heart_rate_status(void)
{
    app_health_hrm_state_t state;
    health_hrm_get_state(&state);
    return (app_health_reading_status_t)state.hr_status;
}

app_health_reading_status_t app_health_get_spo2_status(void)
{
    app_health_hrm_state_t state;
    health_hrm_get_state(&state);
    return (app_health_reading_status_t)state.spo2_status;
}

bool app_health_get_heart_rate(uint8_t *bpm, bool *measuring)
{
    app_health_hrm_state_t state;
    health_hrm_get_state(&state);
    if (measuring != NULL)
    {
        *measuring = state.hr_measuring;
    }
    if (bpm != NULL)
    {
        *bpm = state.bpm;
    }
    return state.hr_valid;
}

bool app_health_get_heart_rate_age(uint32_t *age_s)
{
    app_health_hrm_state_t state;
    health_hrm_get_state(&state);
    if (state.hr_valid && age_s != NULL)
    {
        *age_s = ((uint32_t)os_sys_time_get() - state.hr_sample_ms) / 1000u;
    }
    return state.hr_valid;
}

bool app_health_get_wearing(bool *wearing)
{
    app_health_hrm_state_t state;
    health_hrm_get_state(&state);
    if (state.wear_known && wearing != NULL)
    {
        *wearing = state.worn;
    }
    return state.wear_known;
}

bool app_health_get_spo2_raw(uint16_t *red, uint16_t *ir, bool *measuring)
{
    app_health_hrm_state_t state;
    health_hrm_get_state(&state);
    if (measuring != NULL)
    {
        *measuring = state.spo2_measuring;
    }
    if (red != NULL)
    {
        *red = state.spo2_red;
    }
    if (ir != NULL)
    {
        *ir = state.spo2_ir;
    }
    return state.spo2_raw_valid;
}

bool app_health_get_spo2(uint8_t *current_pct, uint8_t *max_pct,
                         uint8_t *min_pct, bool *measuring)
{
    app_health_hrm_state_t state;
    health_hrm_get_state(&state);
    if (measuring != NULL)
    {
        *measuring = state.spo2_measuring;
    }
    if (current_pct != NULL)
    {
        *current_pct = state.spo2_pct;
    }
    if (max_pct != NULL)
    {
        *max_pct = state.spo2_max_pct;
    }
    if (min_pct != NULL)
    {
        *min_pct = state.spo2_min_pct;
    }
    return state.spo2_valid;
}

void app_health_start_heart_rate(void)
{
    health_hrm_start_heart_rate();
}

void app_health_stop_heart_rate(void)
{
    health_hrm_stop_heart_rate();
}

void app_health_start_spo2(void)
{
    health_hrm_start_spo2();
}

void app_health_stop_spo2(void)
{
    health_hrm_stop_spo2();
}

/* Thin forwarder. The today rollup lives in health_worker; this exists so
 * consumers outside the module only ever include app_health.h.
 * app_health_history_read() needs no forwarder — health_db.c defines it
 * directly, next to the cursor state it advances. */

void app_health_get_today(health_daily_rollup_t *out)
{
    if (out == NULL) { return; }
    health_worker_get_today(out);
}

bool app_health_time_synced(void)
{
    return s_time_synced;
}

#define HEALTH_FACTORY_STOP_POLLS   50u
#define HEALTH_FACTORY_STOP_MS      10u

int app_health_factory_reset(void)
{
    s_user_bound = false;
    if (health_worker_init() != 0)
    {
        APP_LOGE("factory reset: health worker init failed");
        return -EBUSY;
    }
    health_worker_stop(HEALTH_STOP_DISCARD);

    /* The worker observes stop at its next 200 ms poll. Wait on app_task so
     * no bucket can be flushed into the TSDB after it is cleared. */
    for (uint32_t i = 0u;
         i < HEALTH_FACTORY_STOP_POLLS && health_worker_is_running(); i++)
    {
        os_delay(HEALTH_FACTORY_STOP_MS);
    }
    if (health_worker_is_running())
    {
        APP_LOGE("factory reset: health worker did not stop");
        return -EBUSY;
    }

    const int workout_rc = health_workout_factory_reset();
    const int rc = health_db_clear_all();
    return rc != 0 ? rc : workout_rc;
}

/* Steady-state pedometer updates are limited to 1 Hz by health_worker, while
 * lifecycle and TSDB-flush paths publish immediately. The sysval bridge
 * snapshots distance and calories when it handles the event. */
void app_health_publish_steps_updated(uint32_t steps)
{
    int rc = app_event_publish(EVT_HEALTH_STEPS_UPDATED,
                               &steps, sizeof(steps));
    if (rc != 0)
    {
        APP_LOGW("publish EVT_HEALTH_STEPS_UPDATED rc=%d", rc);
    }
}

static void try_start_worker(void)
{
    if (health_worker_is_running() || !s_time_synced || !s_user_bound ||
        s_low_power)
    {
        return;
    }

    int rc = health_worker_start();
    if (rc != 0)
    {
        APP_LOGE("worker start failed rc=%d", rc);
        if (rc != -EBUSY)
        {
            app_health_set_accel_fault(true);
        }
        return;
    }

    APP_LOGI("worker armed: time_synced && user_bound");
}

static void on_evt_time_synced(app_event_id_t id, const void *payload,
                               size_t len, void *user)
{
    (void)id; (void)user;

    if (payload != NULL && len == sizeof(uint32_t))
    {
        health_hrm_set_wall_sec(*(const uint32_t *)payload);
    }

    s_time_synced = true;
    APP_LOGI("EVT_TIME_SYNCED received (user_bound=%d)", (int)s_user_bound);
    publish_health_changed();
    health_worker_sync_day();
    try_start_worker();
}

static void on_evt_user_bound(app_event_id_t id, const void *payload,
                              size_t len, void *user)
{
    (void)id; (void)payload; (void)len; (void)user;

    s_user_bound = true;
    APP_LOGI("EVT_USER_BOUND received (time_synced=%d)", (int)s_time_synced);
    try_start_worker();
}

/* Explicit unbind: the user asked the watch to forget the account. Stop
 * acquiring anything, and drop today's totals and the body profile so a
 * different user doesn't inherit them. TSDB history is only hidden from local
 * reads: deleting it is a separate policy question. */
static void on_evt_user_unbound(app_event_id_t id, const void *payload,
                                size_t len, void *user)
{
    (void)id; (void)payload; (void)len; (void)user;

    APP_LOGW("EVT_USER_UNBOUND — stopping worker + clearing today totals");
    s_user_bound = false;
    health_worker_stop(HEALTH_STOP_DISCARD);
    health_workout_discard();
    if (health_worker_hide_history() != 0)
    {
        APP_LOGE("could not hide the previous user's history");
    }
    app_setting_reset_user_profile();
}

static void on_evt_health_measure_req(app_event_id_t id, const void *payload,
                                      size_t len, void *user)
{
    (void)id;
    (void)user;
    if (payload == NULL || len != sizeof(uint8_t))
    {
        return;
    }
    switch (*(const uint8_t *)payload)
    {
    case APP_HEALTH_REQ_HR_START:
        app_health_start_heart_rate();
        break;
    case APP_HEALTH_REQ_HR_STOP:
        app_health_stop_heart_rate();
        break;
    default:
        break;
    }
}

/* Both time events come from app_period, which owns the wall clock boundaries.
 * Forwarding them rather than re-deriving them keeps a single
 * definition of "which 15-minute bucket are we in" for the whole firmware.
 *
 * At wall-clock midnight app_period publishes DAY_CHANGED before TICK_15MIN.
 * The running day total is therefore cleared before the tick persists the
 * preceding day's [23:45, 00:00) bucket. The bucket accumulator is independent
 * of that day-total reset, so its samples are retained. */
static void on_evt_time_tick_15min(app_event_id_t id, const void *payload,
                                   size_t len, void *user)
{
    (void)id; (void)user;

    if (payload == NULL || len != sizeof(uint32_t))
    {
        APP_LOGW("EVT_TIME_TICK_15MIN bad payload len=%u", (unsigned)len);
        return;
    }

    health_worker_on_bucket_boundary(*(const uint32_t *)payload);
}

static void on_evt_time_tick_1min(app_event_id_t id, const void *payload,
                                  size_t len, void *user)
{
    (void)id;
    (void)user;

    if (payload != NULL && len == sizeof(uint32_t))
    {
        health_hrm_set_wall_sec(*(const uint32_t *)payload);
    }

    health_worker_on_minute_tick();
    /* Retries a start refused while the previous session was winding down. */
    try_start_worker();
    health_worker_sync_day();
}

static void on_evt_time_day_changed(app_event_id_t id, const void *payload,
                                    size_t len, void *user)
{
    (void)id; (void)payload; (void)len; (void)user;

    health_worker_on_day_changed();
    health_night_refresh();
}

static void on_evt_power_low(app_event_id_t id, const void *payload,
                             size_t len, void *user)
{
    (void)id; (void)payload; (void)len; (void)user;
    APP_LOGW("EVT_POWER_LOW — stopping health worker");
    uint32_t key = os_lock();
    s_low_power = true;
    os_unlock(key);
    health_workout_end_for_power();
    health_worker_stop(HEALTH_STOP_FLUSH);
    health_hrm_set_suspended(true);
}

static void on_evt_power_level(app_event_id_t id, const void *payload,
                               size_t len, void *user)
{
    (void)id; (void)user;
    if (!s_low_power || payload == NULL || len != sizeof(uint8_t) ||
        *(const uint8_t *)payload < HEALTH_RESUME_PERCENT)
    {
        return;
    }

    APP_LOGI("battery recovered: resuming health sampling");
    uint32_t key = os_lock();
    s_low_power = false;
    os_unlock(key);
    health_hrm_set_suspended(false);
    publish_health_changed();
    try_start_worker();
}

/* Data service used by the L2 protocol: the caller keeps the read cursor by
 * asking for one record at a time, so no module-to-module API call is needed.
 * The response is a raw byte envelope, see EVT_HEALTH_DATA_RSP above. */
#define HEALTH_RSP_LEN 28u
_Static_assert(HEALTH_RSP_LEN <= APP_EVENT_MAX_PAYLOAD,
               "health response must fit one event queue slot");

static void on_health_data_req(app_event_id_t id, const void *payload,
                               size_t len, void *user)
{
    (void)id;
    (void)user;

    if (payload == NULL || len < sizeof(uint8_t))
    {
        return;
    }

    const uint8_t *req = (const uint8_t *)payload;
    const uint8_t op = req[0];
    const app_health_domain_t domain =
        (len >= 2u) ? (app_health_domain_t)req[1] : APP_HEALTH_DOMAIN_PEDO;
    uint8_t rsp[HEALTH_RSP_LEN] = {0};
    int16_t status = 0;
    uint32_t count = 0u;
    uint8_t data_len = 0u;

    rsp[0] = op;

    switch (op)
    {
    case APP_HEALTH_OP_RESET:
        app_health_history_reset_uncommitted_domain(APP_HEALTH_DOMAIN_PEDO);
        app_health_history_reset_uncommitted_domain(APP_HEALTH_DOMAIN_SLEEP);
        app_health_history_reset_uncommitted_domain(APP_HEALTH_DOMAIN_HR);
        app_health_history_reset_uncommitted_domain(APP_HEALTH_DOMAIN_SPO2);
        app_health_history_reset_uncommitted_domain(APP_HEALTH_DOMAIN_WORKOUT);
        break;
    case APP_HEALTH_OP_COUNT:
        status = (int16_t)app_health_history_pending_count_domain(domain,
                                                                 &count);
        break;
    case APP_HEALTH_OP_NEXT:
        {
            uint8_t record[18];
            const int rc = app_health_history_read_domain(domain, record,
                                                         sizeof(record));
            status = (int16_t)rc;
            if (rc > 0)
            {
                const size_t record_size =
                    app_health_history_record_size(domain);
                if (record_size == 0u || record_size > sizeof(record))
                {
                    status = -EINVAL;
                }
                else
                {
                    memcpy(&rsp[8], record, record_size);
                    data_len = (uint8_t)record_size;
                }
            }
        }
        break;
    case APP_HEALTH_OP_COMMIT:
        status = (int16_t)app_health_history_commit_domain(domain);
        break;
    case APP_HEALTH_OP_TODAY:
        {
            health_daily_rollup_t today;
            app_health_get_today(&today);
            memcpy(&rsp[8], &today.steps, sizeof(today.steps));
            memcpy(&rsp[12], &today.distance_m, sizeof(today.distance_m));
            memcpy(&rsp[16], &today.calories_dkcal,
                   sizeof(today.calories_dkcal));
            memcpy(&rsp[20], &today.active_minutes,
                   sizeof(today.active_minutes));
            rsp[22] = today.hr_bpm;
            memcpy(&rsp[23], &today.hr_ts, sizeof(today.hr_ts));
            data_len = 19u;
        }
        break;
    default:
        status = -EINVAL;
        break;
    }

    memcpy(&rsp[1], &status, sizeof(status));
    memcpy(&rsp[3], &count, sizeof(count));
    rsp[7] = data_len;

    if (app_event_publish(EVT_HEALTH_DATA_RSP, rsp, sizeof(rsp)) != 0)
    {
        APP_LOGE("publish EVT_HEALTH_DATA_RSP failed");
    }
}

static void probe_accelerometer(void)
{
    (void)posix_port_init_all();
    posix_fd_t fd = posix_open("/dev/gsensor0");
    if (fd == POSIX_FD_NULL)
    {
        APP_LOGW("gsensor not available");
        app_health_set_accel_fault(true);
        return;
    }
    const int rc = posix_ioctl(fd, POSIX_GSENSOR_IOCTL_SELF_TEST, NULL);
    (void)posix_close(fd);
    if (rc != POSIX_OK)
    {
        APP_LOGW("gsensor self-test failed rc=%d", rc);
        app_health_set_accel_fault(true);
    }
}

static int health_init(void)
{
    /* The PPG sensor is independent of the persisted step pipeline. Start it
     * before the FlashDB checks so a storage problem cannot disable HR. */
    if (health_hrm_start() != 0)
    {
        APP_LOGE("heart-rate service not started");
    }
    probe_accelerometer();

    /* The worker must not start without a usable, synchronized store. */
    if (health_db_init() != 0)
    {
        APP_LOGE("health_db_init failed");
        return -1;
    }
    if (health_workout_init() != 0)
    {
        APP_LOGE("workout engine not started");
    }

    if (health_worker_init() != 0)
    {
        APP_LOGE("health_worker_init failed");
        return -1;
    }

    if (app_event_subscribe(EVT_TIME_SYNCED, on_evt_time_synced, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_TIME_SYNCED failed");
        return -1;
    }
    if (app_event_subscribe(EVT_USER_BOUND, on_evt_user_bound, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_USER_BOUND failed");
        return -1;
    }
    if (app_event_subscribe(EVT_TIME_TICK_15MIN, on_evt_time_tick_15min, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_TIME_TICK_15MIN failed");
        /* Fatal for recording: without the tick nothing ever reaches flash. */
        return -1;
    }
    if (app_event_subscribe(EVT_TIME_TICK_1MIN, on_evt_time_tick_1min, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_TIME_TICK_1MIN failed");
        /* Not fatal — only active-minute accounting is affected. */
    }
    if (app_event_subscribe(EVT_TIME_DAY_CHANGED, on_evt_time_day_changed, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_TIME_DAY_CHANGED failed");
        /* Not fatal — buckets still land, but today's total never resets. */
    }
    if (app_event_subscribe(EVT_USER_UNBOUND, on_evt_user_unbound, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_USER_UNBOUND failed");
        /* Not fatal — worker still arms normally, we just won't react to
         * an explicit unbind. */
    }
    if (app_event_subscribe(EVT_POWER_LOW, on_evt_power_low, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_POWER_LOW failed");
        /* Not fatal — recording still works, just no low-battery guard. */
    }
    if (app_event_subscribe(EVT_POWER_LEVEL, on_evt_power_level, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_POWER_LEVEL failed");
        /* Not fatal — sampling then stays off after a low battery. */
    }

    if (app_event_subscribe(EVT_HEALTH_MEASURE_REQ,
                            on_evt_health_measure_req, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_HEALTH_MEASURE_REQ failed");
        return -1;
    }
    if (app_event_subscribe(EVT_HEALTH_DATA_REQ,
                            on_health_data_req, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_HEALTH_DATA_REQ failed");
        return -1;
    }

    APP_LOGI("app_health init: awaiting EVT_TIME_SYNCED && EVT_USER_BOUND");
    return 0;
}

const app_module_t app_health_module =
{
    .name = "health",
    .init = health_init,
};

APP_MODULE_REGISTER(app_health_module, 130);
