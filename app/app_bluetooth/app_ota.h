#ifndef _APP_OTA_H_
#define _APP_OTA_H_

#include <stdbool.h>

#include "app_msg.h"
#include "profile_server.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Register the RTL8762D SDK DFU service on the application GATT server. */
bool app_ota_init(void);

/* True once the OTA-service FFD1=1 command asked for the dedicated OTA mode. */
bool app_ota_switch_requested(void);
bool app_ota_take_switch_request(void);

/* Profile callback installed through dfu_add_service(). */
T_APP_RESULT app_ota_profile_callback(T_SERVER_ID service_id, void *p_data);

#ifdef __cplusplus
}
#endif

#endif /* _APP_OTA_H_ */
