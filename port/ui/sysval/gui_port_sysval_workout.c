/*
 * workout/... sysval adapters. The UI starts, pauses and finishes a session by
 * writing workout/state after workout/mode; every other key is a result.
 */

#include "gui_port_sysval_common.h"
#include "gui_port_sysval_workout.h"
#include "gui_components_init.h"

#include <string.h>

static const char *const s_state_names[] =
{
    "idle", "countdown", "active", "paused", "finished",
};

static const char *const s_mode_names[] =
{
    "none", "running", "walking", "cycling",
};

const char *gui_port_sysval_workout_state_name(uint8_t state)
{
    return state < sizeof(s_state_names) / sizeof(s_state_names[0])
           ? s_state_names[state] : s_state_names[0];
}

const char *gui_port_sysval_workout_mode_name(uint8_t mode)
{
    return mode < sizeof(s_mode_names) / sizeof(s_mode_names[0])
           ? s_mode_names[mode] : s_mode_names[0];
}

static void respond_state(gui_sysval_request_t *request)
{
    app_workout_snapshot_t snap;
    app_workout_get(&snap);
    gui_port_sysval_respond_str(request,
                                gui_port_sysval_workout_state_name(snap.state));
}

static void get_state(gui_sysval_request_t *request)
{
    respond_state(request);
}

static void set_state(const gui_sysval_value_t *value,
                      gui_sysval_request_t *request)
{
    const char *token = value != NULL ? value->data.s : "";
    app_workout_snapshot_t snap;
    app_workout_get(&snap);

    app_workout_result_t result;
    if (strcmp(token, "countdown") == 0)
    {
        result = app_workout_countdown();
    }
    else if (strcmp(token, "active") == 0)
    {
        if (snap.state == APP_WORKOUT_ACTIVE)
        {
            result = APP_WORKOUT_OK;
        }
        else if (snap.state == APP_WORKOUT_PAUSED)
        {
            result = app_workout_resume();
        }
        else
        {
            result = app_workout_start(app_workout_get_selected_mode(),
                                       APP_WORKOUT_BY_WATCH);
        }
    }
    else if (strcmp(token, "paused") == 0)
    {
        result = app_workout_pause();
    }
    else if (strcmp(token, "finished") == 0)
    {
        result = app_workout_finish(APP_WORKOUT_BY_WATCH);
    }
    else if (strcmp(token, "idle") == 0)
    {
        result = app_workout_reset();
    }
    else
    {
        gui_sysval_respond(request, GUI_SYSVAL_STATUS_INVALID_VALUE, NULL);
        return;
    }

    if (result == APP_WORKOUT_OK)
    {
        respond_state(request);
    }
    else
    {
        gui_port_sysval_respond_error(request);
    }
}

static void get_mode(gui_sysval_request_t *request)
{
    app_workout_snapshot_t snap;
    app_workout_get(&snap);
    /* While idle this is the mode chosen for the next session, if any. */
    if (snap.mode == APP_WORKOUT_MODE_NONE)
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    gui_port_sysval_respond_str(request,
                                gui_port_sysval_workout_mode_name(snap.mode));
}

static void set_mode(const gui_sysval_value_t *value,
                     gui_sysval_request_t *request)
{
    const char *token = value != NULL ? value->data.s : "";
    uint8_t mode = APP_WORKOUT_MODE_RUNNING;
    while (mode < sizeof(s_mode_names) / sizeof(s_mode_names[0]) &&
           strcmp(token, s_mode_names[mode]) != 0)
    {
        mode++;
    }
    if (mode >= sizeof(s_mode_names) / sizeof(s_mode_names[0]))
    {
        gui_sysval_respond(request, GUI_SYSVAL_STATUS_INVALID_VALUE, NULL);
        return;
    }
    if (app_workout_set_mode((app_workout_mode_t)mode) != APP_WORKOUT_OK)
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    gui_port_sysval_respond_str(request, s_mode_names[mode]);
}

/* Every result key errors while idle; motion keys also without a source. */
static bool snapshot_for(gui_sysval_request_t *request,
                         app_workout_snapshot_t *snap, bool motion)
{
    app_workout_get(snap);
    if (snap->state == APP_WORKOUT_IDLE || (motion && !snap->motion_valid))
    {
        gui_port_sysval_respond_error(request);
        return false;
    }
    return true;
}

#define WORKOUT_INT_GETTER(name, motion, member) \
    static void get_##name(gui_sysval_request_t *request) \
    { \
        app_workout_snapshot_t snap; \
        if (snapshot_for(request, &snap, motion)) \
        { \
            gui_port_sysval_respond_int(request, (int32_t)(snap.member)); \
        } \
    }

WORKOUT_INT_GETTER(duration, false, active_s)
WORKOUT_INT_GETTER(pause_duration, false, paused_s)
WORKOUT_INT_GETTER(steps, true, steps)
WORKOUT_INT_GETTER(distance, true, distance_m)

static void get_calories(gui_sysval_request_t *request)
{
    app_workout_snapshot_t snap;
    if (snapshot_for(request, &snap, true))
    {
        gui_port_sysval_respond_int(request,
                                    (int32_t)((snap.calories_dkcal + 5u) / 10u));
    }
}

static void respond_hr(gui_sysval_request_t *request, uint8_t bpm)
{
    if (bpm == 0u)
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    gui_port_sysval_respond_int(request, bpm);
}

static void get_hr_average(gui_sysval_request_t *request)
{
    app_workout_snapshot_t snap;
    app_workout_get(&snap);
    respond_hr(request, snap.state == APP_WORKOUT_IDLE ? 0u : snap.hr_avg);
}

static void get_hr_min(gui_sysval_request_t *request)
{
    app_workout_snapshot_t snap;
    app_workout_get(&snap);
    respond_hr(request, snap.state == APP_WORKOUT_IDLE ? 0u : snap.hr_min);
}

static void get_hr_max(gui_sysval_request_t *request)
{
    app_workout_snapshot_t snap;
    app_workout_get(&snap);
    respond_hr(request, snap.state == APP_WORKOUT_IDLE ? 0u : snap.hr_max);
}

static void get_auto_pause(gui_sysval_request_t *request)
{
    gui_port_sysval_respond_bool(request, app_workout_auto_pause_enabled());
}

static void set_auto_pause(const gui_sysval_value_t *value,
                           gui_sysval_request_t *request)
{
    const bool enabled = value != NULL && value->data.b;
    if (!app_workout_set_auto_pause(enabled))
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    gui_port_sysval_respond_bool(request, enabled);
}

static void get_auto_detect(gui_sysval_request_t *request)
{
    gui_port_sysval_respond_bool(request, app_workout_auto_detect_enabled());
}

static void set_auto_detect(const gui_sysval_value_t *value,
                            gui_sysval_request_t *request)
{
    const bool enabled = value != NULL && value->data.b;
    if (!app_workout_set_auto_detect(enabled))
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    gui_port_sysval_respond_bool(request, enabled);
}

static void get_candidate(gui_sysval_request_t *request)
{
    gui_port_sysval_respond_str(
        request,
        gui_port_sysval_workout_mode_name((uint8_t)app_workout_candidate()));
}

#define WORKOUT_ADAPTER(tag, key_literal, value_type, getter, setter) \
    static gui_sysval_adapter_t tag##_adapter = { \
        .key = key_literal, \
        .type = value_type, \
        .get_request = getter, \
        .set_request = setter, \
    };

WORKOUT_ADAPTER(state, GUI_SYSVAL_KEY_WORKOUT_STATE,
                GUI_SYSVAL_TYPE_STR, get_state, set_state)
WORKOUT_ADAPTER(mode, GUI_SYSVAL_KEY_WORKOUT_MODE,
                GUI_SYSVAL_TYPE_STR, get_mode, set_mode)
WORKOUT_ADAPTER(duration, GUI_SYSVAL_KEY_WORKOUT_DURATION,
                GUI_SYSVAL_TYPE_INT, get_duration, NULL)
WORKOUT_ADAPTER(pause_duration, GUI_SYSVAL_KEY_WORKOUT_PAUSE_DURATION,
                GUI_SYSVAL_TYPE_INT, get_pause_duration, NULL)
WORKOUT_ADAPTER(steps, GUI_SYSVAL_KEY_WORKOUT_STEPS,
                GUI_SYSVAL_TYPE_INT, get_steps, NULL)
WORKOUT_ADAPTER(distance, GUI_SYSVAL_KEY_WORKOUT_DISTANCE,
                GUI_SYSVAL_TYPE_INT, get_distance, NULL)
WORKOUT_ADAPTER(calories, GUI_SYSVAL_KEY_WORKOUT_CALORIES,
                GUI_SYSVAL_TYPE_INT, get_calories, NULL)
WORKOUT_ADAPTER(hr_average, GUI_SYSVAL_KEY_WORKOUT_HEART_RATE_AVERAGE,
                GUI_SYSVAL_TYPE_INT, get_hr_average, NULL)
WORKOUT_ADAPTER(hr_min, GUI_SYSVAL_KEY_WORKOUT_HEART_RATE_MIN,
                GUI_SYSVAL_TYPE_INT, get_hr_min, NULL)
WORKOUT_ADAPTER(hr_max, GUI_SYSVAL_KEY_WORKOUT_HEART_RATE_MAX,
                GUI_SYSVAL_TYPE_INT, get_hr_max, NULL)
WORKOUT_ADAPTER(auto_pause, GUI_SYSVAL_KEY_WORKOUT_AUTO_PAUSE_ENABLED,
                GUI_SYSVAL_TYPE_BOOL, get_auto_pause, set_auto_pause)
WORKOUT_ADAPTER(auto_detect, GUI_SYSVAL_KEY_WORKOUT_AUTO_DETECT_ENABLED,
                GUI_SYSVAL_TYPE_BOOL, get_auto_detect, set_auto_detect)
WORKOUT_ADAPTER(candidate, GUI_SYSVAL_KEY_WORKOUT_AUTO_DETECT_MODE,
                GUI_SYSVAL_TYPE_STR, get_candidate, NULL)

static int gui_port_sysval_workout_init(void)
{
    gui_sysval_adapter_t *const adapters[] =
    {
        &state_adapter,
        &mode_adapter,
        &duration_adapter,
        &pause_duration_adapter,
        &steps_adapter,
        &distance_adapter,
        &calories_adapter,
        &hr_average_adapter,
        &hr_min_adapter,
        &hr_max_adapter,
        &auto_pause_adapter,
        &auto_detect_adapter,
        &candidate_adapter,
    };
    return gui_port_sysval_register_adapters(
               adapters, sizeof(adapters) / sizeof(adapters[0]));
}

GUI_INIT_DEVICE_EXPORT(gui_port_sysval_workout_init);
