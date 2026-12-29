#ifndef _APP_BLE_CTRL_H_
#define _APP_BLE_CTRL_H_

#include <stdbool.h>
#include <stdint.h>

/* Register the private HMI service (runs inside bt_task). */
void app_ble_ctrl_init(void);

/* Connection tracking, driven by the GAP message handler. */
void app_ble_ctrl_set_connection(uint8_t conn_id, bool connected);
bool app_ble_ctrl_is_connected(void);
/** Request a disconnect of the active BLE control link. */
bool app_ble_ctrl_disconnect(void);

/* Transport for honey_protocol: send chunks over EVENT notifications,
 * receive CMD writes as one byte stream. app_ble_ctrl_send() only queues the
 * bytes: profile_server may only be called from the BT task, so the actual
 * notify runs in app_ble_ctrl_tx_pump() there. */
int app_ble_ctrl_send(const uint8_t *data, uint16_t len);
int app_ble_ctrl_receive(uint8_t *data, uint16_t max_len);

/* Drain the TX queue as EVENT notifications (BT task context only). */
void app_ble_ctrl_tx_pump(void);

#endif /* _APP_BLE_CTRL_H_ */
