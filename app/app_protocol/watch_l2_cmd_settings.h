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
#define WATCH_L2_SET_HEALTH_DISPLAY 0x25u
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
