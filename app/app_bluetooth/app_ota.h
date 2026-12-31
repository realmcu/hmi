#ifndef _APP_OTA_H_
#define _APP_OTA_H_

#include <stdbool.h>
#include <stdint.h>

#include "app_msg.h"
#include "profile_server.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Register the RTL8762D SDK DFU service on the application GATT server. */
bool app_ota_init(void);

/* Allow OTA only when the battery voltage is above 4000 mV. */
bool app_ota_power_ok(void);

/* True once the OTA-service FFD1=1 command asked for the dedicated OTA mode. */
bool app_ota_switch_requested(void);
bool app_ota_take_switch_request(void);

/* Guard L2 device-control actions while an OTA/DFU operation is active. */
bool app_ota_dfu_is_busy(void);
bool app_ota_mode_check(void);
bool app_ota_reset_check(void);

/* True once the in-app (silent) DFU procedure asked to activate the image.
 * The link is already dropped; the caller resets into the new image. */
bool app_ota_take_active_reset_request(uint8_t *mode);

/* Profile callback installed through dfu_add_service(). */
T_APP_RESULT app_ota_profile_callback(T_SERVER_ID service_id, void *p_data);

#ifdef __cplusplus
}
#endif

#endif /* _APP_OTA_H_ */
