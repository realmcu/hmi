#ifndef APP_UI_SYSVAL_H
#define APP_UI_SYSVAL_H

#include "app_module.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern const app_module_t app_ui_sysval_module;

#define APP_UI_SYSVAL_STEP_TARGET_DEFAULT    10000
#define APP_UI_SYSVAL_CALORIE_TARGET_DEFAULT 500

/* Sensor / reading state keys not defined in HoneyGUI's gui_sysval_keys.h. */
#define APP_UI_SYSVAL_KEY_SENSOR_ACCELEROMETER_STATE "sensor/accelerometer/state"
#define APP_UI_SYSVAL_KEY_SENSOR_PPG_STATE           "sensor/ppg/state"
#define APP_UI_SYSVAL_KEY_HEALTH_HEART_RATE_STATUS   "health/heart_rate/status"
#define APP_UI_SYSVAL_KEY_HEALTH_SPO2_STATUS         "health/spo2/status"

/* Multi-domain history sync overview. Per-domain keys follow
 * APP_UI_SYSVAL_KEY_HEALTH_SYNC_DOMAIN(domain, field) with domains
 * pedo / sleep / hr / spo2 and fields pending, confirmed, resume,
 * last_success, waiting_ack, complete, transfer_first, transfer_last,
 * retained_first, retained_last.
 */
#define APP_UI_SYSVAL_KEY_HEALTH_SYNC_STATE     "health/sync/state"
#define APP_UI_SYSVAL_KEY_HEALTH_SYNC_REASON    "health/sync/reason"
#define APP_UI_SYSVAL_KEY_HEALTH_SYNC_RETRYABLE "health/sync/retryable"
#define APP_UI_SYSVAL_KEY_HEALTH_SYNC_RETRY     "health/sync/retry"
#define APP_UI_SYSVAL_KEY_HEALTH_SYNC_TOTAL     "health/sync/total"
#define APP_UI_SYSVAL_KEY_HEALTH_SYNC_SENT      "health/sync/sent"
#define APP_UI_SYSVAL_KEY_HEALTH_SYNC_DOMAIN(domain, field) \
    "health/sync/" domain "/" field

bool app_ui_sysval_get_battery(uint8_t *percent);
bool app_ui_sysval_get_charging(bool *charging);
bool app_ui_sysval_get_connected(bool *connected);
void app_ui_sysval_publish_all(void);
void app_ui_sysval_publish_health_sync(void);

#ifdef __cplusplus
}
#endif

#endif
