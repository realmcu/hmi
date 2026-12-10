#ifndef _APP_BLE_CTRL_H_
#define _APP_BLE_CTRL_H_

#include <stdbool.h>
#include <stdint.h>

/* Register the private HMI service (runs inside bt_task). */
void app_ble_ctrl_init(void);

/* Connection tracking, driven by the GAP message handler. */
void app_ble_ctrl_set_connection(uint8_t conn_id, bool connected);
bool app_ble_ctrl_is_connected(void);

/* Transport for honey_protocol: send chunks over EVENT notifications,
 * receive CMD writes as one byte stream. */
int app_ble_ctrl_send(const uint8_t *data, uint16_t len);
int app_ble_ctrl_receive(uint8_t *data, uint16_t max_len);

#endif /* _APP_BLE_CTRL_H_ */
