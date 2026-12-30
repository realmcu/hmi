/*
 * App-to-HoneyGUI sysval bridge.
 *
 * App modules stay independent of HoneyGUI. This port subscribes to their
 * events and republishes values on the GUI-thread-safe sysval bus.
 */

#include "app_ui_sysval.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_setting.h"
#if __has_include("app_health.h")
#include "app_health.h"
#define SYSVAL_HAVE_HEALTH 1
#else
#define SYSVAL_HAVE_HEALTH 0
#endif
#include "app_log.h"
#if __has_include("app_media.h")
#include "app_media.h"
#define SYSVAL_HAVE_MEDIA 1
#else
#define SYSVAL_HAVE_MEDIA 0
#endif
#if __has_include("app_phone.h")
#include "app_phone.h"
#define SYSVAL_HAVE_PHONE 1
#else
#define SYSVAL_HAVE_PHONE 0
#endif
#if __has_include("app_power.h")
#include "app_power.h"
#define SYSVAL_HAVE_POWER 1
#else
#define SYSVAL_HAVE_POWER 0
#endif
#if __has_include("app_ble_ctrl.h")
#include "app_ble_ctrl.h"
#define SYSVAL_HAVE_BLE 1
#else
#define SYSVAL_HAVE_BLE 0
#endif
#include "gui_sysval.h"
#include "gui_sysval_keys.h"
#include "gui_port_sysval_workout.h"

#include <zephyr/sys/printk.h>
#include <os_sched.h>
#include <os_sync.h>

static bool s_connected;
static bool s_connected_valid;

APP_LOG_MODULE_REGISTER(app_ui_sysval);

static void publish_int(const char *key, int32_t value)
{
    gui_sysval_value_t v = gui_sysval_value_int(value);
    (void)gui_sysval_publish(key, &v);
}

static void publish_bool(const char *key, bool value)
{
    gui_sysval_value_t v = gui_sysval_value_bool(value);
    (void)gui_sysval_publish(key, &v);
}

static void publish_str(const char *key, const char *value)
{
    gui_sysval_value_t v = gui_sysval_value_str(value);
    (void)gui_sysval_publish(key, &v);
}

static const char *media_state_name(void)
{
#if SYSVAL_HAVE_MEDIA
    if (!app_media_connected())
    {
        return GUI_SYSVAL_MEDIA_STATE_UNAVAILABLE;
    }
    switch (app_media_state())
    {
    case APP_MEDIA_STATE_PLAYING: return GUI_SYSVAL_MEDIA_STATE_PLAYING;
    case APP_MEDIA_STATE_PAUSED:  return GUI_SYSVAL_MEDIA_STATE_PAUSED;
    default:                      return GUI_SYSVAL_MEDIA_STATE_STOPPED;
    }
#else
    return GUI_SYSVAL_MEDIA_STATE_UNAVAILABLE;
#endif
}

static const char *phone_state_name(void)
{
#if SYSVAL_HAVE_PHONE
    switch (app_phone_state())
    {
    case APP_PHONE_STATE_INCOMING: return GUI_SYSVAL_PHONE_STATE_INCOMING;
    case APP_PHONE_STATE_OUTGOING: return GUI_SYSVAL_PHONE_STATE_OUTGOING;
    case APP_PHONE_STATE_ACTIVE:   return GUI_SYSVAL_PHONE_STATE_ACTIVE;
    case APP_PHONE_STATE_IDLE:     return GUI_SYSVAL_PHONE_STATE_IDLE;
    default:                       return GUI_SYSVAL_PHONE_STATE_UNAVAILABLE;
    }
#else
    return GUI_SYSVAL_PHONE_STATE_UNAVAILABLE;
#endif
}

static const char *phone_route_name(void)
{
#if SYSVAL_HAVE_PHONE
    if (app_phone_state() == APP_PHONE_STATE_DISCONNECTED)
    {
        return GUI_SYSVAL_PHONE_ROUTE_UNAVAILABLE;
    }
    return app_phone_get_watch_audio() ? GUI_SYSVAL_PHONE_ROUTE_DEVICE :
                                         GUI_SYSVAL_PHONE_ROUTE_PHONE;
#else
    return GUI_SYSVAL_PHONE_ROUTE_UNAVAILABLE;
#endif
}

static void publish_media_state(void)
{
#if SYSVAL_HAVE_MEDIA
    publish_str(GUI_SYSVAL_KEY_MEDIA_MUSIC_STATE, media_state_name());
#endif
}

static void publish_media_metadata(void)
{
#if SYSVAL_HAVE_MEDIA
    publish_str(GUI_SYSVAL_KEY_MEDIA_MUSIC_TITLE, app_media_track_title());
    publish_str(GUI_SYSVAL_KEY_MEDIA_MUSIC_ARTIST, app_media_track_artist());
#endif
}

static void publish_phone_state(void)
{
#if SYSVAL_HAVE_PHONE
    publish_str(GUI_SYSVAL_KEY_PHONE_STATE, phone_state_name());
#endif
}

static void publish_phone_number(void)
{
#if SYSVAL_HAVE_PHONE
    char number[GUI_SYSVAL_STR_MAX];
    app_phone_peer_number(number, sizeof(number));
    publish_str(GUI_SYSVAL_KEY_PHONE_NUMBER, number);
#endif
}

static void publish_phone_flags(void)
{
#if SYSVAL_HAVE_PHONE
    publish_bool(GUI_SYSVAL_KEY_AUDIO_MUTED, app_phone_get_muted());
    publish_str(GUI_SYSVAL_KEY_PHONE_AUDIO_ROUTE, phone_route_name());
#endif
}

static void publish_health_today(void)
{
#if SYSVAL_HAVE_HEALTH
    /* Totals that are not established yet read as an error, not as zero. */
    if (!app_health_get_today_age(NULL))
    {
        return;
    }

    health_daily_rollup_t today;
    app_health_get_today(&today);

    int32_t kcal = (int32_t)((today.calories_dkcal + 5u) / 10u);
    publish_int(GUI_SYSVAL_KEY_HEALTH_PEDOMETER_STEPS, (int32_t)today.steps);
    publish_int(GUI_SYSVAL_KEY_HEALTH_PEDOMETER_DISTANCE,
                (int32_t)today.distance_m);
    publish_int(GUI_SYSVAL_KEY_HEALTH_PEDOMETER_CALORIES, kcal);
#endif
}

static void publish_sleep(void)
{
#if SYSVAL_HAVE_HEALTH
    static bool s_shown;
    health_night_t night;
    const bool have = app_health_sleep_today(&night) == 0 &&
                      (night.state == APP_HEALTH_NIGHT_COMPLETE ||
                       night.state == APP_HEALTH_NIGHT_GAP);
    /* Subscribers keep the last value, so an older night is zeroed out. */
    if (have || s_shown)
    {
        publish_int(GUI_SYSVAL_KEY_HEALTH_SLEEP_DEEP,
                    have ? (int32_t)night.deep_min : 0);
        publish_int(GUI_SYSVAL_KEY_HEALTH_SLEEP_LIGHT,
                    have ? (int32_t)night.light_min : 0);
    }
    s_shown = have;
    publish_bool(GUI_SYSVAL_KEY_HEALTH_SLEEP_SUMMARY_COMPLETE,
                 have && night.state == APP_HEALTH_NIGHT_COMPLETE);
#endif
}

static void publish_health_state(void)
{
#if SYSVAL_HAVE_HEALTH
    uint8_t bpm = 0;
    if (app_health_get_heart_rate(&bpm, NULL))
    {
        publish_int(GUI_SYSVAL_KEY_HEALTH_HEART_RATE, bpm);
    }
    bool wearing = false;
    if (app_health_get_wearing(&wearing))
    {
        publish_bool(GUI_SYSVAL_KEY_HEALTH_WEARING, wearing);
    }
    publish_int(GUI_SYSVAL_KEY_HEALTH_HEART_RATE_STATUS,
                (int32_t)app_health_get_heart_rate_status());
    publish_int(GUI_SYSVAL_KEY_HEALTH_SPO2_STATUS,
                (int32_t)app_health_get_spo2_status());
    uint8_t spo2 = 0u;
    if (app_health_get_spo2(&spo2, NULL, NULL, NULL))
    {
        publish_int(GUI_SYSVAL_KEY_HEALTH_SPO2, spo2);
    }
    publish_int(GUI_SYSVAL_KEY_SENSOR_PPG_STATE,
                (int32_t)app_health_get_ppg_state());
    publish_int(GUI_SYSVAL_KEY_SENSOR_ACCELEROMETER_STATE,
                (int32_t)app_health_get_accel_state());
    publish_bool(GUI_SYSVAL_KEY_SYSTEM_TIME_SYNCED, app_health_time_synced());
#endif
}

static void publish_workout(uint8_t changes)
{
    if ((changes & APP_WORKOUT_CHANGE_SETTINGS) != 0u)
    {
        publish_bool(GUI_SYSVAL_KEY_WORKOUT_AUTO_PAUSE_ENABLED,
                     app_workout_auto_pause_enabled());
        publish_bool(GUI_SYSVAL_KEY_WORKOUT_AUTO_DETECT_ENABLED,
                     app_workout_auto_detect_enabled());
    }
    if ((changes & APP_WORKOUT_CHANGE_CANDIDATE) != 0u)
    {
        publish_str(GUI_SYSVAL_KEY_WORKOUT_AUTO_DETECT_MODE,
                    gui_port_sysval_workout_mode_name(
                        (uint8_t)app_workout_candidate()));
    }
    if ((changes & (APP_WORKOUT_CHANGE_STATE |
                    APP_WORKOUT_CHANGE_METRICS)) == 0u)
    {
        return;
    }

    app_workout_snapshot_t snap;
    app_workout_get(&snap);
    if ((changes & APP_WORKOUT_CHANGE_STATE) != 0u)
    {
        publish_str(GUI_SYSVAL_KEY_WORKOUT_STATE,
                    gui_port_sysval_workout_state_name(snap.state));
    }
    if (snap.state == APP_WORKOUT_IDLE)
    {
        return;
    }
    publish_str(GUI_SYSVAL_KEY_WORKOUT_MODE,
                gui_port_sysval_workout_mode_name(snap.mode));
    publish_int(GUI_SYSVAL_KEY_WORKOUT_DURATION, (int32_t)snap.active_s);
    publish_int(GUI_SYSVAL_KEY_WORKOUT_PAUSE_DURATION, (int32_t)snap.paused_s);
    if (snap.motion_valid)
    {
        publish_int(GUI_SYSVAL_KEY_WORKOUT_STEPS, (int32_t)snap.steps);
        publish_int(GUI_SYSVAL_KEY_WORKOUT_DISTANCE, (int32_t)snap.distance_m);
        publish_int(GUI_SYSVAL_KEY_WORKOUT_CALORIES,
                    (int32_t)((snap.calories_dkcal + 5u) / 10u));
    }
    if (snap.hr_avg != 0u)
    {
        publish_int(GUI_SYSVAL_KEY_WORKOUT_HEART_RATE_AVERAGE, snap.hr_avg);
        publish_int(GUI_SYSVAL_KEY_WORKOUT_HEART_RATE_MIN, snap.hr_min);
        publish_int(GUI_SYSVAL_KEY_WORKOUT_HEART_RATE_MAX, snap.hr_max);
    }
}

static void on_workout_updated(app_event_id_t id, const void *payload,
                               size_t len, void *user)
{
    (void)id; (void)user;
    if (payload != NULL && len == sizeof(uint8_t))
    {
        publish_workout(*(const uint8_t *)payload);
    }
}

static void publish_setting_state(void)
{
    app_setting_display_format_t format;
    app_setting_get_display_format(&format);
    publish_int(GUI_SYSVAL_KEY_SYSTEM_TIME_FORMAT,
                format.hour_format == APP_SETTING_HOUR_FORMAT_12H ? 12 : 24);
    publish_str(GUI_SYSVAL_KEY_SYSTEM_LANGUAGE,
                app_setting_language_tag(app_setting_get_language()));
    app_ui_sysval_publish_user_settings();
}

static void publish_goal_state(void)
{
    app_setting_goal_t goal;
    app_setting_get_goal(&goal);
    publish_int(GUI_SYSVAL_KEY_HEALTH_PEDOMETER_STEP_TARGET,
                (int32_t)goal.steps);
    publish_int(GUI_SYSVAL_KEY_HEALTH_PEDOMETER_CALORIE_TARGET,
                (int32_t)goal.calories);
    publish_int(GUI_SYSVAL_KEY_HEALTH_SLEEP_TARGET,
                (int32_t)goal.sleep_minutes);
}

static void on_setting_changed(app_event_id_t id, const void *payload,
                               size_t len, void *user)
{
    (void)id;
    (void)user;
    if (payload == NULL || len != sizeof(uint8_t))
    {
        return;
    }

    const uint8_t setting_id = *(const uint8_t *)payload;
    if (setting_id == APP_SETTING_ID_LANGUAGE ||
        setting_id == APP_SETTING_ID_DISPLAY_FORMAT ||
        setting_id == APP_SETTING_ID_USER_PROFILE ||
        setting_id == APP_SETTING_ID_BRIGHTNESS ||
        setting_id == APP_SETTING_ID_SCREEN_TIMEOUT)
    {
        publish_setting_state();
    }
    else if (setting_id == APP_SETTING_ID_GOAL)
    {
        publish_goal_state();
    }
}

static void on_bind_confirm_request(app_event_id_t id, const void *payload,
                                    size_t len, void *user)
{
    (void)id;
    (void)user;
    /* payload: 1 = super bind (privileged replace), 0 = normal bind. */
    const uint8_t is_super =
        (payload != NULL && len == sizeof(uint8_t)) ? *(const uint8_t *)payload : 0u;
    publish_str("system/bind_request", is_super != 0u ? "2" : "1");
}

static void on_bind_confirm_cleared(app_event_id_t id, const void *payload,
                                    size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;
    publish_str("system/bind_request", "");
}

static void on_power_level(app_event_id_t id, const void *payload,
                           size_t len, void *user)
{
    (void)id; (void)user;
    if (payload == NULL || len != sizeof(uint8_t))
    {
        return;
    }
    publish_int(GUI_SYSVAL_KEY_POWER_BATTERY_LEVEL, *(const uint8_t *)payload);
}

static void on_power_charging(app_event_id_t id, const void *payload,
                              size_t len, void *user)
{
    (void)id; (void)user;
    if (payload == NULL || len != sizeof(uint8_t))
    {
        return;
    }
    publish_bool(GUI_SYSVAL_KEY_POWER_BATTERY_CHARGING,
                 *(const uint8_t *)payload != 0u);
}

static void on_health_updated(app_event_id_t id, const void *payload,
                              size_t len, void *user)
{
    (void)id; (void)payload; (void)len; (void)user;
    publish_health_today();
}

static void on_health_sleep_updated(app_event_id_t id, const void *payload,
                                    size_t len, void *user)
{
    (void)id; (void)payload; (void)len; (void)user;
    publish_sleep();
}

static void on_health_hr_updated(app_event_id_t id, const void *payload,
                                 size_t len, void *user)
{
    (void)id; (void)payload; (void)len; (void)user;
    publish_health_state();
}

static void on_health_spo2_updated(app_event_id_t id, const void *payload,
                                   size_t len, void *user)
{
    (void)id; (void)payload; (void)len; (void)user;
    publish_health_state();
}

static void on_media_state(app_event_id_t id, const void *payload,
                           size_t len, void *user)
{
    (void)id; (void)payload; (void)len; (void)user;
    publish_media_state();
    printk("[sysval] media=%s\n", media_state_name());
}

static void on_media_metadata(app_event_id_t id, const void *payload,
                              size_t len, void *user)
{
    (void)id; (void)payload; (void)len; (void)user;
    publish_media_metadata();
}

static void on_media_volume(app_event_id_t id, const void *payload,
                            size_t len, void *user)
{
    (void)id; (void)user;
    if (payload != NULL && len == sizeof(uint8_t))
    {
        uint8_t volume = *(const uint8_t *)payload;
        publish_int(GUI_SYSVAL_KEY_MEDIA_MUSIC_VOLUME, volume);
        printk("[sysval] media volume=%u%%\n", (unsigned)volume);
    }
}

static void on_phone_state(app_event_id_t id, const void *payload,
                           size_t len, void *user)
{
    (void)id; (void)payload; (void)len; (void)user;
    publish_phone_state();
    publish_phone_number();
    publish_phone_flags();
    printk("[sysval] phone=%s\n", phone_state_name());
}

static void on_phone_number(app_event_id_t id, const void *payload,
                            size_t len, void *user)
{
    (void)id; (void)payload; (void)len; (void)user;
    publish_phone_number();
    char number[GUI_SYSVAL_STR_MAX];
#if SYSVAL_HAVE_PHONE
    app_phone_peer_number(number, sizeof(number));
#else
    number[0] = '\0';
#endif
    printk("[sysval] number=%s\n", number);
}

static void on_phone_muted(app_event_id_t id, const void *payload,
                           size_t len, void *user)
{
    (void)id; (void)user;
    if (payload != NULL && len == sizeof(bool))
    {
        bool muted = *(const bool *)payload;
        publish_bool(GUI_SYSVAL_KEY_AUDIO_MUTED, muted);
        printk("[sysval] muted=%u\n", muted ? 1u : 0u);
    }
}

static void on_phone_route(app_event_id_t id, const void *payload,
                           size_t len, void *user)
{
    (void)id; (void)payload; (void)len; (void)user;
    publish_str(GUI_SYSVAL_KEY_PHONE_AUDIO_ROUTE, phone_route_name());
    printk("[sysval] route=%s\n", phone_route_name());
}

static void set_connected(bool connected)
{
    uint32_t key = os_lock();
    s_connected = connected;
    s_connected_valid = true;
    os_unlock(key);
    publish_bool(GUI_SYSVAL_KEY_CONNECTIVITY_BLUETOOTH_CONNECTED, connected);
}

static void on_ble_connected(app_event_id_t id, const void *payload,
                             size_t len, void *user)
{
    (void)id; (void)payload; (void)len; (void)user;
    set_connected(true);
}

static void on_ble_disconnected(app_event_id_t id, const void *payload,
                                size_t len, void *user)
{
    (void)id; (void)payload; (void)len; (void)user;
    set_connected(false);
}

static void on_health_sync_status(app_event_id_t id, const void *payload,
                                  size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;
    app_ui_sysval_publish_health_sync();
}

bool app_ui_sysval_get_battery(uint8_t *percent)
{
#if SYSVAL_HAVE_POWER
    return app_power_get_battery(percent);
#else
    (void)percent;
    return false;
#endif
}

bool app_ui_sysval_get_charging(bool *charging)
{
#if SYSVAL_HAVE_POWER
    return app_power_get_charging(charging);
#else
    (void)charging;
    return false;
#endif
}

bool app_ui_sysval_get_connected(bool *connected)
{
    if (connected == NULL) { return false; }

    uint32_t key = os_lock();
    bool valid = s_connected_valid;
    *connected = s_connected;
    os_unlock(key);
    return valid;
}

void app_ui_sysval_publish_all(void)
{
    uint8_t battery;
    bool charging;
    bool connected;

#if SYSVAL_HAVE_POWER
    if (app_power_get_battery(&battery))
    {
        publish_int(GUI_SYSVAL_KEY_POWER_BATTERY_LEVEL, battery);
    }
    if (app_power_get_charging(&charging))
    {
        publish_bool(GUI_SYSVAL_KEY_POWER_BATTERY_CHARGING, charging);
    }
#else
    (void)battery;
    (void)charging;
#endif
    if (app_ui_sysval_get_connected(&connected))
    {
        publish_bool(GUI_SYSVAL_KEY_CONNECTIVITY_BLUETOOTH_CONNECTED, connected);
    }
#if SYSVAL_HAVE_HEALTH
    publish_health_today();
#endif
    publish_health_state();
    publish_sleep();
    app_ui_sysval_publish_health_sync();
    publish_setting_state();
    publish_goal_state();
    publish_media_state();
#if SYSVAL_HAVE_MEDIA
    publish_int(GUI_SYSVAL_KEY_MEDIA_MUSIC_VOLUME, app_media_volume_get());
#endif
    publish_media_metadata();
    publish_phone_state();
    publish_phone_number();
    publish_phone_flags();
    publish_workout(APP_WORKOUT_CHANGE_STATE | APP_WORKOUT_CHANGE_CANDIDATE |
                    APP_WORKOUT_CHANGE_SETTINGS);
}

static int app_ui_sysval_init(void)
{
    if (app_event_subscribe(EVT_POWER_LEVEL, on_power_level, NULL) != 0 ||
        app_event_subscribe(EVT_POWER_CHARGING, on_power_charging, NULL) != 0 ||
        app_event_subscribe(EVT_HEALTH_STEPS_UPDATED, on_health_updated, NULL) != 0 ||
        app_event_subscribe(EVT_HEALTH_HR_UPDATED, on_health_hr_updated, NULL) != 0 ||
        app_event_subscribe(EVT_HEALTH_SPO2_UPDATED, on_health_spo2_updated, NULL) != 0 ||
        app_event_subscribe(EVT_HEALTH_SLEEP_UPDATED, on_health_sleep_updated, NULL) != 0 ||
        app_event_subscribe(EVT_HEALTH_SYNC_STATUS, on_health_sync_status, NULL) != 0 ||
        app_event_subscribe(EVT_SETTING_CHANGED, on_setting_changed, NULL) != 0 ||
        app_event_subscribe(EVT_BIND_CONFIRM_REQUEST, on_bind_confirm_request, NULL) != 0 ||
        app_event_subscribe(EVT_BIND_CONFIRM_CLEARED, on_bind_confirm_cleared, NULL) != 0 ||
        app_event_subscribe(EVT_BLE_CONNECTED, on_ble_connected, NULL) != 0 ||
        app_event_subscribe(EVT_BLE_DISCONNECTED, on_ble_disconnected, NULL) != 0 ||
        app_event_subscribe(EVT_MEDIA_STATE_CHANGED, on_media_state, NULL) != 0 ||
        app_event_subscribe(EVT_MEDIA_METADATA, on_media_metadata, NULL) != 0 ||
        app_event_subscribe(EVT_MEDIA_VOLUME_CHANGED, on_media_volume, NULL) != 0 ||
        app_event_subscribe(EVT_PHONE_STATE_CHANGED, on_phone_state, NULL) != 0 ||
        app_event_subscribe(EVT_PHONE_NUMBER_CHANGED, on_phone_number, NULL) != 0 ||
        app_event_subscribe(EVT_PHONE_MUTED_CHANGED, on_phone_muted, NULL) != 0 ||
        app_event_subscribe(EVT_PHONE_ROUTE_CHANGED, on_phone_route, NULL) != 0 ||
        app_event_subscribe(EVT_WORKOUT_UPDATED, on_workout_updated, NULL) != 0)
    {
        APP_LOGE("sysval bridge subscription failed");
        return -1;
    }

#if SYSVAL_HAVE_BLE
    set_connected(app_ble_ctrl_is_connected());
#endif
    uint8_t battery;
    bool charging;
#if SYSVAL_HAVE_POWER
    if (app_power_get_battery(&battery))
    {
        publish_int(GUI_SYSVAL_KEY_POWER_BATTERY_LEVEL, battery);
    }
    if (app_power_get_charging(&charging))
    {
        publish_bool(GUI_SYSVAL_KEY_POWER_BATTERY_CHARGING, charging);
    }
#else
    (void)battery;
    (void)charging;
#endif
    app_ui_sysval_publish_all();
    APP_LOGI("sysval bridge ready");
    return 0;
}

const app_module_t app_ui_sysval_module =
{
    .name = "ui_sysval",
    .init = app_ui_sysval_init,
};

APP_MODULE_REGISTER(app_ui_sysval_module, 150);
