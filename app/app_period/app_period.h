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
 * The wall clock itself lives in the POSIX RTC device (/dev/rtc0); readers
 * and writers use POSIX_RTC_IOCTL_GET/SET_EPOCH directly. This module only
 * turns the RTC 1 Hz update callback into:
 *
 *   EVT_TIME_TICK_1MIN    at every wall-clock minute (:00)
 *   EVT_TIME_TICK_15MIN   at :00/:15/:30/:45
 *   EVT_TIME_DAY_CHANGED  at midnight
 *
 * All events carry uint32_t wall clock seconds as payload.
 */
extern const app_module_t app_period_module;

#define APP_PERIOD_TICK_MIN_STEP  15u

#ifdef __cplusplus
}
#endif

#endif /* __APP_PERIOD_H__ */
