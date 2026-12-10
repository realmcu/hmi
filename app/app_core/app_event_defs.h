#ifndef __APP_EVENT_DEFS_H__
#define __APP_EVENT_DEFS_H__

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file  app_event_defs.h
 * @brief Cross-module event id enum and payload structs.
 *
 * Convention: event ids are partitioned by owning module in 0x100 chunks
 * so a numeric id points to its source at a glance. Payloads that don't
 * fit @c APP_EVENT_MAX_PAYLOAD (32 bytes) are exposed via getters on the
 * owning module — this file only holds compact structs and scalars.
 *
 * The 0x900 range is intentionally left blank as a placeholder for a
 * future OTA module (out of scope for the current skeleton).
 */

enum
{
    /* BLE (0x100~) */
    EVT_BLE_CONNECTED        = 0x0100, /* payload: app_evt_ble_connected_t */
    EVT_BLE_DISCONNECTED     = 0x0101, /* payload: app_evt_ble_disconnected_t */
    EVT_BLE_CONN_PARAM       = 0x0102, /* payload: app_evt_ble_conn_param_t */

    /* Power (0x200~) */
    EVT_POWER_LEVEL          = 0x0200, /* payload: app_evt_power_level_t */
    EVT_POWER_LOW            = 0x0201, /* payload: none, edge-triggered when crossing low threshold */
    EVT_POWER_CHARGING       = 0x0202, /* payload: app_evt_power_charging_t */

    /* Time (0x300~)
     *
     * Tick events fire on wall-clock boundaries: the payload is wall
     * clock seconds (1970 epoch), which IS the moment the watch face
     * shows. The value flows through this path unchanged.
     */
    EVT_TIME_SYNCED          = 0x0300, /* payload: app_evt_time_synced_t, wall clock has been set from phone */
    /* 0x0301 was a per-minute demo tick; retired with the app_time skeleton.
     * Left unused rather than reassigned so old logs stay unambiguous. */
    /* Both carry uint32_t wall clock seconds. The value is the boundary
     * itself, not the moment of delivery — dispatch goes through the
     * queue, so a subscriber may run a few ms late and must timestamp data
     * with this value rather than re-reading the clock. */
    EVT_TIME_TICK_15MIN      = 0x0302, /* payload: uint32_t sec, at wall-clock :00/:15/:30/:45 */
    EVT_TIME_DAY_CHANGED     = 0x0303, /* payload: uint32_t sec, at wall-clock midnight */

    /* Setting (0x400~) */
    EVT_SETTING_CHANGED      = 0x0400, /* payload: app_evt_setting_changed_t */

    /* Health (0x500~) */
    EVT_HEALTH_STEPS_UPDATED = 0x0500, /* payload: uint32_t steps */
    EVT_HEALTH_HR_UPDATED    = 0x0501, /* payload: uint8_t  bpm */
    EVT_HEALTH_SPO2_UPDATED  = 0x0502, /* payload: uint8_t  percent */

    /* Media (0x600~) */
    EVT_MEDIA_STATE_CHANGED  = 0x0600, /* payload: uint8_t (app_media_state_t) */
    EVT_MEDIA_METADATA       = 0x0601, /* payload: none, read via app_media_track_*() */
    EVT_MEDIA_VOLUME_CHANGED = 0x0602, /* payload: uint8_t percent */

    /* Phone (0x700~) */
    EVT_PHONE_STATE_CHANGED  = 0x0700, /* payload: uint8_t (app_bt_phone_state_t) */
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

    /* Haptic / health on-demand requests (0xB00~) */
    EVT_HAPTIC_REQUEST       = 0x0B00, /* payload: app_evt_haptic_request_t */
    EVT_HEALTH_MEASURE_REQ   = 0x0B01, /* payload: app_evt_health_measure_req_t */
    EVT_POWER_VOLTAGE_REQ    = 0x0B02, /* payload: none */
    EVT_POWER_VOLTAGE_RSP    = 0x0B03, /* payload: app_evt_power_voltage_rsp_t */
    EVT_VOICE_PROMPT_REQ     = 0x0B04, /* payload: app_evt_voice_prompt_req_t */
    EVT_VOICE_PROMPT_RSP     = 0x0B05, /* payload: app_evt_voice_prompt_rsp_t */

    /* Record (0xC00~) */
    EVT_RECORD_START_REQ     = 0x0C00, /* payload: none */
    EVT_RECORD_STOP_REQ      = 0x0C01, /* payload: app_evt_record_stop_t */
    EVT_RECORD_STARTED       = 0x0C02, /* payload: none */
    EVT_RECORD_STOPPED       = 0x0C03, /* payload: app_evt_record_stop_t */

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
    EVT_KWS_WAKE             = 0x0E00, /* payload: app_evt_kws_wake_t */

    /* VAD (0xF00~) */
    EVT_VAD_ACTIVITY         = 0x0F00, /* payload: app_evt_vad_activity_t */

    /* Audio lifecycle (0x1000~) */
    EVT_AUDIO_READY          = 0x1000, /* payload: none */
};

/* -------- Payload structs -------- */

typedef struct
{
    uint8_t  conn_id;      /* Realtek GAP conn_id assigned by the stack */
    uint16_t conn_handle;  /* ATT/HCI connection handle */
} app_evt_ble_connected_t;

typedef struct
{
    uint8_t  conn_id;
    uint16_t reason;       /* HCI disc_cause, e.g. HCI_ERR | HCI_ERR_REMOTE_USER_TERMINATE */
} app_evt_ble_disconnected_t;

/**
 * @brief  Latest negotiated BLE connection parameters.
 *
 * Published on every successful parameter update (initial connection and
 * subsequent GAP_MSG_LE_CONN_PARAM_UPDATE), NOT on disconnect — subscribers
 * that need "disconnected" semantics should listen to @c EVT_BLE_DISCONNECTED
 * instead of watching for zeroed params here.
 */
typedef struct
{
    uint16_t conn_interval;             /* units: 1.25 ms */
    uint16_t conn_latency;              /* slave latency  */
    uint16_t conn_supervision_timeout;  /* units: 10 ms   */
    uint16_t conn_mtu_size;             /* ATT MTU, bytes */
} app_evt_ble_conn_param_t;

typedef struct { uint8_t percent;  } app_evt_power_level_t;

typedef struct
{
    uint8_t reason;  /* app_record_stop_reason_t */
} app_evt_record_stop_t;
typedef struct { uint8_t score; } app_evt_kws_wake_t;
typedef struct { uint8_t status; } app_evt_vad_activity_t;
typedef struct { bool    charging; } app_evt_power_charging_t;

/**
 * @brief  New wall clock value published on EVT_TIME_SYNCED.
 *
 * sec is wall clock seconds (1970 epoch): the moment the watch face
 * should display. The L2 settings handler first calls app_time_set() to
 * write the RTC, then publishes this event so consumers can snap their
 * state to the new wall clock.
 */
typedef struct
{
    uint32_t sec;
} app_evt_time_synced_t;

/**
 * @brief Setting key id.
 *
 * @c EVT_SETTING_CHANGED carries a key id rather than a string pointer,
 * because event delivery is asynchronous and string ownership would be
 * awkward. Each new setting adds one enumerator here and one row in the
 * @c app_setting.c internal key-name table.
 */
typedef enum
{
    APP_SETTING_KEY_UNKNOWN = 0,
    /* Business keys added here as they land. */
} app_setting_key_id_t;

typedef struct { app_setting_key_id_t key; } app_evt_setting_changed_t;

typedef enum
{
    APP_HAPTIC_REQ_START = 1,
    APP_HAPTIC_REQ_STOP,
    APP_HAPTIC_REQ_PULSE,
} app_haptic_req_t;

typedef struct
{
    uint8_t  action;       /* app_haptic_req_t */
    uint8_t  strength;     /* percent */
    uint16_t duration_ms;  /* pulse only */
} app_evt_haptic_request_t;

typedef enum
{
    APP_HEALTH_REQ_HR_START = 1,
    APP_HEALTH_REQ_HR_STOP,
} app_health_measure_req_t;

typedef struct
{
    int16_t millivolts;
} app_evt_power_voltage_rsp_t;

typedef struct
{
    uint8_t index;
    uint8_t language;
} app_evt_voice_prompt_req_t;

typedef struct
{
    uint8_t success;
} app_evt_voice_prompt_rsp_t;

typedef enum
{
    APP_GOD_OK = 0,
    APP_GOD_BUSY,
    APP_GOD_INVALID_SIZE,
    APP_GOD_BAD_SEQ,
    APP_GOD_INCOMPLETE,
    APP_GOD_CRC_MISMATCH,
    APP_GOD_NO_SESSION,
    APP_GOD_INVALID_IMAGE,
    APP_GOD_NO_MEMORY,
    APP_GOD_WRITE_FAIL,
    APP_GOD_VERIFY_FAIL,
    APP_GOD_UNSUPPORTED_OP,
} app_god_status_t;

#ifdef __cplusplus
}
#endif

#endif /* __APP_EVENT_DEFS_H__ */
