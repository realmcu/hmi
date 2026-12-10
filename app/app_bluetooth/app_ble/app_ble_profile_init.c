/*
 * app_ble_profile_init.c
 *
 * GATT services of the app layer on the RTL8762D. The watch registered its
 * services through the RTL87x3G gatt_svc framework; here the private HMI
 * service uses the SDK profile server, and the NUS / OTA services are still to
 * be ported.
 */
#include <profile_server.h>
#include <trace.h>

#include "app_ble_ctrl.h"
#include "app_ble_profile_init.h"

void app_ble_profile_init(void)
{
    server_init(1);             /* one custom service */
    app_ble_ctrl_init();

    APP_PRINT_INFO0("app_ble_profile_init: HMI service registered");
}
