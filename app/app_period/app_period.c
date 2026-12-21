/*
 * app_period.c -- wall-clock boundary events.
 *
 * The clock is not owned here: every reader and writer talks to the POSIX
 * RTC device (/dev/rtc0) through POSIX_RTC_IOCTL_GET/SET_EPOCH. This module
 * only listens to the RTC 1 Hz update callback and publishes the 15-minute
 * and day boundaries, so consumers never re-derive them.
 */

#include "app_period.h"
#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"
#include "posix.h"
#include "posix_port.h"
#include "ioctls/posix_ioctl_rtc.h"

#include <stdint.h>
#include <time.h>
#include <os_timer.h>

APP_LOG_MODULE_REGISTER(app_period);

#define APP_PERIOD_TICK_STEP_SEC  (APP_PERIOD_TICK_MIN_STEP * 60u)
#define APP_PERIOD_RTC_PATH       "/dev/rtc0"
#define APP_PERIOD_DIAG_LOG_SEC   10u
#define APP_PERIOD_DIAG_TIMER_ID  0x31u

static posix_fd_t s_rtc_fd = POSIX_FD_NULL;
static void *s_diag_timer;
static bool s_have_last_sec;
static uint32_t s_last_sec;

static uint32_t rtc_epoch_get(void)
{
    uint32_t sec = 0u;

    if (s_rtc_fd == POSIX_FD_NULL)
    {
        return 0u;
    }
    if (posix_ioctl(s_rtc_fd, POSIX_RTC_IOCTL_GET_EPOCH, &sec) != POSIX_OK)
    {
        return 0u;
    }
    return sec;
}

static void app_period_diag_cb(void *timer)
{
    (void)timer;
    uint32_t now = rtc_epoch_get();
    if (now == 0u)
    {
        APP_LOGW("period diag: RTC unreadable");
        return;
    }

    time_t when = (time_t)now;
    struct tm calendar;
    if (gmtime_r(&when, &calendar) == NULL)
    {
        return;
    }
    APP_LOGI("period diag: sec=%u calendar=%04d-%02d-%02d %02d:%02d:%02d",
             (unsigned)now, calendar.tm_year + 1900, calendar.tm_mon + 1,
             calendar.tm_mday, calendar.tm_hour, calendar.tm_min,
             calendar.tm_sec);
}

/* Runs from the RTC update callback. This port delivers the callback from a
 * timer task (not an ISR), so the normal task-context publish is safe. */
static void rtc_second_cb(posix_fd_t fd, void *arg)
{
    (void)fd;
    (void)arg;

    uint32_t now = rtc_epoch_get();
    if (now == 0u)
    {
        return;
    }

    if (!s_have_last_sec || now < s_last_sec)
    {
        s_last_sec = now;
        s_have_last_sec = true;
        return;
    }
    if (now == s_last_sec)
    {
        return;
    }

    /* The callback is driven by an OS timer, not the RTC tick itself, so
     * detect boundary crossings instead of testing now % step == 0 exactly.
     * The payload is the boundary second, as in the watch contract. */
    const uint32_t day = now / 86400u;
    if (day != s_last_sec / 86400u)
    {
        const uint32_t boundary = day * 86400u;
        (void)app_event_publish(EVT_TIME_DAY_CHANGED, &boundary,
                                sizeof(boundary));
    }

    const uint32_t tick = now / APP_PERIOD_TICK_STEP_SEC;
    if (tick != s_last_sec / APP_PERIOD_TICK_STEP_SEC)
    {
        const uint32_t boundary = tick * APP_PERIOD_TICK_STEP_SEC;
        (void)app_event_publish(EVT_TIME_TICK_15MIN, &boundary,
                                sizeof(boundary));
    }
    s_last_sec = now;
}

static int tick_start(void)
{
    (void)posix_port_init_all();
    s_rtc_fd = posix_open(APP_PERIOD_RTC_PATH);
    if (s_rtc_fd == POSIX_FD_NULL)
    {
        APP_LOGE("open %s failed; boundary events disabled",
                 TRACE_STRING(APP_PERIOD_RTC_PATH));
        return -1;
    }

    posix_rtc_update_t u = { .callback = rtc_second_cb, .arg = NULL };
    int rc = posix_ioctl(s_rtc_fd, POSIX_RTC_IOCTL_SET_UPDATE_CB, &u);
    if (rc != POSIX_OK)
    {
        APP_LOGE("RTC SET_UPDATE_CB failed rc=%d; boundary events disabled", rc);
        return -1;
    }
    return 0;
}

static int period_init(void)
{
    if (tick_start() != 0)
    {
        return 0;   /* stay loaded without boundary events */
    }

    APP_LOGI("period: %u-min boundary ticks off RTC 1Hz",
             (unsigned)APP_PERIOD_TICK_MIN_STEP);
    if (os_timer_create(&s_diag_timer, "period_diag", APP_PERIOD_DIAG_TIMER_ID,
                        APP_PERIOD_DIAG_LOG_SEC * 1000u, true,
                        app_period_diag_cb))
    {
        (void)os_timer_start(&s_diag_timer);
    }
    return 0;
}

const app_module_t app_period_module = { .name = "period", .init = period_init };

APP_MODULE_REGISTER(app_period_module, 10);
