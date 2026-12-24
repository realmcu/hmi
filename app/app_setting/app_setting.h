#ifndef __APP_SETTING_H__
#define __APP_SETTING_H__

#include "app_module.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file  app_setting.h
 * @brief Thin semantic layer over the FlashDB KV store.
 */

/* Settings key identifiers carried by EVT_SETTING_CHANGED.  The values match
 * the HoneyProtocol Command 0x02 Key numbers so protocol subscribers can map
 * the event directly to an opcode 0x03 notification. */
#define APP_SETTING_ID_LANGUAGE        0x03u
#define APP_SETTING_ID_DISPLAY_FORMAT  0x04u

/* HoneyProtocol language codes (language-codes.rst) available in this UI. */
#define APP_SETTING_LANGUAGE_ENGLISH            0x00u
#define APP_SETTING_LANGUAGE_SIMPLIFIED_CHINESE 0x01u
#define APP_SETTING_LANGUAGE_TRADITIONAL_CHINESE 0x02u
#define APP_SETTING_LANGUAGE_GERMAN             0x12u
#define APP_SETTING_DEFAULT_LANGUAGE            APP_SETTING_LANGUAGE_ENGLISH

/* HoneyProtocol 0x02/0x04 display-format field values. */
#define APP_SETTING_HOUR_FORMAT_24H     0x00u
#define APP_SETTING_HOUR_FORMAT_12H     0x01u
#define APP_SETTING_DATE_FORMAT_MM_DD   0x00u
#define APP_SETTING_DATE_FORMAT_DD_MM   0x01u
#define APP_SETTING_DISTANCE_METRIC     0x00u
#define APP_SETTING_DISTANCE_IMPERIAL   0x01u
#define APP_SETTING_WEIGHT_KG           0x00u
#define APP_SETTING_WEIGHT_LB           0x01u

/* The UI time-format view defaults to 12-hour mode; the other fields use the
 * protocol defaults (MM-DD, metric, kg). */
#define APP_SETTING_DEFAULT_HOUR_FORMAT APP_SETTING_HOUR_FORMAT_12H

typedef struct
{
    uint8_t hour_format;
    uint8_t date_format;
    uint8_t distance_unit;
    uint8_t weight_unit;
} app_setting_display_format_t;

const uint8_t *app_setting_supported_languages(size_t *count);
bool app_setting_language_supported(uint8_t language);
const char *app_setting_language_tag(uint8_t language);
uint8_t app_setting_get_language(void);
bool app_setting_set_language(uint8_t language);

void app_setting_get_display_format(app_setting_display_format_t *format);
bool app_setting_display_format_valid(
    const app_setting_display_format_t *format);
bool app_setting_set_display_format(
    const app_setting_display_format_t *format);

extern const app_module_t app_setting_module;

#ifdef __cplusplus
}
#endif

#endif /* __APP_SETTING_H__ */
