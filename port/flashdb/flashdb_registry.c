/*
 * Minimal FlashDB registry for the RTL8762D:
 *   - "env" KV database for bind / factory / settings state
 *   - "pedo" TSDB on fdb_tsdb1 for 18-byte pedometer buckets
 *   - "asset" BF on bf_data for large blobs
 */
#include <flashdb.h>
#include <fal.h>

#include "flashdb_registry.h"
#include "posix.h"
#include "ioctls/posix_ioctl_rtc.h"

static struct fdb_kvdb s_env_kvdb;
static struct fdb_tsdb s_pedo_tsdb;
#ifdef FDB_USING_BF
static struct fdb_bf s_asset_bf;
#endif
static int s_init_state;      /* 0 = idle, 1 = ready, negative = failed */
static bool s_kvdb_ready;
static bool s_pedo_ready;
#ifdef FDB_USING_BF
static bool s_asset_bf_ready;
#endif

static posix_fd_t s_rtc_fd = POSIX_FD_NULL;
static fdb_time_t s_last_time;

/* TSDB time source: wall-clock seconds from /dev/rtc0, monotonic per call. */
fdb_time_t flashdb_get_time(void)
{
    if (s_rtc_fd == POSIX_FD_NULL)
    {
        s_rtc_fd = posix_open("/dev/rtc0");
        if (s_rtc_fd == POSIX_FD_NULL)
        {
            return s_last_time;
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
        now = s_last_time + 1;
    }
    s_last_time = now;
    return now;
}

int flashdb_registry_init(void)
{
    if (s_init_state == 1 && s_kvdb_ready && s_pedo_ready
#ifdef FDB_USING_BF
        && s_asset_bf_ready
#endif
       )
    {
        return 0;
    }
    if (s_init_state < 0)
    {
        return s_init_state;
    }

    if (fal_init() <= 0)
    {
        s_init_state = -1;
        return -1;
    }

    if (!s_kvdb_ready)
    {
        fdb_err_t err = fdb_kvdb_init(&s_env_kvdb, "env", "env", NULL, NULL);
        if (err != FDB_NO_ERR)
        {
            s_init_state = -1;
            return -1;
        }
        s_kvdb_ready = true;
    }

    if (!s_pedo_ready)
    {
        fdb_err_t err = fdb_tsdb_init(&s_pedo_tsdb, "pedo", "fdb_tsdb1",
                                      flashdb_get_time, 128u, NULL);
        if (err != FDB_NO_ERR)
        {
            s_init_state = -1;
            return -1;
        }
        s_pedo_ready = true;
    }

#ifdef FDB_USING_BF
    if (!s_asset_bf_ready)
    {
        fdb_err_t err = fdb_bf_init(&s_asset_bf, &s_env_kvdb, "bf_data", NULL);
        if (err != FDB_NO_ERR)
        {
            /* KVDB/TSDB stay usable; the BF getter retries initialization. */
            return 0;
        }
        s_asset_bf_ready = true;
    }
#endif

    s_init_state = 1;
    return 0;
}

fdb_kvdb_t flashdb_registry_get_env_kvdb(void)
{
    if (!s_kvdb_ready && flashdb_registry_init() != 0)
    {
        return NULL;
    }
    return &s_env_kvdb;
}

fdb_tsdb_t flashdb_registry_get_pedo_tsdb(void)
{
    if (!s_pedo_ready && flashdb_registry_init() != 0)
    {
        return NULL;
    }
    return &s_pedo_tsdb;
}

#ifdef FDB_USING_BF
fdb_bf_t flashdb_registry_get_asset_bf(void)
{
    if (!s_asset_bf_ready)
    {
        (void)flashdb_registry_init();
        if (!s_asset_bf_ready)
        {
            return NULL;
        }
    }
    return &s_asset_bf;
}
#endif
