#ifndef __APP_EVENT_DEFS_H__
#define __APP_EVENT_DEFS_H__

#include <stdint.h>
#include <stdbool.h>
#include "app_event_values.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file  app_event_defs.h
 * @brief Cross-module event id vocabulary.
 *
 * Convention: event ids are partitioned by owning module in 0x100 chunks
 * so a numeric id points to its source at a glance. Payloads that don't
 * fit @c APP_EVENT_MAX_PAYLOAD (32 bytes) are exposed via getters on the
 * owning module.
 *
 * Payloads are scalars or fixed raw-byte layouts documented next to the
 * event id: no struct or enum type is shared between modules. Publishers
 * memcpy their fields into the payload, subscribers decode them with the
 * documented offsets.
 *
 * Ranges used by the watch project but absent on this BLE-only, screenless,
 * audio-less product are intentionally left unused: 0x600 media, 0x700
 * phone, 0x800 notify, 0xC00 record, 0xE00 KWS, 0xF00 VAD and 0x1000 audio.
 * The 0x900 range remains a placeholder for a future OTA event.
 */

enum
{
    /* BLE (0x100~) */
    EVT_BLE_CONNECTED        = 0x0100, /* payload: none */
    EVT_BLE_DISCONNECTED     = 0x0101, /* payload: none */
    EVT_BLE_CONN_PARAM       = 0x0102, /* payload: uint16_t[4]
                                        *   [0] interval (1.25 ms units)
                                        *   [1] latency
                                        *   [2] supervision timeout (10 ms units)
                                        *   [3] ATT MTU size */

    /* Power (0x200~) */
    EVT_POWER_LEVEL          = 0x0200, /* payload: uint8_t percent */
    EVT_POWER_LOW            = 0x0201, /* payload: none, edge-triggered when crossing low threshold */
    EVT_POWER_CHARGING       = 0x0202, /* payload: uint8_t, 0 = discharging, 1 = charging */

    /* Time (0x300~)
     *
     * Tick events fire on wall-clock boundaries: the payload is wall
     * clock seconds (1970 epoch), which IS the moment the watch face
     * shows. The value flows through this path unchanged.
     */
    EVT_TIME_SYNCED          = 0x0300, /* payload: uint32_t wall clock seconds */
    /* 0x0301 was a per-minute demo tick; retired with the app_time skeleton.
     * Left unused rather than reassigned so old logs stay unambiguous. */
    /* Both carry uint32_t wall clock seconds. The value is the boundary
     * itself, not the moment of delivery — dispatch goes through the
     * queue, so a subscriber may run a few ms late and must timestamp data
     * with this value rather than re-reading the clock. */
    EVT_TIME_TICK_15MIN      = 0x0302, /* payload: uint32_t sec, at wall-clock :00/:15/:30/:45 */
    EVT_TIME_DAY_CHANGED     = 0x0303, /* payload: uint32_t sec, at wall-clock midnight */

    /* Setting (0x400~) */
    EVT_SETTING_CHANGED      = 0x0400, /* payload: uint8_t setting key id */

    /* Health (0x500~) */
    EVT_HEALTH_STEPS_UPDATED = 0x0500, /* payload: uint32_t steps */
    EVT_HEALTH_HR_UPDATED    = 0x0501, /* payload: uint8_t  bpm */
    EVT_HEALTH_SPO2_UPDATED  = 0x0502, /* payload: uint8_t  percent */

    /* Notify (0x800~) */
    EVT_NOTIFY_NEW           = 0x0800, /* payload: uint32_t id, details via app_notify_get() */
    EVT_NOTIFY_REMOVED       = 0x0801, /* payload: uint32_t id */
    EVT_NOTIFY_CLEARED       = 0x0802, /* payload: none */

    /* 0x900~ reserved for future OTA */

    /* User binding / login (0xA00~)
     *
     * Published by the L2 protocol layer once the phone has completed the
     * bind handshake (EVT_USER_BOUND) or explicitly asked the watch to
     * forget the account (EVT_USER_UNBOUND). Neither event carries the
     * user ID in the payload — subscribers that need it read it from the
     * KVDB via app_setting. Keeping the wire narrow lets us stay well
     * under APP_EVENT_MAX_PAYLOAD (32B).
     */
    EVT_USER_BOUND           = 0x0A00, /* payload: none */
    EVT_USER_UNBOUND         = 0x0A01, /* payload: none */

    /* Haptic / health on-demand requests (0xB00~) */
    EVT_HAPTIC_REQUEST       = 0x0B00, /* payload: uint32_t packed
                                        *   [7:0]   action  (APP_HAPTIC_REQ_*)
                                        *   [15:8]  strength percent
                                        *   [31:16] duration_ms (pulse only) */
    EVT_HEALTH_MEASURE_REQ   = 0x0B01, /* payload: uint8_t (EVT_HEALTH_REQ_*) */
    EVT_POWER_VOLTAGE_REQ    = 0x0B02, /* payload: none */
    EVT_POWER_VOLTAGE_RSP    = 0x0B03, /* payload: int16_t millivolts */
    /* God mode / privileged operations (0xD00~)
     *
     * The protocol layer owns the session buffer. It publishes END with
     * [const uint8_t *buf][uint32_t size]; app_god validates/writes the
     * buffer and publishes DONE with [const uint8_t *buf][uint8_t status].
     * The protocol layer frees the buffer after DONE.
     */
    EVT_GOD_SYSTEM_CONFIG_UPDATE_END  = 0x0D00, /* payload: buf + size */
    EVT_GOD_SYSTEM_CONFIG_UPDATE_DONE = 0x0D01, /* payload: buf + status (EVT_GOD_STATUS_*) */

    /* Audio lifecycle (0x1000~) */
    EVT_AUDIO_READY          = 0x1000, /* payload: none */

    /* Health data service (0x1100~)
     *
     * The L2 protocol reads sport history and today's rollup through these
     * instead of calling app_health. The response carries at most one
     * 18-byte pedometer record; the consumer keeps the cursor by asking for
     * the next record.
     */
    EVT_HEALTH_DATA_REQ      = 0x1100, /* payload: uint8_t op (EVT_HEALTH_OP_*) */
    EVT_HEALTH_DATA_RSP      = 0x1101, /* payload: uint8_t[26]
                                        *   [0]      op
                                        *   [1:2]    status, int16
                                        *   [3:6]    count, uint32
                                        *   [7]      length of data
                                        *   [8:25]   18-byte pedometer record,
                                        *            or for TODAY:
                                        *            [8:11] steps, [12:15] distance_m,
                                        *            [16:19] calories_dkcal */

    /* IMU / screenless interaction (0x1200~)
     *
     * The LSM6DSO is sampled at 26 Hz.  The sample event carries the latest
     * accelerometer and gyroscope frame; a tap on the band is the virtual key
     * of this screenless product.
     */
    EVT_IMU_SAMPLE           = 0x1200, /* payload: int16_t[6]
                                        *   [0:2] accel x,y,z, 512 LSB = 1 g
                                        *   [3:5] gyro x,y,z, 8.75 mdps/LSB */
    EVT_IMU_TAP              = 0x1201, /* payload: uint8_t, 1 = impact, 2 = double tap */
};


#ifdef __cplusplus
}
#endif

#endif /* __APP_EVENT_DEFS_H__ */
