#ifndef _APP_BLE_CTRL_H_
#define _APP_BLE_CTRL_H_

#ifdef __cplusplus
extern "C" {
#endif

#include <app_msg.h>
#include <gap_le.h>
#include <profile_server_ext.h>
#include <profile_client.h>

void app_ble_ctrl_init(void);
bool app_ble_ctrl_is_connected(void);
/** Request a disconnect of the active BLE control link. */
bool app_ble_ctrl_disconnect(void);
int  app_ble_ctrl_send(const uint8_t *data, uint16_t len);
int  app_ble_ctrl_receive(uint8_t *data, uint16_t max_len);

#ifdef __cplusplus
}
#endif

#endif /* _APP_BLE_CTRL_H_ */
