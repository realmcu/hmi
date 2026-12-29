#ifndef __APP_PERIOD_H__
#define __APP_PERIOD_H__

#include "app_module.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file  app_period.h
 * @brief Wall-clock boundary events.
 *
 * The wall clock itself lives in the POSIX RTC device (/dev/rtc0). This
 * module holds the only descriptor on it: open files are a small shared pool,
 * so read and set the time through app_period_now() / app_period_set() and
 * never open /dev/rtc0 elsewhere. It also turns the RTC 1 Hz callback into:
 *
 *   EVT_TIME_TICK_1MIN    at every wall-clock minute (:00)
 *   EVT_TIME_TICK_15MIN   at :00/:15/:30/:45
 *   EVT_TIME_DAY_CHANGED  at midnight
 *
 * All events carry uint32_t wall clock seconds as payload.
 */
extern const app_module_t app_period_module;

#define APP_PERIOD_TICK_MIN_STEP  15u

/** @brief Wall clock seconds, 0 when unreadable. Usable before module init. */
uint32_t app_period_now(void);

/** @brief Set the wall clock. Task context only.
 *  @return 0 on success, -1 on failure. */
int app_period_set(uint32_t sec);

#ifdef __cplusplus
}
#endif

#endif /* __APP_PERIOD_H__ */
