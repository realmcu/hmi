/* ================================================================
 * FlashDB TSDB time source -- wall-clock seconds (1970 epoch)
 *
 * Reads the current wall-clock through the posix RTC device (/dev/rtc0), converts it to Unix epoch seconds
 * and returns it to FlashDB TSDB as the timestamp. A business-side tsdb just passes this
 * function pointer to fdb_tsdb_init (see flashdb_registry.c). The device does no timezone conversion.
 *
 * Design trade-offs:
 *   - Depends only on the posix RTC abstraction -- does not include <time.h> or zephyr.
 *     Calendar conversion uses Hinnant's closed-form days_from_civil (10 lines vs. mktime,
 *     which would also need TZ/newlib handling); more transparent, fewer dependencies.
 *   - The RTC calendar fields are exactly the device display time and are converted to a scalar by
 *     UTC calendar rules; "UTC rules" here only means a timezone-free calendar algorithm, not that the data stream carries UTC time.
 *   - Monotonic compensation lives here: at second resolution, multiple appends within one second hit the same ts,
 *     and FDB internally rejects cur <= last; here we do last+1 so sequential appends succeed at the cost that
 *     timestamps "inflate" into the future under high write rates (business side should limit write frequency).
 *   - On RTC read failure, return s_last_time so FDB reliably rejects -- on first power-on the RTC
 *     has already been backed by rtc_init with build time, so this path is not normally reached.
 *   - fdb_cfg.h enables FDB_USING_TIMESTAMP_64BIT, avoiding uint32_t wall-clock seconds
 *     being interpreted as negative after 2038 by the default signed 32-bit fdb_time_t.
 * ================================================================ */

#include "posix.h"
#include "ioctls/posix_ioctl_rtc.h"
#include <flashdb.h>

/* /dev/rtc0 lazy-open; held until process exit. */
static posix_fd_t s_rtc_fd    = POSIX_FD_NULL;
static fdb_time_t s_last_time = 0;

fdb_time_t flashdb_get_time(void)
{
    if (s_rtc_fd == POSIX_FD_NULL)
    {
        s_rtc_fd = posix_open("/dev/rtc0");
        if (s_rtc_fd == POSIX_FD_NULL)
        {
            return s_last_time;   /* make fdb_tsl_append reject due to cur <= last */
        }
    }

    uint32_t sec = 0u;
    if (posix_ioctl(s_rtc_fd, POSIX_RTC_IOCTL_GET_EPOCH, &sec) != POSIX_OK ||
        sec == 0u)
    {
        return s_last_time;
    }

    fdb_time_t now = (fdb_time_t)sec;

    if (now <= s_last_time)
    {
        now = s_last_time + 1;   /* monotonic compensation for multiple writes within a second */
    }
    s_last_time = now;
    return now;
}
