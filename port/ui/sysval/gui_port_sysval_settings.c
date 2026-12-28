/*
 * Language, clock-format, unit and user-profile sysval adapters backed by
 * app_setting.
 */

#include "app_setting.h"
#include "app_ui_sysval.h"
#include "gui_components_init.h"
#include "gui_port_sysval_common.h"
#include "gui_sysval_keys.h"

#include <string.h>

static bool tag_to_language(const char *tag, uint8_t *language)
{
    if (tag == NULL || language == NULL)
    {
        return false;
    }
    if (strcmp(tag, "en") == 0 || strcmp(tag, "en-US") == 0)
    {
        *language = APP_SETTING_LANGUAGE_ENGLISH;
        return true;
    }
    if (strcmp(tag, "zh-CN") == 0)
    {
        *language = APP_SETTING_LANGUAGE_SIMPLIFIED_CHINESE;
        return true;
    }
    if (strcmp(tag, "zh-TW") == 0)
    {
        *language = APP_SETTING_LANGUAGE_TRADITIONAL_CHINESE;
        return true;
    }
    if (strcmp(tag, "de") == 0 || strcmp(tag, "de-DE") == 0)
    {
        *language = APP_SETTING_LANGUAGE_GERMAN;
        return true;
    }
    return false;
}

static void get_language(gui_sysval_request_t *request)
{
    gui_port_sysval_respond_str(request,
                                app_setting_language_tag(
                                    app_setting_get_language()));
}

static void set_language(const gui_sysval_value_t *value,
                         gui_sysval_request_t *request)
{
    uint8_t language = APP_SETTING_DEFAULT_LANGUAGE;
    if (!tag_to_language(value->data.s, &language))
    {
        gui_sysval_respond(request, GUI_SYSVAL_STATUS_INVALID_VALUE, NULL);
        return;
    }
    if (!app_setting_set_language(language))
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    gui_port_sysval_respond_str(request, app_setting_language_tag(language));
}

static void get_time_format(gui_sysval_request_t *request)
{
    app_setting_display_format_t format;
    app_setting_get_display_format(&format);
    gui_port_sysval_respond_int(
        request,
        format.hour_format == APP_SETTING_HOUR_FORMAT_12H ? 12 : 24);
}

static void set_time_format(const gui_sysval_value_t *value,
                            gui_sysval_request_t *request)
{
    if (value->data.i != 12 && value->data.i != 24)
    {
        gui_sysval_respond(request, GUI_SYSVAL_STATUS_INVALID_VALUE, NULL);
        return;
    }

    app_setting_display_format_t format;
    app_setting_get_display_format(&format);
    format.hour_format = value->data.i == 12
                       ? APP_SETTING_HOUR_FORMAT_12H
                       : APP_SETTING_HOUR_FORMAT_24H;
    if (!app_setting_set_display_format(&format))
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    gui_port_sysval_respond_int(request, value->data.i);
}

static void get_brightness(gui_sysval_request_t *request)
{
    gui_port_sysval_respond_int(request, app_setting_get_brightness());
}

static void set_brightness(const gui_sysval_value_t *value,
                           gui_sysval_request_t *request)
{
    if (value->data.i < 0 || value->data.i > APP_SETTING_BRIGHTNESS_MAX)
    {
        gui_sysval_respond(request, GUI_SYSVAL_STATUS_INVALID_VALUE, NULL);
        return;
    }
    if (!app_setting_set_brightness((uint8_t)value->data.i))
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    gui_port_sysval_respond_int(request, value->data.i);
}

static void get_screen_timeout(gui_sysval_request_t *request)
{
    gui_port_sysval_respond_int(request, app_setting_get_screen_timeout());
}

static void set_screen_timeout(const gui_sysval_value_t *value,
                               gui_sysval_request_t *request)
{
    if (value->data.i < APP_SETTING_SCREEN_TIMEOUT_MIN_S ||
        value->data.i > APP_SETTING_SCREEN_TIMEOUT_MAX_S)
    {
        gui_sysval_respond(request, GUI_SYSVAL_STATUS_INVALID_VALUE, NULL);
        return;
    }
    if (!app_setting_set_screen_timeout((uint8_t)value->data.i))
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    gui_port_sysval_respond_int(request, value->data.i);
}

static const char *distance_unit_name(void)
{
    app_setting_display_format_t format;
    app_setting_get_display_format(&format);
    return format.distance_unit == APP_SETTING_DISTANCE_IMPERIAL
               ? GUI_SYSVAL_UNIT_IMPERIAL : GUI_SYSVAL_UNIT_METRIC;
}

static const char *weight_unit_name(void)
{
    app_setting_display_format_t format;
    app_setting_get_display_format(&format);
    return format.weight_unit == APP_SETTING_WEIGHT_LB
               ? GUI_SYSVAL_UNIT_LB : GUI_SYSVAL_UNIT_KG;
}

static void get_distance_unit(gui_sysval_request_t *request)
{
    gui_port_sysval_respond_str(request, distance_unit_name());
}

static void get_weight_unit(gui_sysval_request_t *request)
{
    gui_port_sysval_respond_str(request, weight_unit_name());
}

static const char *profile_sex_name(const app_setting_body_profile_t *profile)
{
    return profile->male ? GUI_SYSVAL_PROFILE_SEX_MALE
                         : GUI_SYSVAL_PROFILE_SEX_FEMALE;
}

static void get_profile_height(gui_sysval_request_t *request)
{
    app_setting_body_profile_t profile;
    app_setting_get_body_profile(&profile);
    gui_port_sysval_respond_int(request, profile.height_mm);
}

static void get_profile_weight(gui_sysval_request_t *request)
{
    app_setting_body_profile_t profile;
    app_setting_get_body_profile(&profile);
    gui_port_sysval_respond_int(request, profile.weight_hg);
}

static void get_profile_age(gui_sysval_request_t *request)
{
    app_setting_body_profile_t profile;
    app_setting_get_body_profile(&profile);
    gui_port_sysval_respond_int(request, profile.age);
}

static void get_profile_sex(gui_sysval_request_t *request)
{
    app_setting_body_profile_t profile;
    app_setting_get_body_profile(&profile);
    gui_port_sysval_respond_str(request, profile_sex_name(&profile));
}

static void get_profile_revision(gui_sysval_request_t *request)
{
    app_setting_body_profile_t profile;
    app_setting_get_body_profile(&profile);
    gui_port_sysval_respond_int(request, profile.revision);
}

static void publish_int(const char *key, int32_t value)
{
    const gui_sysval_value_t v = gui_sysval_value_int(value);
    (void)gui_sysval_publish(key, &v);
}

static void publish_str(const char *key, const char *value)
{
    const gui_sysval_value_t v = gui_sysval_value_str(value);
    (void)gui_sysval_publish(key, &v);
}

void app_ui_sysval_publish_user_settings(void)
{
    app_setting_body_profile_t profile;
    app_setting_get_body_profile(&profile);
    publish_int(GUI_SYSVAL_KEY_USER_PROFILE_HEIGHT, profile.height_mm);
    publish_int(GUI_SYSVAL_KEY_USER_PROFILE_WEIGHT, profile.weight_hg);
    publish_int(GUI_SYSVAL_KEY_USER_PROFILE_AGE, profile.age);
    publish_str(GUI_SYSVAL_KEY_USER_PROFILE_SEX, profile_sex_name(&profile));
    publish_int(GUI_SYSVAL_KEY_USER_PROFILE_REVISION, profile.revision);
    publish_str(GUI_SYSVAL_KEY_SYSTEM_UNIT_DISTANCE, distance_unit_name());
    publish_str(GUI_SYSVAL_KEY_SYSTEM_UNIT_WEIGHT, weight_unit_name());
    publish_int(GUI_SYSVAL_KEY_DISPLAY_BRIGHTNESS,
                app_setting_get_brightness());
    publish_int(GUI_SYSVAL_KEY_DISPLAY_TIMEOUT,
                app_setting_get_screen_timeout());
}

static gui_sysval_adapter_t brightness_adapter = {
    .key = GUI_SYSVAL_KEY_DISPLAY_BRIGHTNESS,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_brightness,
    .set_request = set_brightness,
};

static gui_sysval_adapter_t screen_timeout_adapter = {
    .key = GUI_SYSVAL_KEY_DISPLAY_TIMEOUT,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_screen_timeout,
    .set_request = set_screen_timeout,
};

static gui_sysval_adapter_t distance_unit_adapter = {
    .key = GUI_SYSVAL_KEY_SYSTEM_UNIT_DISTANCE,
    .type = GUI_SYSVAL_TYPE_STR,
    .get_request = get_distance_unit,
};

static gui_sysval_adapter_t weight_unit_adapter = {
    .key = GUI_SYSVAL_KEY_SYSTEM_UNIT_WEIGHT,
    .type = GUI_SYSVAL_TYPE_STR,
    .get_request = get_weight_unit,
};

static gui_sysval_adapter_t profile_height_adapter = {
    .key = GUI_SYSVAL_KEY_USER_PROFILE_HEIGHT,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_profile_height,
};

static gui_sysval_adapter_t profile_weight_adapter = {
    .key = GUI_SYSVAL_KEY_USER_PROFILE_WEIGHT,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_profile_weight,
};

static gui_sysval_adapter_t profile_age_adapter = {
    .key = GUI_SYSVAL_KEY_USER_PROFILE_AGE,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_profile_age,
};

static gui_sysval_adapter_t profile_sex_adapter = {
    .key = GUI_SYSVAL_KEY_USER_PROFILE_SEX,
    .type = GUI_SYSVAL_TYPE_STR,
    .get_request = get_profile_sex,
};

static gui_sysval_adapter_t profile_revision_adapter = {
    .key = GUI_SYSVAL_KEY_USER_PROFILE_REVISION,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_profile_revision,
};

static gui_sysval_adapter_t language_adapter = {
    .key = GUI_SYSVAL_KEY_SYSTEM_LANGUAGE,
    .type = GUI_SYSVAL_TYPE_STR,
    .get_request = get_language,
    .set_request = set_language,
};

static gui_sysval_adapter_t time_format_adapter = {
    .key = GUI_SYSVAL_KEY_SYSTEM_TIME_FORMAT,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_time_format,
    .set_request = set_time_format,
};

static int gui_port_sysval_settings_init(void)
{
    gui_sysval_adapter_t *const adapters[] = {
        &language_adapter,
        &time_format_adapter,
        &brightness_adapter,
        &screen_timeout_adapter,
        &distance_unit_adapter,
        &weight_unit_adapter,
        &profile_height_adapter,
        &profile_weight_adapter,
        &profile_age_adapter,
        &profile_sex_adapter,
        &profile_revision_adapter,
    };
    return gui_port_sysval_register_adapters(
        adapters, sizeof(adapters) / sizeof(adapters[0]));
}

GUI_INIT_DEVICE_EXPORT(gui_port_sysval_settings_init);
