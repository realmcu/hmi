/*
 * POSIX RTC device for the RTL8762D: /dev/rtc0.
 *
 * The RTL876x RTC is a 24-bit counter fed by a 12-bit prescaler, not a
 * calendar. This port builds a wall clock on top of it:
 *   - the counter free-runs at RTC_COUNTER_HZ (prescaler 3200-1 -> 10 Hz
 *     nominal with the internal 32 kHz clock)
 *   - SET_EPOCH anchors (base_epoch, counter) and restarts the counter
 *   - GET_EPOCH = base_epoch + counter delta / RTC_COUNTER_HZ
 *
 * The anchor lives in RAM: a cold boot loses the wall clock until the next
 * SET_EPOCH. Alarms and crystal calibration are not implemented.
 */
#include <stdbool.h>
#include <stdint.h>

#include <trace.h>
#include <os_timer.h>

#include "posix.h"
#include "ioctls/posix_ioctl_rtc.h"
#include "rtl876x_rtc.h"

#include "posix_port.h"

#define RTC_DEV_PATH            "/dev/rtc0"

/* 12-bit prescaler: counter_hz = 32 kHz / (RTC_PRESCALER + 1). */
#define RTC_PRESCALER           (3200u - 1u)
#define RTC_COUNTER_HZ          10u
#define RTC_COUNTER_MASK        0x00FFFFFFu
#define RTC_UPDATE_TIMER_ID     0x52u
#define RTC_UPDATE_PERIOD_MS    1000u

static bool     s_rtc_ready;
static bool     s_epoch_valid;
static uint32_t s_base_epoch;
static uint32_t s_base_counter;
static void    *s_update_timer;
static posix_rtc_update_t s_update;

/* The hardware RTC tick interrupt is not wired into this port; the update
 * callback is delivered from an OS timer task instead. Callback context is
 * therefore task context, not ISR. */
static void rtc_update_timer_cb(void *param)
{
    (void)param;
    if (s_update.callback != NULL)
    {
        s_update.callback(POSIX_FD_NULL, s_update.arg);
    }
}

static void rtc_hw_init(void)
{
    if (s_rtc_ready)
    {
        return;
    }

    RTC_DeInit();
    RTC_SetPrescaler(RTC_PRESCALER);
    RTC_NvCmd(ENABLE);
    RTC_ResetCounter();
    RTC_ResetPrescalerCounter();
    RTC_Cmd(ENABLE);

    s_epoch_valid = false;
    s_base_epoch  = 0u;
    s_base_counter = 0u;
    s_rtc_ready   = true;
}

static void rtc_set_epoch(uint32_t epoch)
{
    rtc_hw_init();

    RTC_ResetCounter();
    RTC_ResetPrescalerCounter();

    s_base_epoch   = epoch;
    s_base_counter = 0u;
    s_epoch_valid  = true;
}

static int rtc_get_epoch(uint32_t *out)
{
    if (!s_epoch_valid)
    {
        return POSIX_ERR_AGAIN;
    }

    rtc_hw_init();

    const uint32_t delta = (RTC_GetCounter() - s_base_counter) & RTC_COUNTER_MASK;
    *out = s_base_epoch + delta / RTC_COUNTER_HZ;
    return POSIX_OK;
}

/* ================================================================
 * Calendar helpers (proleptic Gregorian, no libc dependency)
 * ================================================================ */

static int64_t days_from_civil(int64_t y, unsigned m, unsigned d)
{
    y -= m <= 2u;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = (unsigned)(y - era * 400);
    const unsigned doy = (153u * (m + (m > 2u ? -3u : 9u)) + 2u) / 5u + d - 1u;
    const unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    return era * 146097 + (int64_t)doe - 719468;
}

static void civil_from_days(int64_t z, int *year, unsigned *month, unsigned *day)
{
    z += 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = (unsigned)(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    const int64_t y = (int64_t)yoe + era * 400;
    const unsigned doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    const unsigned mp = (5u * doy + 2u) / 153u;
    *day = doy - (153u * mp + 2u) / 5u + 1u;
    *month = mp < 10u ? mp + 3u : mp - 9u;
    *year = (int)(y + (*month <= 2u));
}

static bool calendar_to_epoch(const posix_rtc_time_t *t, uint32_t *out)
{
    if (t->year < 1970u || t->year > 2105u || t->month < 1u || t->month > 12u ||
        t->mday < 1u || t->mday > 31u || t->hour > 23u || t->minute > 59u ||
        t->second > 60u)
    {
        return false;
    }

    const int64_t days = days_from_civil((int64_t)t->year, t->month, t->mday);
    const int64_t sec  = days * 86400 + (int64_t)t->hour * 3600 +
                         (int64_t)t->minute * 60 + t->second;
    if (sec < 0 || sec > (int64_t)UINT32_MAX)
    {
        return false;
    }
    *out = (uint32_t)sec;
    return true;
}

static void epoch_to_calendar(uint32_t epoch, posix_rtc_time_t *t)
{
    const int64_t days = (int64_t)epoch / 86400;
    const uint32_t rem = (uint32_t)((int64_t)epoch % 86400);
    int year;
    unsigned month, day;

    civil_from_days(days, &year, &month, &day);

    t->year   = (uint16_t)year;
    t->month  = (uint8_t)month;
    t->mday   = (uint8_t)day;
    t->hour   = (uint8_t)(rem / 3600u);
    t->minute = (uint8_t)((rem / 60u) % 60u);
    t->second = (uint8_t)(rem % 60u);
    t->wday   = (uint8_t)((days + 4) % 7);   /* 1970-01-01 was a Thursday */
    t->yday   = 0xFFFFu;
    t->nsec   = 0u;
}

/* ================================================================
 * posix_driver_ops
 * ================================================================ */

static void *rtc_open(void *drv_data, const char *path)
{
    (void)path;
    rtc_hw_init();
    return drv_data;
}

static int rtc_close(void *drv_data, void *file_priv)
{
    (void)drv_data;
    (void)file_priv;
    return POSIX_OK;
}

static posix_ssize_t rtc_read(void *drv_data, void *file_priv,
                              void *buf, size_t count)
{
    (void)drv_data;
    (void)file_priv;
    (void)buf;
    (void)count;
    return POSIX_ERR_NOSUPP;
}

static posix_ssize_t rtc_write(void *drv_data, void *file_priv,
                               const void *buf, size_t count)
{
    (void)drv_data;
    (void)file_priv;
    (void)buf;
    (void)count;
    return POSIX_ERR_NOSUPP;
}

static int rtc_ioctl(void *drv_data, void *file_priv,
                     unsigned long cmd, void *arg)
{
    (void)drv_data;
    (void)file_priv;

    if (arg == NULL)
    {
        return POSIX_ERR_INVAL;
    }

    switch (cmd)
    {
    case POSIX_RTC_IOCTL_SET_EPOCH:
        rtc_set_epoch(*(const uint32_t *)arg);
        return POSIX_OK;

    case POSIX_RTC_IOCTL_GET_EPOCH:
        return rtc_get_epoch((uint32_t *)arg);

    case POSIX_RTC_IOCTL_SET_CALENDAR:
        {
            uint32_t epoch;
            if (!calendar_to_epoch((const posix_rtc_time_t *)arg, &epoch))
            {
                return POSIX_ERR_INVAL;
            }
            rtc_set_epoch(epoch);
            return POSIX_OK;
        }

    case POSIX_RTC_IOCTL_GET_CALENDAR:
        {
            uint32_t epoch;
            int rc = rtc_get_epoch(&epoch);
            if (rc != POSIX_OK)
            {
                return rc;
            }
            epoch_to_calendar(epoch, (posix_rtc_time_t *)arg);
            return POSIX_OK;
        }

    case POSIX_RTC_IOCTL_GET_CAPS:
        {
            posix_rtc_caps_t *caps = (posix_rtc_caps_t *)arg;
            caps->alarm_count     = 0u;
            caps->alarm_mask      = 0u;
            caps->has_update_irq  = 1u;
            caps->has_calibration = 0u;
            return POSIX_OK;
        }

    case POSIX_RTC_IOCTL_SET_UPDATE_CB:
        {
            const posix_rtc_update_t *u = (const posix_rtc_update_t *)arg;
            if (u->callback == NULL)
            {
                s_update.callback = NULL;
                s_update.arg = NULL;
                if (s_update_timer != NULL)
                {
                    (void)os_timer_stop(&s_update_timer);
                }
                return POSIX_OK;
            }

            s_update.callback = u->callback;
            s_update.arg = u->arg;
            if (s_update_timer == NULL)
            {
                if (!os_timer_create(&s_update_timer, "rtc_upd",
                                     RTC_UPDATE_TIMER_ID, RTC_UPDATE_PERIOD_MS,
                                     true, rtc_update_timer_cb))
                {
                    s_update.callback = NULL;
                    s_update.arg = NULL;
                    return POSIX_ERR_NOMEM;
                }
            }
            if (!os_timer_start(&s_update_timer))
            {
                return POSIX_ERR;
            }
            return POSIX_OK;
        }

    default:
        return POSIX_ERR_NOSUPP;
    }
}

static const posix_driver_ops_t rtc_ops =
{
    .open  = rtc_open,
    .close = rtc_close,
    .read  = rtc_read,
    .write = rtc_write,
    .ioctl = rtc_ioctl,
};

static char s_rtc_priv;
static bool s_registered;

void posix_port_rtc_init(void)
{
    if (s_registered)
    {
        return;
    }

    rtc_hw_init();

    if (posix_device_register(RTC_DEV_PATH, &rtc_ops, &s_rtc_priv) != POSIX_OK)
    {
        APP_PRINT_ERROR0("posix: rtc device register failed");
        return;
    }
    s_registered = true;
    APP_PRINT_INFO0("posix: /dev/rtc0 registered");
}
