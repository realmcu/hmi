#ifndef __APP_EVENT_VALUES_H__
#define __APP_EVENT_VALUES_H__

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file  app_event_values.h
 * @brief Event payload values.
 *
 * Wire values: what publishers put in the payload and what subscribers
 * decode. Kept apart from the event id list in app_event_defs.h so the id
 * vocabulary stays stable while payload value sets evolve.
 *
 * Module headers alias these into their own APP_* names, so each number has
 * exactly one definition.
 */

/* EVT_HEALTH_MEASURE_REQ payload. */
#define EVT_HEALTH_REQ_HR_START     1u
#define EVT_HEALTH_REQ_HR_STOP      2u

/* EVT_HEALTH_DATA_REQ payload (op). */
#define EVT_HEALTH_OP_RESET         0u
#define EVT_HEALTH_OP_COUNT         1u
#define EVT_HEALTH_OP_NEXT          2u
#define EVT_HEALTH_OP_COMMIT        3u
#define EVT_HEALTH_OP_TODAY         4u

/* EVT_HAPTIC_REQUEST action values ([7:0] of the packed payload). */
#define EVT_HAPTIC_REQ_START        1u
#define EVT_HAPTIC_REQ_STOP         2u
#define EVT_HAPTIC_REQ_PULSE        3u

/* EVT_GOD_SYSTEM_CONFIG_UPDATE_DONE status (last payload byte). */
#define EVT_GOD_STATUS_OK              0u
#define EVT_GOD_STATUS_BUSY            1u
#define EVT_GOD_STATUS_INVALID_SIZE    2u
#define EVT_GOD_STATUS_BAD_SEQ         3u
#define EVT_GOD_STATUS_INCOMPLETE      4u
#define EVT_GOD_STATUS_CRC_MISMATCH    5u
#define EVT_GOD_STATUS_NO_SESSION      6u
#define EVT_GOD_STATUS_INVALID_IMAGE   7u
#define EVT_GOD_STATUS_NO_MEMORY       8u
#define EVT_GOD_STATUS_WRITE_FAIL      9u
#define EVT_GOD_STATUS_VERIFY_FAIL     10u
#define EVT_GOD_STATUS_UNSUPPORTED_OP  11u

/* EVT_RECORD_STOP_REQ / EVT_RECORD_STOPPED reason values. */
#define EVT_RECORD_STOP_COMPLETED            0u
#define EVT_RECORD_STOP_CANCELLED_BY_PHONE   1u
#define EVT_RECORD_STOP_AUDIO_ERROR          2u
#define EVT_RECORD_STOP_TRANSPORT_ERROR      3u
#define EVT_RECORD_STOP_REQUEST_REJECTED     4u

/* EVT_PHONE_STATE_CHANGED payload values (app_bt_phone_state_t order). */
#define EVT_PHONE_STATE_DISCONNECTED   0u
#define EVT_PHONE_STATE_IDLE           1u
#define EVT_PHONE_STATE_INCOMING       2u
#define EVT_PHONE_STATE_DIALING        3u
#define EVT_PHONE_STATE_ACTIVE         4u

#ifdef __cplusplus
}
#endif

#endif /* __APP_EVENT_VALUES_H__ */
