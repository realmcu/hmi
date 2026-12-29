/*
 * app_health.c
 *
 * Health module lifecycle. Owns the plumbing that ties health_worker
 * (IMU + pedometer), health_hrm (VC930x heart rate) and health_db (FlashDB
 * TSDB) into the app-layer event bus.
 *
 * Arming sequence
 * ---------------
 * The raw IMU worker always runs: double tap is this screenless product's
 * virtual key and the 0x17 debug stream must work before bind. The pedometer
 * algorithm inside the worker only arms after BOTH EVT_TIME_SYNCED and
 * EVT_USER_BOUND, and disarms on EVT_USER_UNBOUND or EVT_POWER_LOW.
 *
 * Responsibilities:
 *  1. init() -- start the HR service, warm up the pedometer store, subscribe
 *              to time/bind/power/health events, start the IMU worker.
 *  2. on_evt_time_synced / on_evt_user_bound -- arm the pedometer once both
 *              preconditions hold.
 *  3. on_evt_user_unbound -- disarm the pedometer and zero today's rollup.
 *  4. on_evt_time_tick_15min / on_evt_time_day_changed -- forward bucket
 *              boundaries and day rollovers to the worker.
 *  5. on_evt_power_low -- flush and stop the worker; suspend HR.
 *  6. on_evt_health_measure_req / on_health_data_req -- HR start/stop and the
 *              L2 0x05 history/today sync.
 */
#include "app_health.h"
#include "app_health_internal.h"
#include "health_hrm.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <os_sched.h>

APP_LOG_MODULE_REGISTER(app_health);

/* Both events land on app_task, so these lifecycle flags are serialised. */
static bool s_time_synced;
static bool s_user_bound;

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

void app_health_start_heart_rate(void)
{
    health_hrm_start_heart_rate();
}

void app_health_stop_heart_rate(void)
{
    health_hrm_stop_heart_rate();
}

void app_health_get_today(health_daily_rollup_t *out)
{
    if (out == NULL)
    {
        return;
    }
    health_worker_get_today(out);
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

    /* Let the worker observe stop before clearing the store, so no partial
     * bucket can be flushed after it has been erased. */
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

    return health_db_clear_all();
}

void app_health_publish_steps_updated(uint32_t steps)
{
    const int rc = app_event_publish(EVT_HEALTH_STEPS_UPDATED,
                                     &steps, sizeof(steps));
    if (rc != 0)
    {
        APP_LOGW("publish EVT_HEALTH_STEPS_UPDATED rc=%d", rc);
    }
}

bool app_health_get_accel(int16_t xyz[3])
{
    return health_worker_get_accel(xyz);
}

bool app_health_get_gyro(int16_t xyz[3])
{
    return health_worker_get_gyro(xyz);
}

static void try_arm_pedometer(void)
{
    if (s_time_synced && s_user_bound)
    {
        health_worker_set_armed(true);
    }
}

static void on_evt_time_synced(app_event_id_t id, const void *payload,
                               size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;

    s_time_synced = true;
    APP_LOGI("EVT_TIME_SYNCED received (user_bound=%d)", (int)s_user_bound);
    try_arm_pedometer();
}

static void on_evt_user_bound(app_event_id_t id, const void *payload,
                              size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;

    s_user_bound = true;
    APP_LOGI("EVT_USER_BOUND received (time_synced=%d)", (int)s_time_synced);
    try_arm_pedometer();
}

static void on_evt_user_unbound(app_event_id_t id, const void *payload,
                                size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;

    APP_LOGW("EVT_USER_UNBOUND: disarming pedometer");
    s_user_bound = false;
    health_worker_set_armed(false);
}

static void on_evt_time_tick_15min(app_event_id_t id, const void *payload,
                                   size_t len, void *user)
{
    (void)id;
    (void)user;

    if (payload == NULL || len != sizeof(uint32_t))
    {
        APP_LOGW("EVT_TIME_TICK_15MIN bad payload len=%u", (unsigned)len);
        return;
    }
    health_worker_on_bucket_boundary(*(const uint32_t *)payload);
}

static void on_evt_time_day_changed(app_event_id_t id, const void *payload,
                                    size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;
    health_worker_on_day_changed();
}

static void on_evt_power_low(app_event_id_t id, const void *payload,
                             size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;

    APP_LOGW("EVT_POWER_LOW: stopping health worker + HR");
    health_worker_stop(HEALTH_STOP_FLUSH);
    health_hrm_set_suspended(true);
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
    case EVT_HEALTH_REQ_HR_START:
        app_health_start_heart_rate();
        break;
    case EVT_HEALTH_REQ_HR_STOP:
        app_health_stop_heart_rate();
        break;
    default:
        break;
    }
}

/* Data service used by the L2 protocol: the caller keeps the read cursor by
 * asking for one record at a time, so no module-to-module API call is needed.
 * The response is a raw byte envelope, see EVT_HEALTH_DATA_RSP. */
#define HEALTH_RSP_LEN 26u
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

    const uint8_t op = *(const uint8_t *)payload;
    uint8_t rsp[HEALTH_RSP_LEN] = {0};
    int16_t status = 0;
    uint32_t count = 0u;
    uint8_t data_len = 0u;

    rsp[0] = op;

    switch (op)
    {
    case APP_HEALTH_OP_RESET:
        app_health_history_reset_uncommitted();
        break;
    case APP_HEALTH_OP_COUNT:
        status = (int16_t)app_health_history_pending_count(&count);
        break;
    case APP_HEALTH_OP_NEXT:
        {
            health_pedo_record_t record;
            const int rc = app_health_history_read(&record);
            status = (int16_t)rc;
            if (rc > 0)
            {
                memcpy(&rsp[8], &record, sizeof(record));
                data_len = (uint8_t)sizeof(record);
            }
        }
        break;
    case APP_HEALTH_OP_COMMIT:
        status = (int16_t)app_health_history_commit();
        break;
    case APP_HEALTH_OP_TODAY:
        {
            health_daily_rollup_t today;
            app_health_get_today(&today);
            memcpy(&rsp[8], &today.steps, sizeof(today.steps));
            memcpy(&rsp[12], &today.distance_m, sizeof(today.distance_m));
            memcpy(&rsp[16], &today.calories_dkcal,
                   sizeof(today.calories_dkcal));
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

static int health_init(void)
{
    /* The PPG sensor is independent of the persisted step pipeline. Start it
     * before FlashDB checks so a storage problem cannot disable HR. */
    if (health_hrm_start() != 0)
    {
        APP_LOGE("heart-rate service not started");
    }

    if (health_db_init() != 0)
    {
        APP_LOGE("health_db_init failed; pedometer writes will be retained");
    }
    if (health_worker_init() != 0)
    {
        APP_LOGE("health_worker_init failed");
        return -1;
    }

    if (app_event_subscribe(EVT_TIME_SYNCED,
                            on_evt_time_synced, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_TIME_SYNCED failed");
        return -1;
    }
    if (app_event_subscribe(EVT_USER_BOUND,
                            on_evt_user_bound, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_USER_BOUND failed");
        return -1;
    }
    if (app_event_subscribe(EVT_TIME_TICK_15MIN,
                            on_evt_time_tick_15min, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_TIME_TICK_15MIN failed");
        /* Fatal for recording: without the tick nothing reaches flash. */
        return -1;
    }
    if (app_event_subscribe(EVT_TIME_DAY_CHANGED,
                            on_evt_time_day_changed, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_TIME_DAY_CHANGED failed");
        /* Not fatal: buckets still flush, but today's total never resets. */
    }
    if (app_event_subscribe(EVT_USER_UNBOUND,
                            on_evt_user_unbound, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_USER_UNBOUND failed");
    }
    if (app_event_subscribe(EVT_POWER_LOW, on_evt_power_low, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_POWER_LOW failed");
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

    /* Unlike the watch's pedometer-only worker, the IMU worker is not gated
     * on time/bind: double tap is the virtual key and 0x17 debug must work
     * before bind. Only the HealthAlgorithm feed is armed later. */
    if (health_worker_start() != 0)
    {
        APP_LOGE("health_worker_start failed");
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
