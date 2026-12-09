#ifndef APP_EVENT_H
#define APP_EVENT_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * App-layer publish/subscribe bus.
 *
 * delivery is asynchronous: publish copies the payload into the queue and
 * returns, every matching subscriber runs later on the app task, serially.
 * Callbacks therefore must not block, and the payload pointer is only valid
 * for the duration of the callback.
 */
#define APP_EVENT_MAX_PAYLOAD   32u
#define APP_EVENT_MAX_SUBS      16u

typedef uint16_t app_event_id_t;

typedef void (*app_event_cb_t)(app_event_id_t id, const void *payload,
                               uint16_t len, void *user);

/* Create the event queue. Called by app_core_init(), not by modules. */
bool app_event_bus_init(void);

/* Subscribe from module init() only; false when the table is full. */
bool app_event_subscribe(app_event_id_t id, app_event_cb_t cb, void *user);

/* Copy the payload into the queue; rejects payloads above the max size. */
bool app_event_publish(app_event_id_t id, const void *payload, uint16_t len);

/* Never returns; runs the dispatch loop on the app task. */
void app_event_dispatch_forever(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_EVENT_H */
