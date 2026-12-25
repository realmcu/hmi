/*
 * Pedometer and health sysval adapters.
 */

#if __has_include("app_health.h")
#include "app_health.h"
#define SYSVAL_HAVE_HEALTH 1
#else
#define SYSVAL_HAVE_HEALTH 0
#endif
#include "app_ui_sysval.h"

#include "gui_components_init.h"
#include "gui_port_sysval_common.h"
#include "gui_sysval_keys.h"

static void get_today(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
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
    health_daily_rollup_t today;
    app_health_get_today(&today);
    gui_port_sysval_respond_int(request,
                                (int32_t)((today.calories_dkcal + 5u) / 10u));
#else
    gui_port_sysval_respond_error(request);
#endif
}

static void get_step_target(gui_sysval_request_t *request)
{
    gui_port_sysval_respond_int(request, APP_UI_SYSVAL_STEP_TARGET_DEFAULT);
}

static void get_calorie_target(gui_sysval_request_t *request)
{
    gui_port_sysval_respond_int(request, APP_UI_SYSVAL_CALORIE_TARGET_DEFAULT);
}

static void get_unavailable(gui_sysval_request_t *request)
{
    gui_port_sysval_respond_error(request);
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
#if SYSVAL_HAVE_HEALTH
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
    .get_request = get_unavailable,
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
    .get_request = get_unavailable,
};

static gui_sysval_adapter_t sleep_light_adapter = {
    .key = GUI_SYSVAL_KEY_HEALTH_SLEEP_LIGHT,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_unavailable,
};

static gui_sysval_adapter_t accel_state_adapter = {
    .key = APP_UI_SYSVAL_KEY_SENSOR_ACCELEROMETER_STATE,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_accel_state,
};

static gui_sysval_adapter_t ppg_state_adapter = {
    .key = APP_UI_SYSVAL_KEY_SENSOR_PPG_STATE,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_ppg_state,
};

static gui_sysval_adapter_t heart_rate_status_adapter = {
    .key = APP_UI_SYSVAL_KEY_HEALTH_HEART_RATE_STATUS,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_heart_rate_status,
};

static gui_sysval_adapter_t spo2_status_adapter = {
    .key = APP_UI_SYSVAL_KEY_HEALTH_SPO2_STATUS,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_spo2_status,
};

static int gui_port_sysval_health_init(void)
{
    gui_sysval_adapter_t *const adapters[] = {
        &steps_adapter,
        &distance_adapter,
        &calories_adapter,
        &step_target_adapter,
        &calorie_target_adapter,
        &heart_rate_adapter,
        &heart_rate_measuring_adapter,
        &heart_rate_age_adapter,
        &wearing_adapter,
        &spo2_adapter,
        &spo2_measuring_adapter,
        &sleep_deep_adapter,
        &sleep_light_adapter,
        &accel_state_adapter,
        &ppg_state_adapter,
        &heart_rate_status_adapter,
        &spo2_status_adapter,
    };
    return gui_port_sysval_register_adapters(
        adapters, sizeof(adapters) / sizeof(adapters[0]));
}

GUI_INIT_DEVICE_EXPORT(gui_port_sysval_health_init);
