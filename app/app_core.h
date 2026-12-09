#ifndef APP_CORE_H
#define APP_CORE_H

#ifdef __cplusplus
extern "C" {
#endif

/* Create the event queue and the app task, then run every module init().
 * Returns 0 on success, negative on failure. */
int app_core_init(void);

/* Run every module start(), then publish APP_EVT_APP_STARTED. */
void app_core_start(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_CORE_H */
