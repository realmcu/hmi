/*
 * Persistent user settings shared by the protocol and UI layers.
 */

#include "app_setting.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"
#include "flashdb_registry.h"

#include <flashdb.h>

#define SETTING_KV_LANGUAGE        "setting.language"
#define SETTING_KV_DISPLAY_FORMAT  "setting.display_format"

APP_LOG_MODULE_REGISTER(app_setting);

static const uint8_t s_supported_languages[] =
{
    APP_SETTING_LANGUAGE_ENGLISH,
    APP_SETTING_LANGUAGE_SIMPLIFIED_CHINESE,
    APP_SETTING_LANGUAGE_TRADITIONAL_CHINESE,
    APP_SETTING_LANGUAGE_GERMAN,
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
