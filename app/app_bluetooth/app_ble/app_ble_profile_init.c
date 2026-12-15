/*
 * app_ble_profile_init.c
 *
 * GATT services of the app layer on the RTL8762D. The watch registered its
 * services through the RTL87x3G gatt_svc framework; here the private HMI and
 * the SDK normal-OTA/DFU services share the SDK profile server.
 */
#include <profile_server.h>
#include <trace.h>

#include "app_ble_ctrl.h"
#include "app_ble_profile_init.h"
#include "app_ota.h"

void app_ble_profile_init(void)
{
    server_init(3);             /* HMI + SDK DFU + SDK OTA info services */
    app_ble_ctrl_init();
    (void)app_ota_init();

    APP_PRINT_INFO0("app_ble_profile_init: HMI and OTA services registered");
}
