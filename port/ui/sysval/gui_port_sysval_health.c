/*
 * Pedometer and health sysval adapters.
 */

#if __has_include("app_health.h")
#include "app_health.h"
#define SYSVAL_HAVE_HEALTH 1
#else
#define SYSVAL_HAVE_HEALTH 0
#endif
#if __has_include("watch_l2_cmd_health.h")
#include "watch_l2_cmd_health.h"
#define SYSVAL_HAVE_HEALTH_SYNC 1
#else
#define SYSVAL_HAVE_HEALTH_SYNC 0
#endif
#if __has_include("watch_l2_cmd_measure.h")
#include "watch_l2_cmd_measure.h"
#define SYSVAL_HAVE_MEASURE 1
#else
#define SYSVAL_HAVE_MEASURE 0
#endif
#include "app_ui_sysval.h"

#include "app_setting.h"
#include "gui_components_init.h"
#include "gui_port_sysval_common.h"
#include "gui_sysval_keys.h"

#include <os_sched.h>
#include <os_sync.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void get_today(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    if (!app_health_get_today_age(NULL))
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    health_daily_rollup_t today;
    app_health_get_today(&today);
    gui_port_sysval_respond_int(request, (int32_t)today.steps);
#else
    gui_port_sysval_respond_error(request);
#endif
}

static void get_distance(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    if (!app_health_get_today_age(NULL))
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    health_daily_rollup_t today;
    app_health_get_today(&today);
    gui_port_sysval_respond_int(request, (int32_t)today.distance_m);
#else
    gui_port_sysval_respond_error(request);
#endif
}

static void get_calories(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    if (!app_health_get_today_age(NULL))
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    health_daily_rollup_t today;
    app_health_get_today(&today);
    gui_port_sysval_respond_int(request,
                                (int32_t)((today.calories_dkcal + 5u) / 10u));
#else
    gui_port_sysval_respond_error(request);
#endif
}

static void get_pedometer_age(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    uint32_t age_s = 0;
    if (app_health_get_today_age(&age_s))
    {
        gui_port_sysval_respond_int(request, (int32_t)age_s);
    }
    else
    {
        gui_port_sysval_respond_error(request);
    }
#else
    gui_port_sysval_respond_error(request);
#endif
}

#if SYSVAL_HAVE_HEALTH
/* Reads ",<number>" and advances @p p past it. */
static bool parse_field(const char **p, uint32_t *out)
{
    const char *s = *p;
    if (s[0] != ',' || s[1] < '0' || s[1] > '9')
    {
        return false;
    }
    char *end = NULL;
    *out = (uint32_t)strtoul(&s[1], &end, 10);
    *p = end;
    return true;
}

/* "sleep,<date>" -> "<state>,<start>,<end>,<deep>,<light>,<rem>,<awake>,<n>"
 * "sleep,<date>,<i>" -> "<stage>,<start>,..." from stage i of n on, as many
 * whole pairs as fit, empty past the last one.
 * State is app_health_night_state_t, stage HEALTH_SLEEP_STATE_*. Start and end
 * are minutes from the date's midnight, negative on the evening before. */
static int query_sleep(const char *p, char *result, size_t size)
{
    uint32_t date = 0u;
    uint32_t first = 0u;
    if (!parse_field(&p, &date))
    {
        return -EINVAL;
    }
    const bool list = *p != '\0';
    if (list && (!parse_field(&p, &first) || *p != '\0' || first > UINT16_MAX))
    {
        return -EINVAL;
    }

    health_night_t night;
    int rc = app_health_sleep_query(date, &night);
    if (rc != 0)
    {
        return rc;
    }
    /* A night starts within the 18 h from 18:00 on the evening before. */
    const int32_t midnight =
        (int32_t)((night.start + 6u * 3600u) / 86400u * 86400u);
    if (!list)
    {
        const bool any = night.start != 0u;
        const int len = snprintf(result, size, "%u,%d,%d,%u,%u,%u,%u,%u",
                                 (unsigned)night.state,
                                 any ? (int)(((int32_t)night.start - midnight) / 60) : 0,
                                 any ? (int)(((int32_t)night.end - midnight) / 60) : 0,
                                 (unsigned)night.deep_min, (unsigned)night.light_min,
                                 (unsigned)night.rem_min, (unsigned)night.awake_min,
                                 (unsigned)night.stages);
        return len > 0 && (size_t)len < size ? 0 : -ERANGE;
    }

    app_health_sleep_stage_t stages[8];
    rc = app_health_sleep_stages(date, (uint16_t)first, stages,
                                 sizeof(stages) / sizeof(stages[0]));
    size_t used = 0u;
    result[0] = '\0';
    for (int i = 0; i < rc; i++)
    {
        const int len = snprintf(&result[used], size - used, "%s%u,%d",
                                 i != 0 ? "," : "", (unsigned)stages[i].state,
                                 (int)(((int32_t)stages[i].start - midnight) /
                                       60));
        if (len < 0 || (size_t)len >= size - used)
        {
            result[used] = '\0';
            break;
        }
        used += (size_t)len;
    }
    return rc < 0 ? rc : 0;
}

/* "pedo,<date>,<start>,<span>" -> "<steps>,<m>,<kcal>,<buckets>,<first>". */
static int query_history(const char *query, char *result, size_t size)
{
    if (strncmp(query, "sleep", 5) == 0)
    {
        return query_sleep(query + 5, result, size);
    }
    if (strncmp(query, "pedo", 4) != 0)
    {
        return -EINVAL;
    }

    const char *p = query + 4;
    uint32_t date = 0u;
    uint32_t start = 0u;
    uint32_t span = 0u;
    if (!parse_field(&p, &date) || !parse_field(&p, &start) ||
        !parse_field(&p, &span) || *p != '\0' ||
        start > UINT16_MAX || span > UINT16_MAX)
    {
        return -EINVAL;
    }

    health_activity_span_t activity;
    const int rc = app_health_activity_query(date, (uint16_t)start,
                                             (uint16_t)span, &activity);
    if (rc != 0)
    {
        return rc;
    }
    (void)snprintf(result, size, "%u,%u,%u,%u,%d",
                   (unsigned)activity.steps, (unsigned)activity.distance_m,
                   (unsigned)((activity.calories_dkcal + 5u) / 10u),
                   (unsigned)activity.buckets, (int)activity.first_min);
    return 0;
}
#endif

static void set_history_request(const gui_sysval_value_t *value,
                                gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    char result[GUI_SYSVAL_STR_MAX];
    const int rc = value != NULL
                       ? query_history(value->data.s, result, sizeof(result))
                       : -EINVAL;
    if (rc == 0)
    {
        gui_port_sysval_respond_str(request, result);
    }
    else if (rc == -EINVAL)
    {
        gui_sysval_respond(request, GUI_SYSVAL_STATUS_INVALID_VALUE, NULL);
    }
    else
    {
        gui_port_sysval_respond_error(request);
    }
#else
    gui_port_sysval_respond_error(request);
#endif
}

static void get_step_target(gui_sysval_request_t *request)
{
    app_setting_goal_t goal;
    app_setting_get_goal(&goal);
    gui_port_sysval_respond_int(request, (int32_t)goal.steps);
}

static void get_calorie_target(gui_sysval_request_t *request)
{
    app_setting_goal_t goal;
    app_setting_get_goal(&goal);
    gui_port_sysval_respond_int(request, (int32_t)goal.calories);
}

static void get_sleep_target(gui_sysval_request_t *request)
{
    app_setting_goal_t goal;
    app_setting_get_goal(&goal);
    gui_port_sysval_respond_int(request, (int32_t)goal.sleep_minutes);
}

#if SYSVAL_HAVE_HEALTH
/* Last night's figures; false while there are none or they may still change. */
static bool last_night(health_night_t *night)
{
    return app_health_sleep_today(night) == 0 &&
           (night->state == APP_HEALTH_NIGHT_COMPLETE ||
            night->state == APP_HEALTH_NIGHT_GAP);
}
#endif

static void get_sleep_deep(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    health_night_t night;
    if (last_night(&night))
    {
        gui_port_sysval_respond_int(request, (int32_t)night.deep_min);
        return;
    }
#endif
    gui_port_sysval_respond_error(request);
}

static void get_sleep_light(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    health_night_t night;
    if (last_night(&night))
    {
        gui_port_sysval_respond_int(request, (int32_t)night.light_min);
        return;
    }
#endif
    gui_port_sysval_respond_error(request);
}

static void get_sleep_complete(gui_sysval_request_t *request)
{
    bool complete = false;
#if SYSVAL_HAVE_HEALTH
    health_night_t night;
    complete = last_night(&night) && night.state == APP_HEALTH_NIGHT_COMPLETE;
#endif
    gui_port_sysval_respond_bool(request, complete);
}

static void get_heart_rate(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    uint8_t bpm = 0;
    if (app_health_get_heart_rate(&bpm, NULL))
    {
        gui_port_sysval_respond_int(request, bpm);
    }
    else
    {
        gui_port_sysval_respond_error(request);
    }
#else
    gui_port_sysval_respond_error(request);
#endif
}

static void get_heart_rate_measuring(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    bool measuring = false;
    (void)app_health_get_heart_rate(NULL, &measuring);
    gui_port_sysval_respond_bool(request, measuring);
#else
    gui_port_sysval_respond_bool(request, false);
#endif
}

static void set_heart_rate_measuring(const gui_sysval_value_t *value,
                                     gui_sysval_request_t *request)
{
    const bool measuring = value != NULL && value->data.b;
#if SYSVAL_HAVE_MEASURE
    if (measuring)
    {
        (void)watch_l2_measure_start_heart_rate(
            WATCH_L2_MEAS_INITIATOR_WATCH);
    }
    else
    {
        (void)watch_l2_measure_stop_heart_rate();
    }
#elif SYSVAL_HAVE_HEALTH
    if (measuring)
    {
        app_health_start_heart_rate();
    }
    else
    {
        app_health_stop_heart_rate();
    }
#endif
    gui_port_sysval_respond_bool(request, measuring);
}

static void get_heart_rate_age(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    uint32_t age_s = 0;
    if (app_health_get_heart_rate_age(&age_s))
    {
        gui_port_sysval_respond_int(request, (int32_t)age_s);
    }
    else
    {
        gui_port_sysval_respond_error(request);
    }
#else
    gui_port_sysval_respond_error(request);
#endif
}

static void get_wearing(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    bool wearing = false;
    if (app_health_get_wearing(&wearing))
    {
        gui_port_sysval_respond_bool(request, wearing);
    }
    else
    {
        gui_port_sysval_respond_error(request);
    }
#else
    gui_port_sysval_respond_error(request);
#endif
}

static void get_accel_state(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    gui_port_sysval_respond_int(request,
                                (int32_t)app_health_get_accel_state());
#else
    gui_port_sysval_respond_int(request, 0); /* unsupported */
#endif
}

static void get_ppg_state(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    gui_port_sysval_respond_int(request,
                                (int32_t)app_health_get_ppg_state());
#else
    gui_port_sysval_respond_int(request, 0); /* unsupported */
#endif
}

static void get_heart_rate_status(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    gui_port_sysval_respond_int(
        request, (int32_t)app_health_get_heart_rate_status());
#else
    gui_port_sysval_respond_int(request, 0); /* no result */
#endif
}

static void get_spo2_status(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    gui_port_sysval_respond_int(request,
                                (int32_t)app_health_get_spo2_status());
#else
    gui_port_sysval_respond_int(request, 0); /* no result */
#endif
}

static void get_spo2_measuring(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    bool measuring = false;
    (void)app_health_get_spo2_raw(NULL, NULL, &measuring);
    gui_port_sysval_respond_bool(request, measuring);
#else
    gui_port_sysval_respond_bool(request, false);
#endif
}

static void get_spo2(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    uint8_t pct = 0u;
    if (app_health_get_spo2(&pct, NULL, NULL, NULL))
    {
        gui_port_sysval_respond_int(request, pct);
    }
    else
    {
        gui_port_sysval_respond_error(request);
    }
#else
    gui_port_sysval_respond_error(request);
#endif
}

static void set_spo2_measuring(const gui_sysval_value_t *value,
                               gui_sysval_request_t *request)
{
    const bool measuring = value != NULL && value->data.b;
#if SYSVAL_HAVE_HEALTH
    if (measuring)
    {
        app_health_start_spo2();
    }
    else
    {
        app_health_stop_spo2();
    }
#endif
    gui_port_sysval_respond_bool(request, measuring);
}

static gui_sysval_adapter_t steps_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_PEDOMETER_STEPS,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_today,
};

static gui_sysval_adapter_t distance_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_PEDOMETER_DISTANCE,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_distance,
};

static gui_sysval_adapter_t calories_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_PEDOMETER_CALORIES,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_calories,
};

static gui_sysval_adapter_t pedometer_age_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_PEDOMETER_AGE,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_pedometer_age,
};

static gui_sysval_adapter_t history_request_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_HISTORY_REQUEST,
    .type = GUI_SYSVAL_TYPE_STR,
    .set_request = set_history_request,
};

static gui_sysval_adapter_t step_target_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_PEDOMETER_STEP_TARGET,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_step_target,
};

static gui_sysval_adapter_t calorie_target_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_PEDOMETER_CALORIE_TARGET,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_calorie_target,
};

static gui_sysval_adapter_t sleep_target_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_SLEEP_TARGET,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_sleep_target,
};

static gui_sysval_adapter_t heart_rate_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_HEART_RATE,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_heart_rate,
};

static gui_sysval_adapter_t heart_rate_measuring_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_HEART_RATE_MEASURING,
    .type = GUI_SYSVAL_TYPE_BOOL,
    .get_request = get_heart_rate_measuring,
    .set_request = set_heart_rate_measuring,
};

static gui_sysval_adapter_t heart_rate_age_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_HEART_RATE_AGE,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_heart_rate_age,
};

static gui_sysval_adapter_t wearing_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_WEARING,
    .type = GUI_SYSVAL_TYPE_BOOL,
    .get_request = get_wearing,
};

static gui_sysval_adapter_t spo2_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_SPO2,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_spo2,
};

static gui_sysval_adapter_t spo2_measuring_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_SPO2_MEASURING,
    .type = GUI_SYSVAL_TYPE_BOOL,
    .get_request = get_spo2_measuring,
    .set_request = set_spo2_measuring,
};

static gui_sysval_adapter_t sleep_deep_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_SLEEP_DEEP,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_sleep_deep,
};

static gui_sysval_adapter_t sleep_light_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_SLEEP_LIGHT,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_sleep_light,
};

static gui_sysval_adapter_t sleep_complete_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_SLEEP_SUMMARY_COMPLETE,
    .type = GUI_SYSVAL_TYPE_BOOL,
    .get_request = get_sleep_complete,
};

static gui_sysval_adapter_t accel_state_adapter = {
    .key = GUI_SYSVAL_KEY_SENSOR_ACCELEROMETER_STATE,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_accel_state,
};

static gui_sysval_adapter_t ppg_state_adapter = {
    .key = GUI_SYSVAL_KEY_SENSOR_PPG_STATE,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_ppg_state,
};

static gui_sysval_adapter_t heart_rate_status_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_HEART_RATE_STATUS,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_heart_rate_status,
};

static gui_sysval_adapter_t spo2_status_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_SPO2_STATUS,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_spo2_status,
};

#if SYSVAL_HAVE_HEALTH_SYNC
static watch_l2_health_sync_overview_t s_sync_ov_cache;
static uint32_t s_sync_ov_cache_ms;
static bool s_sync_ov_cache_valid;

static bool sync_overview_get(watch_l2_health_sync_overview_t *out)
{
    const uint32_t now = (uint32_t)os_sys_time_get();
    uint32_t key = os_lock();
    if (s_sync_ov_cache_valid &&
        (uint32_t)(now - s_sync_ov_cache_ms) < 500u)
    {
        *out = s_sync_ov_cache;
        os_unlock(key);
        return true;
    }
    os_unlock(key);

    watch_l2_health_sync_overview_t tmp;
    if (!watch_l2_health_get_sync_overview(&tmp))
    {
        return false;
    }
    key = os_lock();
    s_sync_ov_cache = tmp;
    s_sync_ov_cache_ms = (uint32_t)os_sys_time_get();
    s_sync_ov_cache_valid = true;
    os_unlock(key);
    *out = tmp;
    return true;
}

#define SYNC_INT_ADAPTER(tag, key_literal, dom, member) \
    static void get_sync_##tag(gui_sysval_request_t *request) \
    { \
        watch_l2_health_sync_overview_t ov; \
        if (!sync_overview_get(&ov)) \
        { \
            gui_port_sysval_respond_error(request); \
            return; \
        } \
        gui_port_sysval_respond_int( \
            request, (int32_t)(ov.domain[dom].member)); \
    } \
    static gui_sysval_adapter_t sync_##tag##_adapter = { \
        .key = key_literal, \
        .type = GUI_SYSVAL_TYPE_INT, \
        .get_request = get_sync_##tag, \
    };

#define SYNC_BOOL_ADAPTER(tag, key_literal, dom, member) \
    static void get_sync_##tag(gui_sysval_request_t *request) \
    { \
        watch_l2_health_sync_overview_t ov; \
        if (!sync_overview_get(&ov)) \
        { \
            gui_port_sysval_respond_error(request); \
            return; \
        } \
        gui_port_sysval_respond_bool(request, ov.domain[dom].member); \
    } \
    static gui_sysval_adapter_t sync_##tag##_adapter = { \
        .key = key_literal, \
        .type = GUI_SYSVAL_TYPE_BOOL, \
        .get_request = get_sync_##tag, \
    };

#define SYNC_DOMAIN_ADAPTERS(name, DOM, dom) \
    SYNC_INT_ADAPTER(name##_retained_first, \
        GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_RETAINED_FIRST, \
        dom, retained_first_ts) \
    SYNC_INT_ADAPTER(name##_retained_last, \
        GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_RETAINED_LAST, \
        dom, retained_last_ts) \
    SYNC_INT_ADAPTER(name##_transfer_first, \
        GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_TRANSFER_FIRST, \
        dom, transfer_first_ts) \
    SYNC_INT_ADAPTER(name##_transfer_last, \
        GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_TRANSFER_LAST, \
        dom, transfer_last_ts) \
    SYNC_INT_ADAPTER(name##_confirmed, \
        GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_CONFIRMED, \
        dom, confirmed_ts) \
    SYNC_INT_ADAPTER(name##_resume, \
        GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_RESUME, \
        dom, resume_ts) \
    SYNC_INT_ADAPTER(name##_pending, \
        GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_PENDING, \
        dom, pending_count) \
    SYNC_INT_ADAPTER(name##_last_success, \
        GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_LAST_SUCCESS, \
        dom, last_success_ts) \
    SYNC_BOOL_ADAPTER(name##_waiting_ack, \
        GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_WAITING_ACK, \
        dom, waiting_ack) \
    SYNC_BOOL_ADAPTER(name##_complete, \
        GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_COMPLETE, \
        dom, complete)

SYNC_DOMAIN_ADAPTERS(pedo, PEDO, WATCH_L2_HEALTH_DOMAIN_ACTIVITY)
SYNC_DOMAIN_ADAPTERS(sleep, SLEEP, WATCH_L2_HEALTH_DOMAIN_SLEEP)
SYNC_DOMAIN_ADAPTERS(hr, HR, WATCH_L2_HEALTH_DOMAIN_HR)
SYNC_DOMAIN_ADAPTERS(spo2, SPO2, WATCH_L2_HEALTH_DOMAIN_SPO2)

static void get_sync_state(gui_sysval_request_t *request)
{
    watch_l2_health_sync_overview_t ov;
    if (!sync_overview_get(&ov))
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    gui_port_sysval_respond_int(request, (int32_t)ov.state);
}

static void get_sync_reason(gui_sysval_request_t *request)
{
    watch_l2_health_sync_overview_t ov;
    if (!sync_overview_get(&ov))
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    gui_port_sysval_respond_int(request, (int32_t)ov.reason);
}

static void get_sync_retryable(gui_sysval_request_t *request)
{
    watch_l2_health_sync_overview_t ov;
    if (!sync_overview_get(&ov))
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    gui_port_sysval_respond_bool(request, ov.retryable);
}

static void get_sync_total(gui_sysval_request_t *request)
{
    watch_l2_health_sync_overview_t ov;
    if (!sync_overview_get(&ov))
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    gui_port_sysval_respond_int(request, (int32_t)ov.session_total);
}

static void get_sync_sent(gui_sysval_request_t *request)
{
    watch_l2_health_sync_overview_t ov;
    if (!sync_overview_get(&ov))
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    gui_port_sysval_respond_int(request, (int32_t)ov.session_sent);
}

static void set_sync_retry(const gui_sysval_value_t *value,
                           gui_sysval_request_t *request)
{
    if (value == NULL || !value->data.b)
    {
        gui_sysval_respond(request, GUI_SYSVAL_STATUS_INVALID_VALUE, NULL);
        return;
    }
    if (!watch_l2_health_retry_sync())
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    gui_port_sysval_respond_bool(request, true);
}

static gui_sysval_adapter_t sync_state_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_SYNC_STATE,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_sync_state,
};
static gui_sysval_adapter_t sync_reason_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_SYNC_REASON,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_sync_reason,
};
static gui_sysval_adapter_t sync_retryable_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_SYNC_RETRYABLE,
    .type = GUI_SYSVAL_TYPE_BOOL,
    .get_request = get_sync_retryable,
};
static gui_sysval_adapter_t sync_retry_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_SYNC_RETRY,
    .type = GUI_SYSVAL_TYPE_BOOL,
    .set_request = set_sync_retry,
};
static gui_sysval_adapter_t sync_total_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_SYNC_TOTAL,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_sync_total,
};
static gui_sysval_adapter_t sync_sent_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_SYNC_SENT,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_sync_sent,
};

#define SYNC_DOMAIN_ADAPTER_PTRS(name) \
    &sync_##name##_retained_first_adapter, \
    &sync_##name##_retained_last_adapter, \
    &sync_##name##_transfer_first_adapter, \
    &sync_##name##_transfer_last_adapter, \
    &sync_##name##_confirmed_adapter, \
    &sync_##name##_resume_adapter, \
    &sync_##name##_pending_adapter, \
    &sync_##name##_last_success_adapter, \
    &sync_##name##_waiting_ack_adapter, \
    &sync_##name##_complete_adapter

static gui_sysval_adapter_t *const s_sync_adapters[] = {
    &sync_state_adapter,
    &sync_reason_adapter,
    &sync_retryable_adapter,
    &sync_retry_adapter,
    &sync_total_adapter,
    &sync_sent_adapter,
    SYNC_DOMAIN_ADAPTER_PTRS(pedo),
    SYNC_DOMAIN_ADAPTER_PTRS(sleep),
    SYNC_DOMAIN_ADAPTER_PTRS(hr),
    SYNC_DOMAIN_ADAPTER_PTRS(spo2),
};
#endif /* SYSVAL_HAVE_HEALTH_SYNC */

void app_ui_sysval_publish_health_sync(void)
{
#if SYSVAL_HAVE_HEALTH_SYNC
    watch_l2_health_sync_overview_t ov;
    if (!watch_l2_health_get_sync_overview(&ov))
    {
        return;
    }
    const uint32_t key = os_lock();
    s_sync_ov_cache = ov;
    s_sync_ov_cache_ms = (uint32_t)os_sys_time_get();
    s_sync_ov_cache_valid = true;
    os_unlock(key);

    gui_sysval_value_t v;
#define PUB_SYNC_INT(key_expr, val_expr) \
    do \
    { \
        v = gui_sysval_value_int((int32_t)(val_expr)); \
        (void)gui_sysval_publish((key_expr), &v); \
    } while (0)
#define PUB_SYNC_BOOL(key_expr, val_expr) \
    do \
    { \
        v = gui_sysval_value_bool(val_expr); \
        (void)gui_sysval_publish((key_expr), &v); \
    } while (0)

    PUB_SYNC_INT(GUI_SYSVAL_KEY_HEALTH_SYNC_STATE, ov.state);
    PUB_SYNC_INT(GUI_SYSVAL_KEY_HEALTH_SYNC_REASON, ov.reason);
    PUB_SYNC_BOOL(GUI_SYSVAL_KEY_HEALTH_SYNC_RETRYABLE, ov.retryable);
    PUB_SYNC_INT(GUI_SYSVAL_KEY_HEALTH_SYNC_TOTAL, ov.session_total);
    PUB_SYNC_INT(GUI_SYSVAL_KEY_HEALTH_SYNC_SENT, ov.session_sent);

#define PUB_SYNC_DOMAIN(name, DOM, dom) \
    do \
    { \
        PUB_SYNC_INT(GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_RETAINED_FIRST, \
                     ov.domain[dom].retained_first_ts); \
        PUB_SYNC_INT(GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_RETAINED_LAST, \
                     ov.domain[dom].retained_last_ts); \
        PUB_SYNC_INT(GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_TRANSFER_FIRST, \
                     ov.domain[dom].transfer_first_ts); \
        PUB_SYNC_INT(GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_TRANSFER_LAST, \
                     ov.domain[dom].transfer_last_ts); \
        PUB_SYNC_INT(GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_CONFIRMED, \
                     ov.domain[dom].confirmed_ts); \
        PUB_SYNC_INT(GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_RESUME, \
                     ov.domain[dom].resume_ts); \
        PUB_SYNC_INT(GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_PENDING, \
                     ov.domain[dom].pending_count); \
        PUB_SYNC_INT(GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_LAST_SUCCESS, \
                     ov.domain[dom].last_success_ts); \
        PUB_SYNC_BOOL(GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_WAITING_ACK, \
                      ov.domain[dom].waiting_ack); \
        PUB_SYNC_BOOL(GUI_SYSVAL_KEY_HEALTH_SYNC_##DOM##_COMPLETE, \
                      ov.domain[dom].complete); \
    } while (0)

    PUB_SYNC_DOMAIN(pedo, PEDO, WATCH_L2_HEALTH_DOMAIN_ACTIVITY);
    PUB_SYNC_DOMAIN(sleep, SLEEP, WATCH_L2_HEALTH_DOMAIN_SLEEP);
    PUB_SYNC_DOMAIN(hr, HR, WATCH_L2_HEALTH_DOMAIN_HR);
    PUB_SYNC_DOMAIN(spo2, SPO2, WATCH_L2_HEALTH_DOMAIN_SPO2);

#undef PUB_SYNC_DOMAIN
#undef PUB_SYNC_BOOL
#undef PUB_SYNC_INT
#endif
}

static int gui_port_sysval_health_init(void)
{
    gui_sysval_adapter_t *const adapters[] = {
        &steps_adapter,
        &distance_adapter,
        &calories_adapter,
        &pedometer_age_adapter,
        &history_request_adapter,
        &step_target_adapter,
        &calorie_target_adapter,
        &sleep_target_adapter,
        &heart_rate_adapter,
        &heart_rate_measuring_adapter,
        &heart_rate_age_adapter,
        &wearing_adapter,
        &spo2_adapter,
        &spo2_measuring_adapter,
        &sleep_deep_adapter,
        &sleep_light_adapter,
        &sleep_complete_adapter,
        &accel_state_adapter,
        &ppg_state_adapter,
        &heart_rate_status_adapter,
        &spo2_status_adapter,
    };
    int rc = gui_port_sysval_register_adapters(
        adapters, sizeof(adapters) / sizeof(adapters[0]));
#if SYSVAL_HAVE_HEALTH_SYNC
    if (rc == 0)
    {
        rc = gui_port_sysval_register_adapters(
            s_sync_adapters,
            sizeof(s_sync_adapters) / sizeof(s_sync_adapters[0]));
    }
#endif
    return rc;
}

GUI_INIT_DEVICE_EXPORT(gui_port_sysval_health_init);
