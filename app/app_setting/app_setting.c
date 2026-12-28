/*
 * Persistent user settings shared by the protocol and UI layers.
 */

#include "app_setting.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"
#include "flashdb_registry.h"

#include "posix.h"
#include "posix_port.h"
#include "ioctls/posix_ioctl_rtc.h"

#include <flashdb.h>
#include <os_sync.h>
#include <string.h>
#include <time.h>

#define SETTING_KV_LANGUAGE        "setting.language"
#define SETTING_KV_DISPLAY_FORMAT  "setting.display_format"
#define SETTING_KV_POWER_SAVE      "setting.power_save"
#define SETTING_KV_BRIGHTNESS      "setting.brightness"
#define SETTING_KV_SCREEN_TIMEOUT  "setting.screen_timeout"
#define SETTING_KV_USER_PROFILE    "setting.user_profile"
#define SETTING_KV_PROFILE_REV     "setting.profile_rev"
#define SETTING_KV_GOAL            "setting.goal"
#define SETTING_KV_HANDEDNESS      "setting.handedness"
#define SETTING_KV_FEMALE_HEALTH   "setting.female_health"
#define SETTING_KV_HEALTH_DISPLAY  "setting.health_display"
#define SETTING_KV_HEALTH_MONITOR  "setting.health_monitor"
#define SETTING_KV_HEALTH_ALERT    "setting.health_alert"
#define SETTING_KV_HEALTH_UNIT     "setting.health_unit"
#define SETTING_KV_INTERVAL        "setting.interval_reminder"
#define SETTING_KV_NOTIFY_SWITCH   "setting.notify_switch"
#define SETTING_KV_WEATHER         "setting.weather"

#define GOAL_DEFAULT_STEPS         10000u
#define GOAL_DEFAULT_CALORIES      500u
#define GOAL_DEFAULT_SLEEP_MINUTES 480u
#define GOAL_DEFAULT_DISTANCE_M    8000u
#define GOAL_DEFAULT_ACTIVE_MIN    30u

#define PROFILE_DEFAULT_HEIGHT_MM  1700u
#define PROFILE_DEFAULT_WEIGHT_HG  650u
#define PROFILE_DEFAULT_AGE        30u

APP_LOG_MODULE_REGISTER(app_setting);

static const uint8_t s_supported_languages[] =
{
    APP_SETTING_LANGUAGE_ENGLISH,
    APP_SETTING_LANGUAGE_SIMPLIFIED_CHINESE,
    APP_SETTING_LANGUAGE_TRADITIONAL_CHINESE,
    APP_SETTING_LANGUAGE_GERMAN,
};

enum
{
    HEALTH_MONITOR_INDEX_HR = 0,
    HEALTH_MONITOR_INDEX_HRV,
    HEALTH_MONITOR_INDEX_BP,
    HEALTH_MONITOR_INDEX_GLUCOSE,
    HEALTH_MONITOR_INDEX_SPO2,
    HEALTH_MONITOR_INDEX_STRESS,
    HEALTH_MONITOR_INDEX_TEMP,
    HEALTH_MONITOR_INDEX_HEAT,
};

static const uint8_t s_health_monitor_keys[APP_SETTING_HEALTH_MONITOR_COUNT] =
{
    APP_SETTING_ID_HEALTH_HR_AUTO,
    APP_SETTING_ID_HEALTH_HRV_AUTO,
    APP_SETTING_ID_HEALTH_BP_AUTO,
    APP_SETTING_ID_HEALTH_GLUCOSE_AUTO,
    APP_SETTING_ID_HEALTH_SPO2_AUTO,
    APP_SETTING_ID_HEALTH_STRESS_AUTO,
    APP_SETTING_ID_HEALTH_TEMP_AUTO,
    APP_SETTING_ID_HEALTH_HEAT_AUTO,
};

static const uint8_t s_health_alert_keys[APP_SETTING_HEALTH_ALERT_COUNT] =
{
    APP_SETTING_ID_HEALTH_HR_ALERT,
    APP_SETTING_ID_HEALTH_HRV_ALERT,
    APP_SETTING_ID_HEALTH_BP_ALERT,
    APP_SETTING_ID_HEALTH_GLUCOSE_ALERT,
    APP_SETTING_ID_HEALTH_SPO2_ALERT,
    APP_SETTING_ID_HEALTH_STRESS_ALERT,
    APP_SETTING_ID_HEALTH_TEMP_ALERT,
};

static const uint8_t s_health_unit_keys[APP_SETTING_HEALTH_UNIT_COUNT] =
{
    APP_SETTING_ID_HEALTH_BP_UNIT,
    APP_SETTING_ID_HEALTH_GLUCOSE_UNIT,
    APP_SETTING_ID_HEALTH_TEMP_UNIT,
};

static bool s_loaded;
static uint8_t s_language = APP_SETTING_DEFAULT_LANGUAGE;
static app_setting_display_format_t s_display_format =
{
    .hour_format = APP_SETTING_DEFAULT_HOUR_FORMAT,
    .date_format = APP_SETTING_DATE_FORMAT_MM_DD,
    .distance_unit = APP_SETTING_DISTANCE_METRIC,
    .weight_unit = APP_SETTING_WEIGHT_KG,
};

static uint8_t s_power_save;
static uint8_t s_brightness = APP_SETTING_BRIGHTNESS_DEFAULT;
static uint8_t s_screen_timeout = APP_SETTING_SCREEN_TIMEOUT_DEFAULT_S;
static uint8_t s_user_profile[APP_SETTING_USER_PROFILE_LEN];
static uint16_t s_profile_rev; /* 0 while no profile is stored */
static posix_fd_t s_rtc_fd = POSIX_FD_NULL;
static app_setting_goal_t s_goal =
{
    .steps = GOAL_DEFAULT_STEPS,
    .calories = GOAL_DEFAULT_CALORIES,
    .sleep_minutes = GOAL_DEFAULT_SLEEP_MINUTES,
    .distance_m = GOAL_DEFAULT_DISTANCE_M,
    .active_minutes = GOAL_DEFAULT_ACTIVE_MIN,
};
static uint8_t s_handedness;
static uint8_t s_female_health[APP_SETTING_FEMALE_HEALTH_LEN];
static uint8_t s_health_display[APP_SETTING_HEALTH_DISPLAY_LEN] =
{
    0x00u, 0x00u, 0x00u, 0x2Eu,
};
static uint8_t s_interval[APP_SETTING_INTERVAL_MAX_TYPE]
                         [APP_SETTING_INTERVAL_LEN];
static uint8_t s_health_monitor[APP_SETTING_HEALTH_MONITOR_COUNT]
                              [APP_SETTING_HEALTH_MONITOR_LEN] =
{
    /* Preserve the existing HR/SpO2 auto-spot defaults: enabled, all day,
     * every 5 minutes. The other domains stay disabled by default. */
    [HEALTH_MONITOR_INDEX_HR]   = { 1u, 0u, 0u, 0u, 0u, 0x00u, 0x05u },
    [HEALTH_MONITOR_INDEX_SPO2] = { 1u, 0u, 0u, 0u, 0u, 0x00u, 0x05u },
};
static uint8_t s_health_alert[APP_SETTING_HEALTH_ALERT_COUNT]
                            [APP_SETTING_HEALTH_ALERT_LEN];
static uint8_t s_health_unit[APP_SETTING_HEALTH_UNIT_COUNT];
static uint8_t s_notify_switch[APP_SETTING_NOTIFY_SWITCH_LEN];
static uint8_t s_weather[APP_SETTING_WEATHER_MAX_LEN];
static size_t s_weather_len;

static bool blob_get(const char *key, void *out, size_t len)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (kvdb == NULL || out == NULL || len == 0u)
    {
        return false;
    }

    struct fdb_blob blob;
    return fdb_kv_get_blob(kvdb, key,
                           fdb_blob_make(&blob, out, len)) == len;
}

static bool blob_set(const char *key, const void *value, size_t len)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (kvdb == NULL || value == NULL || len == 0u)
    {
        return false;
    }

    struct fdb_blob blob;
    const fdb_err_t err = fdb_kv_set_blob(
        kvdb, key, fdb_blob_make(&blob, (void *)value, len));
    if (err != FDB_NO_ERR)
    {
        APP_LOGE("setting save failed err=%d", (int)err);
        return false;
    }
    return true;
}

static size_t blob_get_var(const char *key, void *out, size_t max_len)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (kvdb == NULL || out == NULL || max_len == 0u)
    {
        return 0u;
    }

    struct fdb_blob blob;
    return fdb_kv_get_blob(kvdb, key, fdb_blob_make(&blob, out, max_len));
}

static bool blob_del(const char *key)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (kvdb == NULL)
    {
        return false;
    }
    return fdb_kv_del(kvdb, key) == FDB_NO_ERR;
}

static uint16_t get_be16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void put_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static int health_key_index(const uint8_t *keys, size_t count, uint8_t key)
{
    for (size_t i = 0u; i < count; ++i)
    {
        if (keys[i] == key)
        {
            return (int)i;
        }
    }
    return -1;
}

static void health_monitor_from_raw(
    const uint8_t raw[APP_SETTING_HEALTH_MONITOR_LEN],
    app_setting_health_monitor_t *out)
{
    out->enabled = raw[0];
    out->start_hour = raw[1];
    out->start_minute = raw[2];
    out->end_hour = raw[3];
    out->end_minute = raw[4];
    out->interval_minutes = get_be16(&raw[5]);
}

static void health_monitor_to_raw(
    const app_setting_health_monitor_t *in,
    uint8_t raw[APP_SETTING_HEALTH_MONITOR_LEN])
{
    raw[0] = in->enabled;
    raw[1] = in->start_hour;
    raw[2] = in->start_minute;
    raw[3] = in->end_hour;
    raw[4] = in->end_minute;
    put_be16(&raw[5], in->interval_minutes);
}

static void health_alert_from_raw(
    const uint8_t raw[APP_SETTING_HEALTH_ALERT_LEN],
    app_setting_health_alert_t *out)
{
    out->high_enabled = raw[0];
    out->high_threshold = get_be16(&raw[1]);
    out->low_enabled = raw[3];
    out->low_threshold = get_be16(&raw[4]);
    out->start_hour = raw[6];
    out->start_minute = raw[7];
    out->end_hour = raw[8];
    out->end_minute = raw[9];
}

static void health_alert_to_raw(
    const app_setting_health_alert_t *in,
    uint8_t raw[APP_SETTING_HEALTH_ALERT_LEN])
{
    raw[0] = in->high_enabled;
    put_be16(&raw[1], in->high_threshold);
    raw[3] = in->low_enabled;
    put_be16(&raw[4], in->low_threshold);
    raw[6] = in->start_hour;
    raw[7] = in->start_minute;
    raw[8] = in->end_hour;
    raw[9] = in->end_minute;
}

static bool health_alert_threshold_valid(uint8_t key, uint8_t enabled,
                                         uint16_t threshold)
{
    if (enabled > 1u)
    {
        return false;
    }
    if (enabled == 0u)
    {
        return true;
    }
    if (threshold == 0u)
    {
        return false;
    }
    switch (key)
    {
    case APP_SETTING_ID_HEALTH_HR_ALERT:
        return threshold <= 255u;
    case APP_SETTING_ID_HEALTH_SPO2_ALERT:
    case APP_SETTING_ID_HEALTH_STRESS_ALERT:
        return threshold <= 100u;
    default:
        return true;
    }
}

static bool date_valid(uint16_t year, uint8_t month, uint8_t day)
{
    static const uint8_t days_in_month[12] =
    {
        31u, 28u, 31u, 30u, 31u, 30u, 31u, 31u, 30u, 31u, 30u, 31u,
    };
    if (year < 1900u || year > 2100u || month < 1u || month > 12u ||
        day < 1u)
    {
        return false;
    }
    uint8_t max_day = days_in_month[month - 1u];
    if (month == 2u &&
        ((year % 4u == 0u && year % 100u != 0u) || year % 400u == 0u))
    {
        max_day = 29u;
    }
    return day <= max_day;
}

static void goal_from_raw(const uint8_t raw[APP_SETTING_GOAL_LEN],
                          app_setting_goal_t *out)
{
    out->steps = get_be32(&raw[0]);
    out->calories = get_be16(&raw[4]);
    out->sleep_minutes = get_be16(&raw[6]);
    out->distance_m = get_be32(&raw[8]);
    out->active_minutes = get_be16(&raw[12]);
}

static void goal_to_raw(const app_setting_goal_t *goal,
                        uint8_t raw[APP_SETTING_GOAL_LEN])
{
    put_be32(&raw[0], goal->steps);
    put_be16(&raw[4], goal->calories);
    put_be16(&raw[6], goal->sleep_minutes);
    put_be32(&raw[8], goal->distance_m);
    put_be16(&raw[12], goal->active_minutes);
}

static bool display_format_raw_valid(const uint8_t raw[4])
{
    return raw[0] <= APP_SETTING_HOUR_FORMAT_12H &&
           raw[1] <= APP_SETTING_DATE_FORMAT_DD_MM &&
           raw[2] <= APP_SETTING_DISTANCE_IMPERIAL &&
           raw[3] <= APP_SETTING_WEIGHT_LB;
}

static void display_format_from_raw(const uint8_t raw[4],
                                    app_setting_display_format_t *out)
{
    out->hour_format = raw[0];
    out->date_format = raw[1];
    out->distance_unit = raw[2];
    out->weight_unit = raw[3];
}

static void display_format_to_raw(const app_setting_display_format_t *format,
                                  uint8_t raw[4])
{
    raw[0] = format->hour_format;
    raw[1] = format->date_format;
    raw[2] = format->distance_unit;
    raw[3] = format->weight_unit;
}

bool app_setting_language_supported(uint8_t language)
{
    const size_t count = sizeof(s_supported_languages) /
                         sizeof(s_supported_languages[0]);
    for (size_t i = 0u; i < count; ++i)
    {
        if (s_supported_languages[i] == language)
        {
            return true;
        }
    }
    return false;
}

const char *app_setting_language_tag(uint8_t language)
{
    switch (language)
    {
    case APP_SETTING_LANGUAGE_SIMPLIFIED_CHINESE:
        return "zh-CN";
    case APP_SETTING_LANGUAGE_TRADITIONAL_CHINESE:
        return "zh-TW";
    case APP_SETTING_LANGUAGE_GERMAN:
        return "de-DE";
    case APP_SETTING_LANGUAGE_ENGLISH:
    default:
        return "en-US";
    }
}

const uint8_t *app_setting_supported_languages(size_t *count)
{
    if (count != NULL)
    {
        *count = sizeof(s_supported_languages) /
                 sizeof(s_supported_languages[0]);
    }
    return s_supported_languages;
}

static void user_profile_store(const uint8_t in[APP_SETTING_USER_PROFILE_LEN],
                               uint16_t revision)
{
    const uint32_t lock = os_lock();
    memcpy(s_user_profile, in, sizeof(s_user_profile));
    s_profile_rev = revision;
    os_unlock(lock);
}

static void setting_load(void)
{
    if (s_loaded)
    {
        return;
    }

    uint8_t language = APP_SETTING_DEFAULT_LANGUAGE;
    if (blob_get(SETTING_KV_LANGUAGE, &language, sizeof(language)))
    {
        if (app_setting_language_supported(language))
        {
            s_language = language;
        }
        else
        {
            APP_LOGE("stored language unsupported code=0x%02x",
                     (unsigned)language);
        }
    }

    uint8_t raw[4];
    if (blob_get(SETTING_KV_DISPLAY_FORMAT, raw, sizeof(raw)))
    {
        if (display_format_raw_valid(raw))
        {
            display_format_from_raw(raw, &s_display_format);
        }
        else
        {
            APP_LOGE("stored display format invalid");
        }
    }

    uint8_t value = 0u;
    if (blob_get(SETTING_KV_POWER_SAVE, &value, sizeof(value)))
    {
        if (value <= 1u)
        {
            s_power_save = value;
        }
        else
        {
            APP_LOGE("stored power-save invalid value=%u", (unsigned)value);
        }
    }

    if (blob_get(SETTING_KV_BRIGHTNESS, &value, sizeof(value)))
    {
        if (value <= APP_SETTING_BRIGHTNESS_MAX)
        {
            s_brightness = value;
        }
        else
        {
            APP_LOGE("stored brightness invalid value=%u", (unsigned)value);
        }
    }

    if (blob_get(SETTING_KV_SCREEN_TIMEOUT, &value, sizeof(value)))
    {
        if (value >= APP_SETTING_SCREEN_TIMEOUT_MIN_S &&
            value <= APP_SETTING_SCREEN_TIMEOUT_MAX_S)
        {
            s_screen_timeout = value;
        }
        else
        {
            APP_LOGE("stored screen timeout invalid value=%u",
                     (unsigned)value);
        }
    }

    uint8_t profile[APP_SETTING_USER_PROFILE_LEN];
    if (blob_get(SETTING_KV_USER_PROFILE, profile, sizeof(profile)))
    {
        if (app_setting_user_profile_valid(profile))
        {
            uint16_t revision = 0u;
            if (!blob_get(SETTING_KV_PROFILE_REV, &revision,
                          sizeof(revision)) || revision == 0u)
            {
                revision = 1u;
            }
            user_profile_store(profile, revision);
        }
        else
        {
            APP_LOGE("stored user profile invalid");
        }
    }

    uint8_t goal_raw[APP_SETTING_GOAL_LEN];
    if (blob_get(SETTING_KV_GOAL, goal_raw, sizeof(goal_raw)))
    {
        goal_from_raw(goal_raw, &s_goal);
    }

    if (blob_get(SETTING_KV_HANDEDNESS, &value, sizeof(value)))
    {
        if (value <= 1u)
        {
            s_handedness = value;
        }
        else
        {
            APP_LOGE("stored handedness invalid value=%u", (unsigned)value);
        }
    }

    if (blob_get(SETTING_KV_FEMALE_HEALTH, s_female_health,
                 sizeof(s_female_health)) &&
        !app_setting_female_health_valid(s_female_health))
    {
        APP_LOGE("stored female health invalid");
        memset(s_female_health, 0, sizeof(s_female_health));
    }

    if (blob_get(SETTING_KV_HEALTH_DISPLAY, s_health_display,
                 sizeof(s_health_display)))
    {
        put_be32(s_health_display,
                 get_be32(s_health_display) &
                 APP_SETTING_HEALTH_DISPLAY_SUPPORTED);
    }

    if (blob_get(SETTING_KV_HEALTH_MONITOR, s_health_monitor,
                 sizeof(s_health_monitor)))
    {
        for (uint8_t i = 0u; i < APP_SETTING_HEALTH_MONITOR_COUNT; ++i)
        {
            app_setting_health_monitor_t cfg;
            health_monitor_from_raw(s_health_monitor[i], &cfg);
            if (!app_setting_health_monitor_valid(
                    s_health_monitor_keys[i], &cfg))
            {
                APP_LOGE("stored health monitor invalid key=0x%02x",
                         (unsigned)s_health_monitor_keys[i]);
                memset(s_health_monitor[i], 0,
                       APP_SETTING_HEALTH_MONITOR_LEN);
            }
        }
    }

    if (blob_get(SETTING_KV_HEALTH_ALERT, s_health_alert,
                 sizeof(s_health_alert)))
    {
        for (uint8_t i = 0u; i < APP_SETTING_HEALTH_ALERT_COUNT; ++i)
        {
            app_setting_health_alert_t cfg;
            health_alert_from_raw(s_health_alert[i], &cfg);
            if (!app_setting_health_alert_valid(
                    s_health_alert_keys[i], &cfg))
            {
                APP_LOGE("stored health alert invalid key=0x%02x",
                         (unsigned)s_health_alert_keys[i]);
                memset(s_health_alert[i], 0, APP_SETTING_HEALTH_ALERT_LEN);
            }
        }
    }

    if (blob_get(SETTING_KV_HEALTH_UNIT, s_health_unit,
                 sizeof(s_health_unit)))
    {
        for (uint8_t i = 0u; i < APP_SETTING_HEALTH_UNIT_COUNT; ++i)
        {
            if (!app_setting_health_unit_valid(s_health_unit_keys[i],
                                               s_health_unit[i]))
            {
                APP_LOGE("stored health unit invalid key=0x%02x",
                         (unsigned)s_health_unit_keys[i]);
                s_health_unit[i] = 0u;
            }
        }
    }

    for (uint8_t i = 0u; i < APP_SETTING_INTERVAL_MAX_TYPE; ++i)
    {
        s_interval[i][0] = (uint8_t)(i + 1u);
    }
    if (blob_get(SETTING_KV_INTERVAL, s_interval, sizeof(s_interval)))
    {
        for (uint8_t i = 0u; i < APP_SETTING_INTERVAL_MAX_TYPE; ++i)
        {
            const uint8_t type = (uint8_t)(i + 1u);
            if (!app_setting_interval_valid(type, s_interval[i]))
            {
                APP_LOGE("stored interval reminder invalid type=%u",
                         (unsigned)type);
                memset(s_interval[i], 0, APP_SETTING_INTERVAL_LEN);
                s_interval[i][0] = type;
            }
        }
    }

    memset(s_notify_switch, 0xFF, sizeof(s_notify_switch));
    (void)blob_get(SETTING_KV_NOTIFY_SWITCH, s_notify_switch,
                   sizeof(s_notify_switch));

    s_weather_len = blob_get_var(SETTING_KV_WEATHER, s_weather,
                                 sizeof(s_weather));
    if (s_weather_len > 0u &&
        !app_setting_weather_valid(s_weather, s_weather_len))
    {
        APP_LOGE("stored weather invalid len=%u", (unsigned)s_weather_len);
        s_weather_len = 0u;
    }
    s_loaded = true;
}

static void publish_changed(uint8_t setting_id)
{
    const int rc = app_event_publish(EVT_SETTING_CHANGED, &setting_id,
                                     sizeof(setting_id));
    if (rc != 0)
    {
        APP_LOGW("setting event publish failed rc=%d id=0x%02x",
                 rc, (unsigned)setting_id);
    }
}

uint8_t app_setting_get_language(void)
{
    setting_load();
    return s_language;
}

bool app_setting_set_language(uint8_t language)
{
    setting_load();
    if (!app_setting_language_supported(language))
    {
        return false;
    }
    if (!blob_set(SETTING_KV_LANGUAGE, &language, sizeof(language)))
    {
        return false;
    }

    s_language = language;
    publish_changed(APP_SETTING_ID_LANGUAGE);
    return true;
}

void app_setting_get_display_format(app_setting_display_format_t *format)
{
    setting_load();
    if (format != NULL)
    {
        *format = s_display_format;
    }
}

bool app_setting_display_format_valid(
    const app_setting_display_format_t *format)
{
    return format != NULL &&
           format->hour_format <= APP_SETTING_HOUR_FORMAT_12H &&
           format->date_format <= APP_SETTING_DATE_FORMAT_DD_MM &&
           format->distance_unit <= APP_SETTING_DISTANCE_IMPERIAL &&
           format->weight_unit <= APP_SETTING_WEIGHT_LB;
}

bool app_setting_set_display_format(
    const app_setting_display_format_t *format)
{
    setting_load();
    if (!app_setting_display_format_valid(format))
    {
        return false;
    }

    uint8_t raw[4];
    display_format_to_raw(format, raw);
    if (!blob_set(SETTING_KV_DISPLAY_FORMAT, raw, sizeof(raw)))
    {
        return false;
    }

    s_display_format = *format;
    publish_changed(APP_SETTING_ID_DISPLAY_FORMAT);
    return true;
}

uint8_t app_setting_get_power_save(void)
{
    setting_load();
    return s_power_save;
}

bool app_setting_set_power_save(uint8_t enabled)
{
    setting_load();
    if (enabled > 1u)
    {
        return false;
    }
    if (!blob_set(SETTING_KV_POWER_SAVE, &enabled, sizeof(enabled)))
    {
        return false;
    }

    s_power_save = enabled;
    publish_changed(APP_SETTING_ID_POWER_SAVE);
    return true;
}

uint8_t app_setting_get_brightness(void)
{
    setting_load();
    return s_brightness;
}

bool app_setting_set_brightness(uint8_t percent)
{
    setting_load();
    if (percent > APP_SETTING_BRIGHTNESS_MAX)
    {
        return false;
    }
    if (!blob_set(SETTING_KV_BRIGHTNESS, &percent, sizeof(percent)))
    {
        return false;
    }

    s_brightness = percent;
    publish_changed(APP_SETTING_ID_BRIGHTNESS);
    return true;
}

uint8_t app_setting_get_screen_timeout(void)
{
    setting_load();
    return s_screen_timeout;
}

bool app_setting_set_screen_timeout(uint8_t seconds)
{
    setting_load();
    if (seconds < APP_SETTING_SCREEN_TIMEOUT_MIN_S ||
        seconds > APP_SETTING_SCREEN_TIMEOUT_MAX_S)
    {
        return false;
    }
    if (!blob_set(SETTING_KV_SCREEN_TIMEOUT, &seconds, sizeof(seconds)))
    {
        return false;
    }

    s_screen_timeout = seconds;
    publish_changed(APP_SETTING_ID_SCREEN_TIMEOUT);
    return true;
}

void app_setting_get_user_profile(uint8_t out[APP_SETTING_USER_PROFILE_LEN])
{
    setting_load();
    if (out != NULL)
    {
        memcpy(out, s_user_profile, sizeof(s_user_profile));
    }
}

bool app_setting_user_profile_valid(
    const uint8_t in[APP_SETTING_USER_PROFILE_LEN])
{
    if (in == NULL)
    {
        return false;
    }
    const uint8_t gender = in[0];
    const uint16_t year = get_be16(&in[1]);
    const uint8_t month = in[3];
    const uint8_t day = in[4];
    const uint16_t height = get_be16(&in[5]);
    const uint16_t weight = get_be16(&in[7]);
    return gender <= 1u &&
           date_valid(year, month, day) &&
           height <= 3000u &&
           weight <= 5000u;
}

bool app_setting_set_user_profile(
    const uint8_t in[APP_SETTING_USER_PROFILE_LEN])
{
    setting_load();
    if (!app_setting_user_profile_valid(in))
    {
        return false;
    }
    if (!blob_set(SETTING_KV_USER_PROFILE, in, sizeof(s_user_profile)))
    {
        return false;
    }

    uint16_t revision = s_profile_rev;
    if (revision == 0u ||
        memcmp(s_user_profile, in, sizeof(s_user_profile)) != 0)
    {
        revision = (revision == UINT16_MAX) ? 1u : (uint16_t)(revision + 1u);
        if (!blob_set(SETTING_KV_PROFILE_REV, &revision, sizeof(revision)))
        {
            APP_LOGE("profile revision not saved");
        }
    }

    user_profile_store(in, revision);
    publish_changed(APP_SETTING_ID_USER_PROFILE);
    return true;
}

/* Full years between the birth date and the RTC date; 0 when unknown. */
static uint32_t age_at_now(uint32_t year, uint32_t month, uint32_t day)
{
    if (s_rtc_fd == POSIX_FD_NULL)
    {
        (void)posix_port_init_all();
        s_rtc_fd = posix_open("/dev/rtc0");
    }

    uint32_t sec = 0u;
    struct tm now;
    time_t when;
    if (s_rtc_fd == POSIX_FD_NULL ||
        posix_ioctl(s_rtc_fd, POSIX_RTC_IOCTL_GET_EPOCH, &sec) != POSIX_OK)
    {
        return 0u;
    }
    when = (time_t)sec;
    if (gmtime_r(&when, &now) == NULL)
    {
        return 0u;
    }

    const uint32_t now_year = (uint32_t)now.tm_year + 1900u;
    const uint32_t now_md = (uint32_t)(now.tm_mon + 1) * 100u +
                            (uint32_t)now.tm_mday;
    const uint32_t had_birthday = (now_md >= month * 100u + day) ? 0u : 1u;
    return now_year > year ? now_year - year - had_birthday : 0u;
}

void app_setting_get_body_profile(app_setting_body_profile_t *profile)
{
    setting_load();
    if (profile == NULL)
    {
        return;
    }

    uint8_t raw[APP_SETTING_USER_PROFILE_LEN];
    const uint32_t lock = os_lock();
    memcpy(raw, s_user_profile, sizeof(raw));
    const uint16_t revision = s_profile_rev;
    os_unlock(lock);

    profile->height_mm = PROFILE_DEFAULT_HEIGHT_MM;
    profile->weight_hg = PROFILE_DEFAULT_WEIGHT_HG;
    profile->age = PROFILE_DEFAULT_AGE;
    profile->male = true;
    profile->revision = revision;
    if (revision == 0u)
    {
        return;
    }

    const uint16_t height = get_be16(&raw[5]);
    const uint16_t weight = get_be16(&raw[7]);
    const uint32_t age = age_at_now(get_be16(&raw[1]), raw[3], raw[4]);
    profile->male = raw[0] == APP_SETTING_GENDER_MALE;
    if (height >= 500u && height <= 2500u)
    {
        profile->height_mm = height;
    }
    if (weight >= 100u && weight <= 3000u)
    {
        profile->weight_hg = weight;
    }
    if (age >= 1u && age <= 120u)
    {
        profile->age = (uint8_t)age;
    }
}

void app_setting_reset_user_profile(void)
{
    setting_load();
    if (s_profile_rev == 0u)
    {
        return;
    }

    const bool deleted = blob_del(SETTING_KV_USER_PROFILE);
    (void)blob_del(SETTING_KV_PROFILE_REV); /* may never have been written */
    if (!deleted)
    {
        APP_LOGE("user profile delete failed");
    }
    static const uint8_t unset[APP_SETTING_USER_PROFILE_LEN];
    user_profile_store(unset, 0u);
    publish_changed(APP_SETTING_ID_USER_PROFILE);
}

void app_setting_get_goal(app_setting_goal_t *out)
{
    setting_load();
    if (out != NULL)
    {
        *out = s_goal;
    }
}

bool app_setting_goal_valid(const app_setting_goal_t *goal)
{
    if (goal == NULL)
    {
        return false;
    }
    return goal->steps <= 1000000u &&
           goal->calories <= 10000u &&
           goal->sleep_minutes <= 1440u &&
           goal->distance_m <= 1000000u &&
           goal->active_minutes <= 1440u;
}

bool app_setting_set_goal(const app_setting_goal_t *goal)
{
    setting_load();
    if (!app_setting_goal_valid(goal))
    {
        return false;
    }
    uint8_t raw[APP_SETTING_GOAL_LEN];
    goal_to_raw(goal, raw);
    if (!blob_set(SETTING_KV_GOAL, raw, sizeof(raw)))
    {
        return false;
    }

    s_goal = *goal;
    publish_changed(APP_SETTING_ID_GOAL);
    return true;
}

uint8_t app_setting_get_handedness(void)
{
    setting_load();
    return s_handedness;
}

bool app_setting_set_handedness(uint8_t handedness)
{
    setting_load();
    if (handedness > 1u)
    {
        return false;
    }
    if (!blob_set(SETTING_KV_HANDEDNESS, &handedness, sizeof(handedness)))
    {
        return false;
    }

    s_handedness = handedness;
    publish_changed(APP_SETTING_ID_HANDEDNESS);
    return true;
}

void app_setting_get_female_health(uint8_t out[APP_SETTING_FEMALE_HEALTH_LEN])
{
    setting_load();
    if (out != NULL)
    {
        memcpy(out, s_female_health, sizeof(s_female_health));
    }
}

bool app_setting_female_health_valid(
    const uint8_t in[APP_SETTING_FEMALE_HEALTH_LEN])
{
    if (in == NULL)
    {
        return false;
    }
    const uint8_t enable = in[0];
    const uint8_t cycle = in[1];
    const uint8_t period = in[2];
    const uint16_t year = get_be16(&in[3]);
    const uint8_t month = in[5];
    const uint8_t day = in[6];
    const uint8_t bitmap = in[7];
    const uint8_t hour = in[8];
    const uint8_t minute = in[9];

    if (enable > 1u || (bitmap & ~0x0Fu) != 0u || hour > 23u || minute > 59u)
    {
        return false;
    }
    if (enable == 0u)
    {
        return true;
    }
    if (cycle < 15u || cycle > 100u)
    {
        return false;
    }
    if (period < 2u || period > 14u || period >= cycle)
    {
        return false;
    }
    return date_valid(year, month, day);
}

bool app_setting_set_female_health(
    const uint8_t in[APP_SETTING_FEMALE_HEALTH_LEN])
{
    setting_load();
    if (!app_setting_female_health_valid(in))
    {
        return false;
    }
    if (!blob_set(SETTING_KV_FEMALE_HEALTH, in, sizeof(s_female_health)))
    {
        return false;
    }

    memcpy(s_female_health, in, sizeof(s_female_health));
    publish_changed(APP_SETTING_ID_FEMALE_HEALTH);
    return true;
}

void app_setting_get_health_display(uint8_t out[APP_SETTING_HEALTH_DISPLAY_LEN])
{
    setting_load();
    if (out != NULL)
    {
        memcpy(out, s_health_display, sizeof(s_health_display));
    }
}

bool app_setting_set_health_display(
    const uint8_t in[APP_SETTING_HEALTH_DISPLAY_LEN])
{
    setting_load();
    if (in == NULL)
    {
        return false;
    }

    uint8_t masked[APP_SETTING_HEALTH_DISPLAY_LEN];
    put_be32(masked, get_be32(in) & APP_SETTING_HEALTH_DISPLAY_SUPPORTED);
    if (!blob_set(SETTING_KV_HEALTH_DISPLAY, masked, sizeof(masked)))
    {
        return false;
    }

    memcpy(s_health_display, masked, sizeof(s_health_display));
    publish_changed(APP_SETTING_ID_HEALTH_DISPLAY);
    return true;
}

bool app_setting_health_monitor_key_supported(uint8_t key)
{
    return health_key_index(s_health_monitor_keys,
                            APP_SETTING_HEALTH_MONITOR_COUNT,
                            key) >= 0;
}

void app_setting_get_health_monitor(
    uint8_t key, app_setting_health_monitor_t *out)
{
    if (out == NULL)
    {
        return;
    }
    memset(out, 0, sizeof(*out));
    setting_load();
    const int idx = health_key_index(s_health_monitor_keys,
                                     APP_SETTING_HEALTH_MONITOR_COUNT, key);
    if (idx >= 0)
    {
        health_monitor_from_raw(s_health_monitor[idx], out);
    }
}

bool app_setting_health_monitor_valid(
    uint8_t key, const app_setting_health_monitor_t *in)
{
    if (in == NULL || !app_setting_health_monitor_key_supported(key))
    {
        return false;
    }
    if (in->enabled > 1u || in->start_hour > 23u ||
        in->start_minute > 59u || in->end_hour > 23u ||
        in->end_minute > 59u ||
        in->interval_minutes > APP_SETTING_HEALTH_INTERVAL_MAX_MIN)
    {
        return false;
    }
    return in->enabled == 0u || in->interval_minutes > 0u;
}

bool app_setting_set_health_monitor(
    uint8_t key, const app_setting_health_monitor_t *in)
{
    setting_load();
    const int idx = health_key_index(s_health_monitor_keys,
                                     APP_SETTING_HEALTH_MONITOR_COUNT, key);
    if (idx < 0 || !app_setting_health_monitor_valid(key, in))
    {
        return false;
    }

    uint8_t next[APP_SETTING_HEALTH_MONITOR_COUNT]
                [APP_SETTING_HEALTH_MONITOR_LEN];
    memcpy(next, s_health_monitor, sizeof(next));
    health_monitor_to_raw(in, next[idx]);
    if (!blob_set(SETTING_KV_HEALTH_MONITOR, next, sizeof(next)))
    {
        return false;
    }

    memcpy(s_health_monitor, next, sizeof(s_health_monitor));
    publish_changed(key);
    return true;
}

bool app_setting_health_alert_key_supported(uint8_t key)
{
    return health_key_index(s_health_alert_keys,
                            APP_SETTING_HEALTH_ALERT_COUNT,
                            key) >= 0;
}

void app_setting_get_health_alert(
    uint8_t key, app_setting_health_alert_t *out)
{
    if (out == NULL)
    {
        return;
    }
    memset(out, 0, sizeof(*out));
    setting_load();
    const int idx = health_key_index(s_health_alert_keys,
                                     APP_SETTING_HEALTH_ALERT_COUNT, key);
    if (idx >= 0)
    {
        health_alert_from_raw(s_health_alert[idx], out);
    }
}

bool app_setting_health_alert_valid(
    uint8_t key, const app_setting_health_alert_t *in)
{
    if (in == NULL || !app_setting_health_alert_key_supported(key))
    {
        return false;
    }
    if (in->start_hour > 23u || in->start_minute > 59u ||
        in->end_hour > 23u || in->end_minute > 59u)
    {
        return false;
    }
    return health_alert_threshold_valid(key, in->high_enabled,
                                        in->high_threshold) &&
           health_alert_threshold_valid(key, in->low_enabled,
                                        in->low_threshold);
}

bool app_setting_set_health_alert(
    uint8_t key, const app_setting_health_alert_t *in)
{
    setting_load();
    const int idx = health_key_index(s_health_alert_keys,
                                     APP_SETTING_HEALTH_ALERT_COUNT, key);
    if (idx < 0 || !app_setting_health_alert_valid(key, in))
    {
        return false;
    }

    uint8_t next[APP_SETTING_HEALTH_ALERT_COUNT]
                [APP_SETTING_HEALTH_ALERT_LEN];
    memcpy(next, s_health_alert, sizeof(next));
    health_alert_to_raw(in, next[idx]);
    if (!blob_set(SETTING_KV_HEALTH_ALERT, next, sizeof(next)))
    {
        return false;
    }

    memcpy(s_health_alert, next, sizeof(s_health_alert));
    publish_changed(key);
    return true;
}

bool app_setting_health_unit_key_supported(uint8_t key)
{
    return health_key_index(s_health_unit_keys,
                            APP_SETTING_HEALTH_UNIT_COUNT, key) >= 0;
}

uint8_t app_setting_get_health_unit(uint8_t key)
{
    setting_load();
    const int idx = health_key_index(s_health_unit_keys,
                                     APP_SETTING_HEALTH_UNIT_COUNT, key);
    return idx >= 0 ? s_health_unit[idx] : 0u;
}

bool app_setting_health_unit_valid(uint8_t key, uint8_t unit)
{
    return app_setting_health_unit_key_supported(key) && unit <= 1u;
}

bool app_setting_set_health_unit(uint8_t key, uint8_t unit)
{
    setting_load();
    const int idx = health_key_index(s_health_unit_keys,
                                     APP_SETTING_HEALTH_UNIT_COUNT, key);
    if (idx < 0 || !app_setting_health_unit_valid(key, unit))
    {
        return false;
    }

    uint8_t next[APP_SETTING_HEALTH_UNIT_COUNT];
    memcpy(next, s_health_unit, sizeof(next));
    next[idx] = unit;
    if (!blob_set(SETTING_KV_HEALTH_UNIT, next, sizeof(next)))
    {
        return false;
    }

    memcpy(s_health_unit, next, sizeof(s_health_unit));
    publish_changed(key);
    return true;
}

bool app_setting_get_interval(uint8_t type,
                              uint8_t out[APP_SETTING_INTERVAL_LEN])
{
    setting_load();
    if (out == NULL || type < 1u || type > APP_SETTING_INTERVAL_MAX_TYPE)
    {
        return false;
    }
    memcpy(out, s_interval[type - 1u], APP_SETTING_INTERVAL_LEN);
    out[0] = type;
    return true;
}

bool app_setting_interval_valid(uint8_t type,
                                const uint8_t in[APP_SETTING_INTERVAL_LEN])
{
    if (in == NULL || type < 1u || type > APP_SETTING_INTERVAL_MAX_TYPE ||
        in[0] != type)
    {
        return false;
    }
    const uint8_t enable = in[1];
    const uint8_t start_hour = in[2];
    const uint8_t start_minute = in[3];
    const uint8_t end_hour = in[4];
    const uint8_t end_minute = in[5];
    const uint16_t interval = get_be16(&in[6]);

    if (enable > 1u || start_hour > 23u || start_minute > 59u ||
        end_hour > 23u || end_minute > 59u || interval > 1440u)
    {
        return false;
    }
    return enable == 0u || interval > 0u;
}

bool app_setting_set_interval(uint8_t type,
                              const uint8_t in[APP_SETTING_INTERVAL_LEN])
{
    setting_load();
    if (!app_setting_interval_valid(type, in))
    {
        return false;
    }

    uint8_t next[APP_SETTING_INTERVAL_MAX_TYPE][APP_SETTING_INTERVAL_LEN];
    memcpy(next, s_interval, sizeof(next));
    memcpy(next[type - 1u], in, APP_SETTING_INTERVAL_LEN);
    next[type - 1u][0] = type;
    if (!blob_set(SETTING_KV_INTERVAL, next, sizeof(next)))
    {
        return false;
    }

    memcpy(s_interval, next, sizeof(s_interval));
    publish_changed(APP_SETTING_ID_INTERVAL);
    return true;
}

void app_setting_get_notify_switch(uint8_t out[APP_SETTING_NOTIFY_SWITCH_LEN])
{
    setting_load();
    if (out != NULL)
    {
        memcpy(out, s_notify_switch, sizeof(s_notify_switch));
    }
}

bool app_setting_set_notify_switch(
    const uint8_t in[APP_SETTING_NOTIFY_SWITCH_LEN])
{
    setting_load();
    if (in == NULL)
    {
        return false;
    }
    if (!blob_set(SETTING_KV_NOTIFY_SWITCH, in, sizeof(s_notify_switch)))
    {
        return false;
    }

    memcpy(s_notify_switch, in, sizeof(s_notify_switch));
    publish_changed(APP_SETTING_ID_NOTIFY_SWITCH);
    return true;
}

size_t app_setting_get_weather(uint8_t *out, size_t size)
{
    setting_load();
    if (out == NULL || size < s_weather_len)
    {
        return 0u;
    }
    if (s_weather_len > 0u)
    {
        memcpy(out, s_weather, s_weather_len);
    }
    return s_weather_len;
}

bool app_setting_weather_valid(const uint8_t *data, size_t len)
{
    /* 0x02/0x90 layout: update ts 4, city 32, today_len 1, today N,
     * forecast days 1, day_len 1, days * day_len. */
    if (data == NULL || len < 47u || len > APP_SETTING_WEATHER_MAX_LEN)
    {
        return false;
    }
    const uint8_t today_len = data[36];
    if (today_len < 8u || (size_t)37u + today_len + 2u > len)
    {
        return false;
    }
    const uint8_t days = data[37u + today_len];
    const uint8_t day_len = data[38u + today_len];
    if (day_len < 3u)
    {
        return false;
    }
    if ((size_t)37u + today_len + 2u + (size_t)days * day_len != len)
    {
        return false;
    }
    const uint8_t humidity = data[37u + 4u];
    if (humidity > 100u && humidity != 0xFFu)
    {
        return false;
    }
    const uint8_t uv = data[37u + 5u];
    if (uv > 15u && uv != 0xFFu)
    {
        return false;
    }
    const uint16_t aqi = get_be16(&data[37u + 6u]);
    if (aqi > 500u && aqi != 0xFFFFu)
    {
        return false;
    }
    return true;
}

bool app_setting_set_weather(const uint8_t *data, size_t len)
{
    setting_load();
    if (!app_setting_weather_valid(data, len))
    {
        return false;
    }
    if (!blob_set(SETTING_KV_WEATHER, data, len))
    {
        return false;
    }

    memcpy(s_weather, data, len);
    s_weather_len = len;
    publish_changed(APP_SETTING_ID_WEATHER);
    return true;
}

void app_setting_clear_weather(void)
{
    setting_load();
    (void)blob_del(SETTING_KV_WEATHER);
    s_weather_len = 0u;
    publish_changed(APP_SETTING_ID_WEATHER);
}

static int setting_init(void)
{
    setting_load();
    return 0;
}

const app_module_t app_setting_module =
{
    .name  = "setting",
    .init  = setting_init,
};

APP_MODULE_REGISTER(app_setting_module, 30);
