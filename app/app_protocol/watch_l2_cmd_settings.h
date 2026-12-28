#ifndef _WATCH_L2_CMD_SETTINGS_H_
#define _WATCH_L2_CMD_SETTINGS_H_

#include "watch_l2_cmd_ids.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WATCH_L2_SET_TIME         0x01u
#define WATCH_L2_SET_PHONE_OS     0x02u
#define WATCH_L2_SET_LANGUAGE     0x03u
#define WATCH_L2_DISPLAY_FORMAT   0x04u
#define WATCH_L2_SET_POWER_SAVE   0x05u
#define WATCH_L2_SET_USER_PROFILE 0x10u
#define WATCH_L2_SET_GOAL         0x11u
#define WATCH_L2_SET_HANDEDNESS   0x12u
#define WATCH_L2_SET_FEMALE_HEALTH 0x13u
#define WATCH_L2_SET_BRIGHTNESS   0x20u
#define WATCH_L2_SET_SCREEN_TIMEOUT 0x21u
#define WATCH_L2_SET_HEALTH_DISPLAY 0x25u
#define WATCH_L2_SET_HEALTH_HR_AUTO        0x40u
#define WATCH_L2_SET_HEALTH_HR_ALERT       0x41u
#define WATCH_L2_SET_HEALTH_HRV_AUTO       0x44u
#define WATCH_L2_SET_HEALTH_HRV_ALERT      0x45u
#define WATCH_L2_SET_HEALTH_BP_AUTO        0x48u
#define WATCH_L2_SET_HEALTH_BP_ALERT       0x49u
#define WATCH_L2_SET_HEALTH_BP_UNIT        0x4Au
#define WATCH_L2_SET_HEALTH_GLUCOSE_AUTO   0x4Cu
#define WATCH_L2_SET_HEALTH_GLUCOSE_ALERT  0x4Du
#define WATCH_L2_SET_HEALTH_GLUCOSE_UNIT   0x4Eu
#define WATCH_L2_SET_HEALTH_SPO2_AUTO      0x50u
#define WATCH_L2_SET_HEALTH_SPO2_ALERT     0x51u
#define WATCH_L2_SET_HEALTH_STRESS_AUTO    0x54u
#define WATCH_L2_SET_HEALTH_STRESS_ALERT   0x55u
#define WATCH_L2_SET_HEALTH_TEMP_AUTO      0x58u
#define WATCH_L2_SET_HEALTH_TEMP_ALERT     0x59u
#define WATCH_L2_SET_HEALTH_TEMP_UNIT      0x5Au
#define WATCH_L2_SET_HEALTH_HEAT_AUTO      0x5Cu
#define WATCH_L2_DEVICE_INFO      0x30u
#define WATCH_L2_FEATURE_LIST     0x31u
#define WATCH_L2_SUPPORTED_LANGUAGES 0x33u
#define WATCH_L2_DEVICE_CONTROL   0x34u
#define WATCH_L2_SET_INTERVAL_REMINDER 0x61u
#define WATCH_L2_SET_NOTIFY_SWITCH 0x80u
#define WATCH_L2_SET_WEATHER      0x90u

#define WATCH_L2_PHONE_OS_IOS      0x01u
#define WATCH_L2_PHONE_OS_ANDROID  0x02u

#define WATCH_L2_DEVICE_CONTROL_OPCODE_SET 0x00u
#define WATCH_L2_DEVICE_CONTROL_REBOOT     0x01u
#define WATCH_L2_DEVICE_CONTROL_POWER_OFF  0x02u
#define WATCH_L2_DEVICE_CONTROL_FACTORY    0x03u

void watch_l2_settings_register(void);

/* Device -> phone settings notifications (opcode 0x03). */
bool watch_l2_settings_notify_device_info(void);
bool watch_l2_settings_notify_feature_list(void);
bool watch_l2_settings_notify_supported_languages(void);

#ifdef __cplusplus
}
#endif

#endif /* _WATCH_L2_CMD_SETTINGS_H_ */
