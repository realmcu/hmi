/*
 * health_db.c
 *
 * Thin FlashDB facade for the health history domains. Each domain owns a
 * separate TSDB and its own persisted read watermark in the env KVDB:
 *
 *   pedo  (18 B)   health.pedo.synced
 *   sleep ( 8 B)   health.sleep.synced
 *   hr    ( 5 B)   health.hr.synced
 *   spo2  ( 7 B)   health.spo2.synced
 *
 * Keeping the domains separate avoids cross-domain timestamp collisions and
 * lets each type page/commit independently through CMD 0x05.
 *
 * Today's running totals are deliberately NOT persisted: they live only in
 * health_worker's RAM accumulator, so they restart at zero after a reboot.
 *
 * All handles are cached lazily via flashdb_registry_*; if the registry
 * fails to bring a database up, calls for that domain return -EIO.
 */

#include "app_health.h"
#include "app_health_internal.h"
#include "app_log.h"

#include <flashdb.h>
#include "flashdb_registry.h"

#include <errno.h>
#include <string.h>
#include <os_sync.h>

APP_LOG_MODULE_REGISTER(health_db);

_Static_assert(sizeof(fdb_time_t) >= sizeof(int64_t),
               "health TSDB requires FDB_USING_TIMESTAMP_64BIT");

#define HISTORY_PREFETCH              4u
#define HEALTH_HISTORY_MAX_RECORD_SIZE 18u

typedef struct
{
    app_health_domain_t domain;
    const char *name;
    const char *synced_key;
    fdb_tsdb_t (*get_tsdb)(void);
    size_t record_size;
} health_domain_desc_t;

static const health_domain_desc_t s_domain_desc[] =
{
    {
        APP_HEALTH_DOMAIN_PEDO,
        "pedo",
        "health.pedo.synced",
        flashdb_registry_get_pedo_tsdb,
        sizeof(health_pedo_record_t),
    },
    {
        APP_HEALTH_DOMAIN_SLEEP,
        "sleep",
        "health.sleep.synced",
        flashdb_registry_get_sleep_tsdb,
        sizeof(health_sleep_record_t),
    },
    {
        APP_HEALTH_DOMAIN_HR,
        "hr",
        "health.hr.synced",
        flashdb_registry_get_hr_tsdb,
        sizeof(health_hr_record_t),
    },
    {
        APP_HEALTH_DOMAIN_SPO2,
        "spo2",
        "health.spo2.synced",
        flashdb_registry_get_spo2_tsdb,
        sizeof(health_spo2_record_t),
    },
};

#define HEALTH_DOMAIN_COUNT (sizeof(s_domain_desc) / sizeof(s_domain_desc[0]))

static inline int domain_index(app_health_domain_t domain)
{
    for (size_t i = 0u; i < HEALTH_DOMAIN_COUNT; i++)
    {
        if (s_domain_desc[i].domain == domain)
        {
            return (int)i;
        }
    }
    return -1;
}

static void *s_health_db_lock;

static void db_lock(void)
{
    (void)os_mutex_take(s_health_db_lock, 0xFFFFFFFFu);
}

static void db_unlock(void)
{
    (void)os_mutex_give(s_health_db_lock);
}

int health_db_init(void)
{
    if (s_health_db_lock == NULL && !os_mutex_create(&s_health_db_lock))
    {
        APP_LOGE("health db mutex create failed");
        return -ENOMEM;
    }

    /* Registry init is idempotent; calling once here surfaces the failure
     * early instead of on the first append. Downstream getters still
     * lazy-check, so a late recovery (e.g. flash driver bring-up race)
     * would still work. */
    int rc = flashdb_registry_init();
    if (rc != 0)
    {
        APP_LOGE("flashdb_registry_init failed rc=%d", rc);
        return rc;
    }
    return 0;
}

/* --------------------------------------------------------------
 * Append path.
 * -------------------------------------------------------------- */

static int health_db_append_record(app_health_domain_t domain, const void *rec)
{
    if (rec == NULL)
    {
        return -EINVAL;
    }

    const int idx = domain_index(domain);
    if (idx < 0)
    {
        return -EINVAL;
    }
    const health_domain_desc_t *desc = &s_domain_desc[idx];
    fdb_tsdb_t tsdb = desc->get_tsdb();
    if (tsdb == NULL)
    {
        APP_LOGE("%s tsdb not ready", desc->name);
        return -EIO;
    }

    uint32_t ts;
    memcpy(&ts, rec, sizeof(ts));

    struct fdb_blob blob;
    db_lock();
    fdb_time_t last_time = 0;
    fdb_tsdb_control(tsdb, FDB_TSDB_CTRL_GET_LAST_TIME, &last_time);
    const fdb_time_t rec_time = (fdb_time_t)ts;
    if (rec_time < last_time || last_time > (fdb_time_t)UINT32_MAX)
    {
        db_unlock();
        APP_LOGE("%s timestamp rollback now=%u last=%lld",
                 desc->name, (unsigned)ts, (long long)last_time);
        return -ERANGE;
    }
    if (rec_time == last_time)
    {
        db_unlock();
        APP_LOGE("duplicate %s timestamp=%u", desc->name, (unsigned)ts);
        return -EEXIST;
    }
    fdb_err_t e = fdb_tsl_append_with_ts(
        tsdb, fdb_blob_make(&blob, (void *)rec, desc->record_size), rec_time);
    db_unlock();
    if (e != FDB_NO_ERR)
    {
        APP_LOGE("fdb_tsl_append(%s) err=%d", desc->name, (int)e);
        return -EIO;
    }
    return 0;
}

int health_db_append_pedo(health_pedo_record_t *rec)
{
    return health_db_append_record(APP_HEALTH_DOMAIN_PEDO, rec);
}

int health_db_append_sleep(health_sleep_record_t *rec)
{
    return health_db_append_record(APP_HEALTH_DOMAIN_SLEEP, rec);
}

int health_db_append_hr(health_hr_record_t *rec)
{
    return health_db_append_record(APP_HEALTH_DOMAIN_HR, rec);
}

int health_db_append_spo2(health_spo2_record_t *rec)
{
    return health_db_append_record(APP_HEALTH_DOMAIN_SPO2, rec);
}

/* --------------------------------------------------------------
 * Sync watermark, stored as a bare u32 under each domain's key.
 * -------------------------------------------------------------- */

static int health_db_load_synced_ts(const char *key, uint32_t *out_ts)
{
    if (out_ts == NULL)
    {
        return -EINVAL;
    }
    *out_ts = 0u;

    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (kvdb == NULL)
    {
        APP_LOGE("env kvdb not ready");
        return -EIO;
    }

    uint32_t stored = 0u;
    struct fdb_blob blob;
    db_lock();
    size_t got = fdb_kv_get_blob(kvdb, key,
                                 fdb_blob_make(&blob, &stored, sizeof(stored)));
    db_unlock();
    if (got != sizeof(stored))
    {
        if (got != 0u)
        {
            APP_LOGW("%s size mismatch got=%u; restarting from oldest",
                     key, (unsigned)got);
        }
        return 0;
    }
    *out_ts = stored;
    return 0;
}

static int health_db_save_synced_ts(const char *key, uint32_t ts)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (kvdb == NULL)
    {
        APP_LOGE("env kvdb not ready");
        return -EIO;
    }

    struct fdb_blob blob;
    db_lock();
    fdb_err_t e = fdb_kv_set_blob(kvdb, key,
                                  fdb_blob_make(&blob, &ts, sizeof(ts)));
    db_unlock();
    if (e != FDB_NO_ERR)
    {
        APP_LOGE("fdb_kv_set_blob(%s) err=%d", key, (int)e);
        return -EIO;
    }
    return 0;
}

/* --------------------------------------------------------------
 * Generic iteration over one domain's TSDB.
 * -------------------------------------------------------------- */

typedef bool (*health_db_iter_cb_t)(const uint8_t *rec, size_t len, void *user);

typedef struct
{
    health_db_iter_cb_t user_cb;
    void               *user_arg;
    fdb_tsdb_t          tsdb;
    size_t              record_size;
    size_t              visited;
    bool                stop;
} iter_ctx_t;

static bool health_iter_adapter(fdb_tsl_t tsl, void *arg)
{
    iter_ctx_t *ctx = (iter_ctx_t *)arg;
    if (ctx->stop)
    {
        return true;
    }

    uint8_t raw[HEALTH_HISTORY_MAX_RECORD_SIZE];
    struct fdb_blob blob;
    size_t got = fdb_blob_read(
        (fdb_db_t)ctx->tsdb,
        fdb_tsl_to_blob(tsl, fdb_blob_make(&blob, raw, ctx->record_size)));
    if (got != ctx->record_size)
    {
        return false;
    }

    ctx->visited++;
    if (ctx->user_cb != NULL && ctx->user_cb(raw, got, ctx->user_arg))
    {
        ctx->stop = true;
        return true;
    }
    return false;
}

static size_t health_db_iter_domain(int idx, uint32_t from, uint32_t to,
                                    health_db_iter_cb_t cb, void *user)
{
    if (idx < 0 || (size_t)idx >= HEALTH_DOMAIN_COUNT)
    {
        return 0u;
    }
    const health_domain_desc_t *desc = &s_domain_desc[idx];
    fdb_tsdb_t tsdb = desc->get_tsdb();
    if (tsdb == NULL)
    {
        return 0u;
    }

    iter_ctx_t ctx =
    {
        .user_cb     = cb,
        .user_arg    = user,
        .tsdb        = tsdb,
        .record_size = desc->record_size,
        .visited     = 0u,
        .stop        = false,
    };

    fdb_time_t hi = (to == 0u) ? (fdb_time_t)UINT32_MAX : (fdb_time_t)to;
    db_lock();
    fdb_tsl_iter_by_time(tsdb, (fdb_time_t)from, hi,
                         health_iter_adapter, &ctx);
    db_unlock();
    return ctx.visited;
}

/* --------------------------------------------------------------
 * Per-domain sequential history reads.
 * -------------------------------------------------------------- */

typedef struct
{
    uint32_t synced_ts;
    uint32_t pending_ts;
    uint8_t  n;
    uint8_t  taken;
    bool     loaded;
    bool     has_pending;
} history_cursor_t;

static history_cursor_t s_cursors[HEALTH_DOMAIN_COUNT];
/* Only one 0x05 history session is active at a time; per-domain watermarks
 * stay independent while the small prefetch batch is shared. */
static uint8_t s_prefetch_buf[HISTORY_PREFETCH][HEALTH_HISTORY_MAX_RECORD_SIZE];
static int8_t s_prefetch_domain = -1;

typedef struct
{
    uint8_t *buf;
    size_t   record_size;
    size_t   n;
} prefetch_fill_t;

static bool prefetch_fill_cb(const uint8_t *rec, size_t len, void *user)
{
    prefetch_fill_t *fill = (prefetch_fill_t *)user;
    if (len != fill->record_size || fill->n >= HISTORY_PREFETCH)
    {
        return true;
    }
    memcpy(fill->buf + fill->n * fill->record_size, rec, len);
    fill->n++;
    return fill->n >= HISTORY_PREFETCH;
}

static int history_refill(int idx)
{
    if (health_db_init() != 0)
    {
        return -EIO;
    }

    const health_domain_desc_t *desc = &s_domain_desc[idx];
    history_cursor_t *cursor = &s_cursors[idx];

    if (!cursor->loaded)
    {
        (void)health_db_load_synced_ts(desc->synced_key, &cursor->synced_ts);
        cursor->loaded = true;
    }

    const uint32_t last_ts = cursor->has_pending
                                 ? cursor->pending_ts
                                 : cursor->synced_ts;
    if (last_ts == UINT32_MAX)
    {
        cursor->n = 0u;
        cursor->taken = 0u;
        return 0;
    }

    prefetch_fill_t fill =
    {
        .buf         = &s_prefetch_buf[0][0],
        .record_size = desc->record_size,
        .n           = 0u,
    };
    const uint32_t from = (last_ts == 0u) ? 0u : last_ts + 1u;
    (void)health_db_iter_domain(idx, from, 0u, prefetch_fill_cb, &fill);

    cursor->n     = (uint8_t)fill.n;
    cursor->taken = 0u;
    s_prefetch_domain = (int8_t)idx;
    return (int)fill.n;
}

int app_health_history_read_domain(app_health_domain_t domain,
                                   void *out, size_t out_size)
{
    if (out == NULL)
    {
        return -EINVAL;
    }
    const int idx = domain_index(domain);
    if (idx < 0)
    {
        return -EINVAL;
    }
    const health_domain_desc_t *desc = &s_domain_desc[idx];
    if (out_size < desc->record_size)
    {
        return -EINVAL;
    }

    history_cursor_t *cursor = &s_cursors[idx];
    if (s_prefetch_domain != (int8_t)idx)
    {
        cursor->n = 0u;
        cursor->taken = 0u;
    }
    if (cursor->taken >= cursor->n)
    {
        int rc = history_refill(idx);
        if (rc <= 0)
        {
            return rc;
        }
    }

    memcpy(out, s_prefetch_buf[cursor->taken], desc->record_size);
    cursor->taken++;

    uint32_t ts;
    memcpy(&ts, out, sizeof(ts));
    cursor->pending_ts = ts;
    cursor->has_pending = true;
    return 1;
}

int app_health_history_commit_domain(app_health_domain_t domain)
{
    const int idx = domain_index(domain);
    if (idx < 0)
    {
        return -EINVAL;
    }

    history_cursor_t *cursor = &s_cursors[idx];
    if (!cursor->has_pending)
    {
        return 0;
    }
    cursor->synced_ts = cursor->pending_ts;
    cursor->has_pending = false;
    if (health_db_save_synced_ts(s_domain_desc[idx].synced_key,
                                 cursor->synced_ts) != 0)
    {
        APP_LOGW("%s synced watermark save failed (will re-send on reboot)",
                 s_domain_desc[idx].name);
        return -EIO;
    }
    return 0;
}

void app_health_history_reset_uncommitted_domain(app_health_domain_t domain)
{
    const int idx = domain_index(domain);
    if (idx < 0)
    {
        return;
    }
    history_cursor_t *cursor = &s_cursors[idx];
    cursor->n = 0u;
    cursor->taken = 0u;
    cursor->has_pending = false;
    if (s_prefetch_domain == (int8_t)idx)
    {
        s_prefetch_domain = -1;
    }
}

/* Compatibility wrappers for the existing pedometer 0x05 path. */
int app_health_history_read(health_pedo_record_t *out)
{
    return app_health_history_read_domain(APP_HEALTH_DOMAIN_PEDO, out,
                                          sizeof(*out));
}

int app_health_history_commit(void)
{
    return app_health_history_commit_domain(APP_HEALTH_DOMAIN_PEDO);
}

void app_health_history_reset_uncommitted(void)
{
    app_health_history_reset_uncommitted_domain(APP_HEALTH_DOMAIN_PEDO);
}

int health_db_clear_all(void)
{
    if (health_db_init() != 0)
    {
        return -EIO;
    }

    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (kvdb == NULL)
    {
        APP_LOGE("factory reset: env kvdb unavailable");
        return -EIO;
    }

    int rc = 0;
    db_lock();
    for (size_t i = 0u; i < HEALTH_DOMAIN_COUNT; i++)
    {
        fdb_tsdb_t tsdb = s_domain_desc[i].get_tsdb();
        if (tsdb == NULL)
        {
            APP_LOGE("factory reset: %s tsdb unavailable", s_domain_desc[i].name);
            rc = -EIO;
        }
        else
        {
            fdb_tsl_clean(tsdb);
        }
        fdb_err_t kv_rc = fdb_kv_del(kvdb, s_domain_desc[i].synced_key);
        if (kv_rc != FDB_NO_ERR && kv_rc != FDB_KV_NAME_ERR)
        {
            APP_LOGE("factory reset: delete %s err=%d",
                     s_domain_desc[i].synced_key, (int)kv_rc);
            rc = -EIO;
        }
    }
    db_unlock();

    memset(s_cursors, 0, sizeof(s_cursors));
    s_prefetch_domain = -1;
    return rc;
}

typedef struct
{
    uint32_t count;
} pending_count_ctx_t;

static bool pending_count_cb(const uint8_t *rec, size_t len, void *user)
{
    (void)rec;
    (void)len;
    pending_count_ctx_t *ctx = (pending_count_ctx_t *)user;
    ctx->count++;
    return false;
}

int app_health_history_pending_count_domain(app_health_domain_t domain,
                                            uint32_t *out_count)
{
    if (out_count == NULL)
    {
        return -EINVAL;
    }
    *out_count = 0u;

    const int idx = domain_index(domain);
    if (idx < 0)
    {
        return -EINVAL;
    }
    if (health_db_init() != 0)
    {
        return -EIO;
    }

    uint32_t synced_ts = 0u;
    int rc = health_db_load_synced_ts(s_domain_desc[idx].synced_key,
                                      &synced_ts);
    if (rc != 0)
    {
        return rc;
    }

    pending_count_ctx_t ctx = { .count = 0u };
    if (synced_ts != UINT32_MAX)
    {
        const uint32_t from = (synced_ts == 0u) ? 0u : synced_ts + 1u;
        (void)health_db_iter_domain(idx, from, 0u, pending_count_cb, &ctx);
    }
    *out_count = ctx.count;
    return 0;
}

int app_health_history_pending_count(uint32_t *out_count)
{
    return app_health_history_pending_count_domain(APP_HEALTH_DOMAIN_PEDO,
                                                   out_count);
}
