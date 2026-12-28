#ifndef APP_UI_SYSVAL_H
#define APP_UI_SYSVAL_H

#include "app_module.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern const app_module_t app_ui_sysval_module;

bool app_ui_sysval_get_battery(uint8_t *percent);
bool app_ui_sysval_get_charging(bool *charging);
bool app_ui_sysval_get_connected(bool *connected);
void app_ui_sysval_publish_all(void);
void app_ui_sysval_publish_health_sync(void);
void app_ui_sysval_publish_user_settings(void);

#ifdef __cplusplus
}
#endif

#endif
