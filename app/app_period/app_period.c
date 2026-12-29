/*
 * app_period.c — wall-clock boundary events.
 *
 * Holds the firmware's only descriptor on the POSIX RTC device (/dev/rtc0);
 * everyone else reads and sets the time through app_period_now/set(). It also
 * listens to the RTC 1 Hz update callback and publishes the 15-minute and day
 * boundaries, so consumers never re-derive them.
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
#include <os_sync.h>
#include <os_timer.h>

APP_LOG_MODULE_REGISTER(app_period);

#define APP_PERIOD_TICK_STEP_SEC  (APP_PERIOD_TICK_MIN_STEP * 60u)
#define APP_PERIOD_RTC_PATH       "/dev/rtc0"
#define APP_PERIOD_DIAG_LOG_SEC   10u
#define APP_PERIOD_DIAG_TIMER_ID  0x31u

static posix_fd_t s_rtc_fd = POSIX_FD_NULL;
static void *s_diag_timer;

/* Storage and settings may ask for the time before this module starts, from
 * different tasks, so whoever comes first opens the device. */
static posix_fd_t rtc_fd_get(void)
{
    if (s_rtc_fd != POSIX_FD_NULL || posix_port_in_isr())
    {
        return s_rtc_fd;
    }

    (void)posix_port_init_all();
    posix_fd_t fd = posix_open(APP_PERIOD_RTC_PATH);
    if (fd == POSIX_FD_NULL)
    {
        APP_LOGE("open %s failed", TRACE_STRING(APP_PERIOD_RTC_PATH));
        return POSIX_FD_NULL;
    }

    const uint32_t lock = os_lock();
    const bool lost_race = s_rtc_fd != POSIX_FD_NULL;
    if (!lost_race)
    {
        s_rtc_fd = fd;
    }
    os_unlock(lock);
    if (lost_race)
    {
        (void)posix_close(fd);
    }
    return s_rtc_fd;
}

/* Also runs from the RTC 1 Hz callback (ISR context). */
uint32_t app_period_now(void)
{
    uint32_t sec = 0u;
    posix_fd_t fd = rtc_fd_get();

    if (fd == POSIX_FD_NULL ||
        posix_ioctl(fd, POSIX_RTC_IOCTL_GET_EPOCH, &sec) != POSIX_OK)
    {
        return 0u;
    }
    return sec;
}

int app_period_set(uint32_t sec)
{
    posix_fd_t fd = rtc_fd_get();

    if (fd == POSIX_FD_NULL ||
        posix_ioctl(fd, POSIX_RTC_IOCTL_SET_EPOCH, &sec) != POSIX_OK)
    {
        return -1;
    }
    return 0;
}

static void app_period_diag_cb(void *timer)
{
    (void)timer;
    uint32_t now = app_period_now();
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

static void rtc_second_cb(posix_fd_t fd, void *arg)
{
    (void)fd;
    (void)arg;

    uint32_t now = app_period_now();
    if (now == 0u)
    {
        return;
    }

    if ((now % 86400u) == 0u)
    {
        (void)app_event_publish_isr(EVT_TIME_DAY_CHANGED, &now, sizeof now);
    }

    if ((now % APP_PERIOD_TICK_STEP_SEC) == 0u)
    {
        (void)app_event_publish_isr(EVT_TIME_TICK_15MIN, &now, sizeof now);
    }

    if ((now % 60u) == 0u)
    {
        (void)app_event_publish_isr(EVT_TIME_TICK_1MIN, &now, sizeof now);
    }
}

static int tick_start(void)
{
    posix_fd_t fd = rtc_fd_get();
    if (fd == POSIX_FD_NULL)
    {
        APP_LOGE("boundary events disabled");
        return -1;
    }

    posix_rtc_update_t u = { .callback = rtc_second_cb, .arg = NULL };
    int rc = posix_ioctl(fd, POSIX_RTC_IOCTL_SET_UPDATE_CB, &u);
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
