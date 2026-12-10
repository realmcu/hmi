/*
 * Module registry of the wristband project.
 *
 * The watch keeps its own list in its own repository; this project grows its
 * own modules here, in dependency order (earlier entries init/start first).
 * Add a module by defining its app_module_t and appending it to this list.
 */
#include <stddef.h>

#include "app_module.h"

extern const app_module_t app_bluetooth_module;   /* app_bluetooth */

#ifdef WRISTBAND_WITH_BT
extern const app_module_t app_bluetooth_module;   /* app_bluetooth */
extern const app_module_t app_watch_l2_module;    /* app_protocol  */
#endif

#ifdef WRISTBAND_WITH_BT
const app_module_t *const app_module_list[] =
{
    &app_bluetooth_module,   /* stack ready before the L2 protocol */
    &app_watch_l2_module,    /* depends on the BLE stack */
};

const size_t app_module_count =
    sizeof(app_module_list) / sizeof(app_module_list[0]);
#else
const app_module_t *const app_module_list[] =
{
    &app_bluetooth_module,   /* BT task: GAP stack + advertising */
};
const size_t app_module_count =
    sizeof(app_module_list) / sizeof(app_module_list[0]);
#endif
