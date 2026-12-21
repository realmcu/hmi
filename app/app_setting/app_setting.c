/*
 * app_setting.c -- skeleton
 *
 * TODO: forward all get/set/del to FlashDB KV. Maintain a static
 *       key-name -> key id (uint8_t) mapping table; on successful
 *       set publish EVT_SETTING_CHANGED with the mapped id.
 */

#include "app_setting.h"

static int setting_init(void) { return 0; }

const app_module_t app_setting_module =
{
    .name  = "setting",
    .init  = setting_init,
};

APP_MODULE_REGISTER(app_setting_module, 30);
