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
 * The 0x900 range is intentionally left blank as a placeholder for a
 * future OTA module (out of scope for the current skeleton).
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
    EVT_TIME_TICK_1MIN       = 0x0304, /* payload: uint32_t sec, at wall-clock :00 of each minute */

    /* Setting (0x400~) */
    EVT_SETTING_CHANGED      = 0x0400, /* payload: uint8_t setting key id */

    /* Health (0x500~) */
    EVT_HEALTH_STEPS_UPDATED = 0x0500, /* payload: uint32_t steps */
    /* Published on any health state change (HR value, wear, reading status,
     * sensor state); payload is the current valid bpm, 0 when none. */
    EVT_HEALTH_HR_UPDATED    = 0x0501, /* payload: uint8_t  bpm (0 = invalid) */
    EVT_HEALTH_SPO2_UPDATED  = 0x0502, /* payload: uint8_t  percent */
    EVT_HEALTH_ALERT         = 0x0503, /* payload: uint8_t[3]
                                        *   [0] 0x02 setting key (0x41 HR,
                                        *       0x51 SpO2)
                                        *   [1] 1 = high threshold, 0 = low
                                        *   [2] measured value */
    /* Workout session (app_workout.h). UPDATED is state, metric, candidate or
     * setting news; ENDED asks app_health to store the summary; SAVED follows
     * once it has, or has refused to. */
    EVT_WORKOUT_UPDATED      = 0x0504, /* payload: uint8_t APP_WORKOUT_CHANGE_* */
    EVT_WORKOUT_ENDED        = 0x0505, /* payload: app_workout_end_t */
    EVT_WORKOUT_SAVED        = 0x0506, /* payload: app_workout_end_t */
    /* Stored nights, or whether the wearer is asleep, changed; read them with
     * app_health_sleep_today(). */
    EVT_HEALTH_SLEEP_UPDATED = 0x0507, /* payload: uint8_t 1 = asleep now */

    /* Media (0x600~) */
    EVT_MEDIA_STATE_CHANGED  = 0x0600, /* payload: uint8_t (app_media_state_t) */
    EVT_MEDIA_METADATA       = 0x0601, /* payload: none, read via app_media_track_*() */
    EVT_MEDIA_VOLUME_CHANGED = 0x0602, /* payload: uint8_t percent */

    /* Phone (0x700~) */
    EVT_PHONE_STATE_CHANGED  = 0x0700, /* payload: uint8_t state value,
                                        *   see EVT_PHONE_STATE_* below */
    EVT_PHONE_RING           = 0x0701, /* payload: none, emitted once per new incoming call */
    EVT_PHONE_NUMBER_CHANGED = 0x0702, /* payload: none, read via app_phone_peer_number() */
    EVT_PHONE_MUTED_CHANGED  = 0x0703, /* payload: bool */
    EVT_PHONE_ROUTE_CHANGED  = 0x0704, /* payload: bool, true = watch audio */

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
    EVT_BIND_CONFIRM_REQUEST = 0x0A02, /* payload: uint8_t, 1 = super bind */
    EVT_BIND_CONFIRM_CLEARED = 0x0A03, /* payload: none */
    EVT_BIND_USER_RESPONSE   = 0x0A04, /* payload: uint8_t, 1 = accept, 0 = reject */
    EVT_BIND_CONFIRM_TIMEOUT = 0x0A05, /* payload: uint8_t pending generation */

    /* Haptic / health on-demand requests (0xB00~) */
    EVT_HAPTIC_REQUEST       = 0x0B00, /* payload: uint32_t packed
                                        *   [7:0]   action  (APP_HAPTIC_REQ_*)
                                        *   [15:8]  strength percent
                                        *   [31:16] duration_ms (pulse only) */
    EVT_HEALTH_MEASURE_REQ   = 0x0B01, /* payload: uint8_t (EVT_HEALTH_REQ_*) */
    EVT_POWER_VOLTAGE_REQ    = 0x0B02, /* payload: none */
    EVT_POWER_VOLTAGE_RSP    = 0x0B03, /* payload: int16_t millivolts */
    EVT_VOICE_PROMPT_REQ     = 0x0B04, /* payload: uint16_t packed
                                        *   [7:0] index, [15:8] language */
    EVT_VOICE_PROMPT_RSP     = 0x0B05, /* payload: uint8_t success */

    /* Record (0xC00~) */
    EVT_RECORD_START_REQ     = 0x0C00, /* payload: none */
    EVT_RECORD_STOP_REQ      = 0x0C01, /* payload: uint8_t reason (app_record_stop_reason_t) */
    EVT_RECORD_STARTED       = 0x0C02, /* payload: none */
    EVT_RECORD_STOPPED       = 0x0C03, /* payload: uint8_t reason (app_record_stop_reason_t) */

    /* God mode / privileged operations (0xD00~)
     *
     * The protocol layer owns the session buffer. It publishes END with
     * [const uint8_t *buf][uint32_t size]; app_god validates/writes the
     * buffer and publishes DONE with [const uint8_t *buf][uint8_t status].
     * The protocol layer frees the buffer after DONE.
     */
    EVT_GOD_SYSTEM_CONFIG_UPDATE_END  = 0x0D00, /* payload: buf + size */
    EVT_GOD_SYSTEM_CONFIG_UPDATE_DONE = 0x0D01, /* payload: buf + status */

    /* KWS (0xE00~) */
    EVT_KWS_WAKE             = 0x0E00, /* payload: uint8_t score percent */

    /* VAD (0xF00~) */
    EVT_VAD_ACTIVITY         = 0x0F00, /* payload: uint8_t, 0 = idle, 1 = voice */

    /* Audio lifecycle (0x1000~) */
    EVT_AUDIO_READY          = 0x1000, /* payload: none */

    /* Health data service (0x1100~)
     *
     * The L2 protocol reads sport history and today's rollup through these
     * instead of calling app_health. The response carries at most one
     * 18-byte pedometer record; the consumer keeps the cursor by asking for
     * the next record.
     */
    EVT_HEALTH_DATA_REQ      = 0x1100, /* payload: uint8_t[1..2]
                                        *   [0] op (EVT_HEALTH_OP_*)
                                        *   [1] app_health_domain_t (COUNT/NEXT/
                                        *       COMMIT; omitted means PEDO) */
    EVT_HEALTH_DATA_RSP      = 0x1101, /* payload: uint8_t[28]
                                        *   [0]      op
                                        *   [1:2]    status, int16
                                        *   [3:6]    count, uint32
                                        *   [7]      length of data
                                        *   [8:25]   18-byte pedometer record,
                                        *            or for TODAY:
                                        *            [8:11] steps, [12:15] distance_m,
                                        *            [16:19] calories_dkcal,
                                        *            [20:21] active_minutes,
                                        *            [22] latest hr bpm (0xFF none),
                                        *            [23:26] latest hr ts (UINT32_MAX none) */
    EVT_HEALTH_SYNC_STATUS   = 0x1102, /* payload: uint8_t sync state */
    EVT_HEALTH_SYNC_TIMEOUT  = 0x1103, /* payload: uint8_t ack generation
                                        *  (internal 0x42 wait timeout) */

    /* IMU debug stream (0x1200~)
     *
     * health_worker publishes one frame per drained gsensor sample. The
     * payload is int16_t[6]: accel x/y/z in 512 LSB/g, gyro x/y/z in
     * 8.75 mdps/LSB. The watch board's SC7A20-A is a 3-axis part, so the
     * gyro axes are reported as zero until a 6-axis sensor is fitted.
     */
    EVT_IMU_SAMPLE           = 0x1200, /* payload: int16_t[6] */

    /* Device control (0x1300~)
     *
     * The L2 0x02/0x34 handler arms a one-shot delay and publishes this from
     * the timer ISR. Storage cleanup and reset/power-off then run on app_task,
     * never on the protocol handler task and never in ISR context.
     */
    EVT_DEVICE_CONTROL_EXECUTE = 0x1300, /* payload: uint8_t action */

    /* L2 0x04 notification / interaction (0x1400~)
     *
     * The 0x04 handler arms a find-watch timeout and publishes this from the
     * timer ISR. Stopping the vibration and sending 0x31 then run on app_task.
     */
    EVT_NOTIFY_FIND_WATCH_TIMEOUT = 0x1400, /* payload: none */

    /* L2 0x11 measurement (0x1500~)
     *
     * The 0x11 handler runs a 1 Hz tick timer while a measurement is active
     * and publishes this from the timer ISR. The app_task subscriber pushes
     * the realtime key (0x06 for spot heart rate, 0x29 for continuous HR).
     */
    EVT_MEASURE_TICK = 0x1500, /* payload: none */
};

#ifdef __cplusplus
}
#endif

#endif /* __APP_EVENT_DEFS_H__ */
