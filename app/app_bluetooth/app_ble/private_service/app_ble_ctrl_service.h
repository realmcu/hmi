#ifndef _APP_BLE_CTRL_SERVICE_H_
#define _APP_BLE_CTRL_SERVICE_H_

#include <stdbool.h>
#include <stdint.h>

/* 128-bit service UUID: 484D4953-0000-1000-8000-00805F9B34FB */
extern const uint8_t GATT_UUID128_HMI_SERVICE[16];

/* Characteristic UUIDs (vendor specific, kept clear of the OTA 0xFFDx range). */
#define BLE_UUID_HMI_CMD                0xFFC1  /* write:  peer -> device */
#define BLE_UUID_HMI_EVENT              0xFFC2  /* notify: device -> peer */
#define BLE_UUID_HMI_STATUS             0xFFC3  /* read:   device status */

#define APP_BLE_CMD_MAX_LEN             512
#define APP_BT_STATUS_MAX_LEN           32

typedef void (*app_ble_ctrl_write_cb_t)(uint8_t conn_id, uint8_t *data, uint16_t len);

/* Register the service with the GATT server; write_cb receives CMD writes. */
bool app_ble_ctrl_service_add(app_ble_ctrl_write_cb_t write_cb);

/* Notify EVENT characteristic data (no chunking here). */
bool app_ble_ctrl_service_notify(uint8_t conn_id, uint8_t *data, uint16_t len);

/* Service id assigned by the stack, 0xFF when not registered. */
uint8_t app_ble_ctrl_service_id(void);

#endif /* _APP_BLE_CTRL_SERVICE_H_ */
