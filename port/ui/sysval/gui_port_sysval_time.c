/*
 * Date and time sysval adapters.
 */

#include "app_log.h"
#if __has_include("app_health.h")
#include "app_health.h"
#define SYSVAL_HAVE_HEALTH 1
#else
#define SYSVAL_HAVE_HEALTH 0
#endif

#include "posix.h"
#include "posix_port.h"
#include "ioctls/posix_ioctl_rtc.h"

#include <time.h>

#include "gui_components_init.h"
#include "gui_port_sysval_common.h"
#include "gui_sysval_keys.h"

APP_LOG_MODULE_REGISTER(sysval_time);

static posix_fd_t s_rtc_fd = POSIX_FD_NULL;

/* Wall clock seconds from the POSIX RTC device; 0 when unreadable. */
static uint32_t rtc_now(void)
{
    if (s_rtc_fd == POSIX_FD_NULL)
    {
        (void)posix_port_init_all();
        s_rtc_fd = posix_open("/dev/rtc0");
    }

    uint32_t sec = 0u;
    if (s_rtc_fd == POSIX_FD_NULL ||
        posix_ioctl(s_rtc_fd, POSIX_RTC_IOCTL_GET_EPOCH, &sec) != POSIX_OK)
    {
        return 0u;
    }
    return sec;
}

static bool epoch_to_calendar(uint32_t sec, struct tm *out)
{
    time_t when = (time_t)sec;
    return gmtime_r(&when, out) != NULL;
}

static void get_date(gui_sysval_request_t *request)
{
    uint32_t now = rtc_now();
    if (now == 0u)
    {
        gui_port_sysval_respond_error(request);
        return;
    }

    struct tm calendar;
    if (!epoch_to_calendar(now, &calendar))
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    int32_t date = (calendar.tm_year + 1900) * 10000 +
                   (calendar.tm_mon + 1) * 100 + calendar.tm_mday;
    APP_LOGI("GUI get_date now=%u calendar=%04d-%02d-%02d -> %d",
             (unsigned)now, calendar.tm_year + 1900, calendar.tm_mon + 1,
             calendar.tm_mday, (int)date);
    gui_port_sysval_respond_int(request, date);
}

static void get_time(gui_sysval_request_t *request)
{
    uint32_t now = rtc_now();
    if (now == 0u)
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    struct tm calendar;
    if (!epoch_to_calendar(now, &calendar))
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    int32_t seconds_since_midnight = (int32_t)(now % 86400u);
    static uint32_t last_log_bucket = UINT32_MAX;
    uint32_t log_bucket = now / 10u;
    if (log_bucket != last_log_bucket)
    {
        last_log_bucket = log_bucket;
        APP_LOGI("GUI get_time now=%u calendar=%04d-%02d-%02d %02d:%02d:%02d "
                 "-> %d",
                 (unsigned)now, calendar.tm_year + 1900, calendar.tm_mon + 1,
                 calendar.tm_mday, calendar.tm_hour, calendar.tm_min,
                 calendar.tm_sec, (int)seconds_since_midnight);
    }
    gui_port_sysval_respond_int(request, seconds_since_midnight);
}

static void get_time_synced(gui_sysval_request_t *request)
{
#if SYSVAL_HAVE_HEALTH
    gui_port_sysval_respond_bool(request, app_health_time_synced());
#else
    gui_port_sysval_respond_error(request);
#endif
}

static gui_sysval_adapter_t time_synced_adapter = {
    .key = GUI_SYSVAL_KEY_SYSTEM_TIME_SYNCED,
    .type = GUI_SYSVAL_TYPE_BOOL,
    .get_request = get_time_synced,
};

static gui_sysval_adapter_t date_adapter = {
    .key = GUI_SYSVAL_KEY_SYSTEM_DATE,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_date,
};

static gui_sysval_adapter_t time_adapter = {
    .key = GUI_SYSVAL_KEY_SYSTEM_TIME,
    .type = GUI_SYSVAL_TYPE_INT,
    .get_request = get_time,
};

static int gui_port_sysval_time_init(void)
{
    gui_sysval_adapter_t *const adapters[] = {
        &date_adapter,
        &time_adapter,
        &time_synced_adapter,
    };
    return gui_port_sysval_register_adapters(
        adapters, sizeof(adapters) / sizeof(adapters[0]));
}

GUI_INIT_DEVICE_EXPORT(gui_port_sysval_time_init);
