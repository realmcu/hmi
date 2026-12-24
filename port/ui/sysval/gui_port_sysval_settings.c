/*
 * Language and clock-format sysval adapters backed by app_setting.
 */

#include "app_setting.h"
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
    };
    return gui_port_sysval_register_adapters(
        adapters, sizeof(adapters) / sizeof(adapters[0]));
}

GUI_INIT_DEVICE_EXPORT(gui_port_sysval_settings_init);
