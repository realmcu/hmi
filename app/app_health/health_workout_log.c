/*
 * The last workout summaries, kept as one KV blob.
 *
 * records[0 .. synced-1] were acknowledged by the phone; the rest are pending.
 * A 0x05 sync hands pending ones out in order and moves "synced" on commit.
 */

#include "app_workout.h"
#include "app_health_internal.h"
#include "app_period.h"
#include "flashdb_registry.h"

#include <flashdb.h>
#include <errno.h>
#include <os_sync.h>
#include <string.h>

#define WORKOUT_LOG_KEY       "health.workout.log"
#define WORKOUT_LOG_VERSION   1u
#define WORKOUT_LOG_CAPACITY  16u

typedef struct
{
    uint8_t  version;
    uint8_t  count;
    uint8_t  synced;
    uint8_t  reserved;
    uint32_t last_success_ts;
    app_workout_record_t records[WORKOUT_LOG_CAPACITY];
} __attribute__((packed)) workout_log_t;

static void *s_lock;
static uint8_t s_taken; /* handed out to the running sync, not yet committed */

static void lock(void)
{
    (void)os_mutex_take(s_lock, 0xFFFFFFFFu);
}

static void unlock(void)
{
    (void)os_mutex_give(s_lock);
}

/* Locked. A missing or unreadable blob reads as an empty log. */
static int load(workout_log_t *log)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (kvdb == NULL)
    {
        return -EIO;
    }

    struct fdb_blob blob;
    const size_t got = fdb_kv_get_blob(kvdb, WORKOUT_LOG_KEY,
                                       fdb_blob_make(&blob, log, sizeof(*log)));
    if (got != sizeof(*log) || log->version != WORKOUT_LOG_VERSION ||
        log->count > WORKOUT_LOG_CAPACITY || log->synced > log->count)
    {
        memset(log, 0, sizeof(*log));
        log->version = WORKOUT_LOG_VERSION;
    }
    return 0;
}

/* Locked. */
static int store(const workout_log_t *log)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (kvdb == NULL)
    {
        return -EIO;
    }

    struct fdb_blob blob;
    return fdb_kv_set_blob(kvdb, WORKOUT_LOG_KEY,
                           fdb_blob_make(&blob, (void *)log, sizeof(*log))) ==
           FDB_NO_ERR ? 0 : -EIO;
}

int health_workout_log_init(void)
{
    if (s_lock == NULL && !os_mutex_create(&s_lock))
    {
        return -ENOMEM;
    }
    return 0;
}

int health_workout_log_append(const app_workout_record_t *record)
{
    if (s_lock == NULL || record == NULL)
    {
        return -EINVAL;
    }

    workout_log_t log;
    lock();
    int rc = load(&log);
    if (rc == 0)
    {
        uint8_t taken = s_taken;
        if (log.count == WORKOUT_LOG_CAPACITY)
        {
            memmove(&log.records[0], &log.records[1],
                    (WORKOUT_LOG_CAPACITY - 1u) * sizeof(log.records[0]));
            log.count--;
            if (log.synced > 0u)
            {
                log.synced--;
            }
            else if (taken > 0u)
            {
                taken--;
            }
        }
        log.records[log.count++] = *record;
        rc = store(&log);
        if (rc == 0)
        {
            s_taken = taken;
        }
    }
    unlock();
    return rc;
}

int health_workout_log_pending(uint32_t *out_count)
{
    if (s_lock == NULL || out_count == NULL)
    {
        return -EINVAL;
    }

    workout_log_t log;
    lock();
    const int rc = load(&log);
    if (rc == 0)
    {
        *out_count = (uint32_t)(log.count - log.synced);
    }
    unlock();
    return rc;
}

int health_workout_log_read(void *out, size_t out_size)
{
    if (s_lock == NULL || out == NULL ||
        out_size < sizeof(app_workout_record_t))
    {
        return -EINVAL;
    }

    workout_log_t log;
    lock();
    int rc = load(&log);
    if (rc == 0 && (uint32_t)log.synced + s_taken < log.count)
    {
        memcpy(out, &log.records[log.synced + s_taken],
               sizeof(app_workout_record_t));
        s_taken++;
        rc = 1;
    }
    unlock();
    return rc;
}

int health_workout_log_commit(void)
{
    if (s_lock == NULL)
    {
        return -EINVAL;
    }

    workout_log_t log;
    lock();
    int rc = 0;
    if (s_taken > 0u)
    {
        rc = load(&log);
        if (rc == 0)
        {
            const uint32_t synced = (uint32_t)log.synced + s_taken;
            log.synced = (uint8_t)(synced < log.count ? synced : log.count);
            log.last_success_ts = app_period_now();
            rc = store(&log);
            if (rc == 0)
            {
                s_taken = 0u;
            }
        }
    }
    unlock();
    return rc;
}

void health_workout_log_reset_uncommitted(void)
{
    if (s_lock == NULL)
    {
        return;
    }
    lock();
    s_taken = 0u;
    unlock();
}

int health_workout_log_overview(health_domain_overview_t *out)
{
    if (s_lock == NULL || out == NULL)
    {
        return -EINVAL;
    }

    workout_log_t log;
    lock();
    const int rc = load(&log);
    unlock();
    memset(out, 0, sizeof(*out));
    if (rc != 0)
    {
        return rc;
    }

    if (log.count > 0u)
    {
        out->retained_first_ts = log.records[0].start_ts;
        out->retained_last_ts = log.records[log.count - 1u].start_ts;
    }
    if (log.synced > 0u)
    {
        out->confirmed_ts = log.records[log.synced - 1u].start_ts;
    }
    if (log.synced < log.count)
    {
        out->first_pending_ts = log.records[log.synced].start_ts;
    }
    out->pending_count = (uint32_t)(log.count - log.synced);
    out->last_success_ts = log.last_success_ts;
    return 0;
}

int health_workout_log_clear(void)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (s_lock == NULL || kvdb == NULL)
    {
        return -EIO;
    }

    lock();
    const fdb_err_t err = fdb_kv_del(kvdb, WORKOUT_LOG_KEY);
    s_taken = 0u;
    unlock();
    return (err == FDB_NO_ERR || err == FDB_KV_NAME_ERR) ? 0 : -EIO;
}
