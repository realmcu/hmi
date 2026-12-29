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

#ifdef __cplusplus
}
#endif

#endif /* __APP_EVENT_VALUES_H__ */
