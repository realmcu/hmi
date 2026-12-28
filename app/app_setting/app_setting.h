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
#define APP_SETTING_ID_POWER_SAVE      0x05u
#define APP_SETTING_ID_USER_PROFILE    0x10u
#define APP_SETTING_ID_GOAL            0x11u
#define APP_SETTING_ID_HANDEDNESS      0x12u
#define APP_SETTING_ID_FEMALE_HEALTH   0x13u
#define APP_SETTING_ID_HEALTH_DISPLAY  0x25u
#define APP_SETTING_ID_INTERVAL        0x61u
#define APP_SETTING_ID_NOTIFY_SWITCH   0x80u
#define APP_SETTING_ID_WEATHER         0x90u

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

/* Wire payload sizes (opcode excluded) of the remaining 0x02 settings. */

/* 0x02/0x10, big endian: gender u8, birth year u16, month u8, day u8,
 * height u16 in mm, weight u16 in 0.1 kg. */
#define APP_SETTING_USER_PROFILE_LEN     9u
#define APP_SETTING_GENDER_FEMALE        0u
#define APP_SETTING_GENDER_MALE          1u
#define APP_SETTING_GOAL_LEN             14u
#define APP_SETTING_FEMALE_HEALTH_LEN    10u
#define APP_SETTING_HEALTH_DISPLAY_LEN   4u
#define APP_SETTING_INTERVAL_LEN         8u
#define APP_SETTING_INTERVAL_MAX_TYPE    3u   /* 1 sedentary, 2 drink, 3 medicine */
#define APP_SETTING_NOTIFY_SWITCH_LEN    16u
#define APP_SETTING_WEATHER_MAX_LEN      128u

/* Health types this product can display (HoneyProtocol 0x05 type codes):
 * activity 1, sleep 2, heart rate 3, SpO2 5. */
#define APP_SETTING_HEALTH_DISPLAY_SUPPORTED 0x0000002Eu

typedef struct
{
    uint32_t steps;
    uint16_t calories;
    uint16_t sleep_minutes;
    uint32_t distance_m;
    uint16_t active_minutes;
} app_setting_goal_t;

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

uint8_t app_setting_get_power_save(void);
bool app_setting_set_power_save(uint8_t enabled);

void app_setting_get_user_profile(uint8_t out[APP_SETTING_USER_PROFILE_LEN]);
bool app_setting_user_profile_valid(
    const uint8_t in[APP_SETTING_USER_PROFILE_LEN]);
bool app_setting_set_user_profile(
    const uint8_t in[APP_SETTING_USER_PROFILE_LEN]);

/* The stored profile as consumers need it. A field that was never set or is
 * implausible holds the factory default (170 cm, 65 kg, 30 years, male). */
typedef struct
{
    uint16_t height_mm;
    uint16_t weight_hg; /* 0.1 kg */
    uint8_t  age;       /* full years at the current wall-clock date */
    bool     male;
    uint16_t revision;  /* 0 = never set by the user */
} app_setting_body_profile_t;

/** Safe to call from any task. */
void app_setting_get_body_profile(app_setting_body_profile_t *profile);

/** Drop the stored profile and return to the factory default. */
void app_setting_reset_user_profile(void);

void app_setting_get_goal(app_setting_goal_t *out);
bool app_setting_goal_valid(const app_setting_goal_t *goal);
bool app_setting_set_goal(const app_setting_goal_t *goal);

uint8_t app_setting_get_handedness(void);
bool app_setting_set_handedness(uint8_t handedness);

void app_setting_get_female_health(uint8_t out[APP_SETTING_FEMALE_HEALTH_LEN]);
bool app_setting_female_health_valid(
    const uint8_t in[APP_SETTING_FEMALE_HEALTH_LEN]);
bool app_setting_set_female_health(
    const uint8_t in[APP_SETTING_FEMALE_HEALTH_LEN]);

void app_setting_get_health_display(uint8_t out[APP_SETTING_HEALTH_DISPLAY_LEN]);
bool app_setting_set_health_display(
    const uint8_t in[APP_SETTING_HEALTH_DISPLAY_LEN]);

bool app_setting_get_interval(uint8_t type,
                              uint8_t out[APP_SETTING_INTERVAL_LEN]);
bool app_setting_interval_valid(uint8_t type,
                                const uint8_t in[APP_SETTING_INTERVAL_LEN]);
bool app_setting_set_interval(uint8_t type,
                              const uint8_t in[APP_SETTING_INTERVAL_LEN]);

void app_setting_get_notify_switch(uint8_t out[APP_SETTING_NOTIFY_SWITCH_LEN]);
bool app_setting_set_notify_switch(
    const uint8_t in[APP_SETTING_NOTIFY_SWITCH_LEN]);

size_t app_setting_get_weather(uint8_t *out, size_t size);
bool app_setting_weather_valid(const uint8_t *data, size_t len);
bool app_setting_set_weather(const uint8_t *data, size_t len);
void app_setting_clear_weather(void);

extern const app_module_t app_setting_module;

#ifdef __cplusplus
}
#endif

#endif /* __APP_SETTING_H__ */
