/*
 * app_ble_profile_init.c
 *
 * GATT services of the app layer. The watch registers its services through the
 * RTL87x3G gatt_svc framework; the RTL8762D SDK uses profile_server, so the
 * services (app_ble_ctrl, app_ble_nus, OTA) are still to be ported. Until then
 * this only reports that no service is registered.
 */
#include <trace.h>

#include "app_ble_profile_init.h"

void app_ble_profile_init(void)
{
    APP_PRINT_INFO0("app_ble_profile_init: no GATT service registered yet");
}
