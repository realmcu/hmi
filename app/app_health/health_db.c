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
 * Workout summaries are not a TSDB: the history calls hand that domain over to
 * health_workout_log.c.
 *
 * Today's running totals are not stored separately: health_worker rebuilds
 * them from the pedometer records.
 *
 * All handles are cached lazily via flashdb_registry_*; if the registry
 * fails to bring a database up, calls for that domain return -EIO.
 */

#include "app_health.h"
#include "app_health_internal.h"
#include "app_log.h"
#include "app_period.h"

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
/* Records older than this are hidden from local reads. */
#define HEALTH_PEDO_VISIBLE_KEY       "health.pedo.visible_from"
#define HEALTH_SLEEP_VISIBLE_KEY      "health.sleep.visible_from"
#define HEALTH_PEDO_OPEN_KEY          "health.pedo.open"
#define HEALTH_SLEEP_OPEN_KEY         "health.sleep.open"

typedef struct
{
    app_health_domain_t domain;
    const char *name;
    const char *synced_key;
    const char *last_sync_key;
    fdb_tsdb_t (*get_tsdb)(void);
    size_t record_size;
} health_domain_desc_t;

static const health_domain_desc_t s_domain_desc[] =
{
    {
        APP_HEALTH_DOMAIN_PEDO,
        "pedo",
        "health.pedo.synced",
        "health.pedo.last_sync",
        flashdb_registry_get_pedo_tsdb,
        sizeof(health_pedo_record_t),
    },
    {
        APP_HEALTH_DOMAIN_SLEEP,
        "sleep",
        "health.sleep.synced",
        "health.sleep.last_sync",
        flashdb_registry_get_sleep_tsdb,
        sizeof(health_sleep_record_t),
    },
    {
        APP_HEALTH_DOMAIN_HR,
        "hr",
        "health.hr.synced",
        "health.hr.last_sync",
        flashdb_registry_get_hr_tsdb,
        sizeof(health_hr_record_t),
    },
    {
        APP_HEALTH_DOMAIN_SPO2,
        "spo2",
        "health.spo2.synced",
        "health.spo2.last_sync",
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

/* Pending counts are iterated from the TSDB; cache them until an append or
 * commit changes the domain so the UI overview can poll cheaply. */
static uint32_t s_pending_cache[HEALTH_DOMAIN_COUNT];
static bool     s_pending_cache_valid[HEALTH_DOMAIN_COUNT];

static void db_lock(void)
{
    (void)os_mutex_take(s_health_db_lock, 0xFFFFFFFFu);
}

static void db_unlock(void)
{
    (void)os_mutex_give(s_health_db_lock);
}

static void health_db_pending_invalidate(int idx)
{
    if (idx < 0 || (size_t)idx >= HEALTH_DOMAIN_COUNT)
    {
        return;
    }
    db_lock();
    s_pending_cache_valid[idx] = false;
    db_unlock();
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
    health_db_pending_invalidate(idx);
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
 * Read-only record access, independent of the sync cursor.
 * -------------------------------------------------------------- */

typedef struct
{
    health_db_pedo_cb_t  pedo;
    health_db_sleep_cb_t sleep;
    void                *user;
} visit_ctx_t;

static bool visit_cb(const uint8_t *rec, size_t len, void *user)
{
    const visit_ctx_t *ctx = (const visit_ctx_t *)user;
    if (ctx->pedo != NULL && len == sizeof(health_pedo_record_t))
    {
        ctx->pedo((const health_pedo_record_t *)rec, ctx->user);
    }
    else if (ctx->sleep != NULL && len == sizeof(health_sleep_record_t))
    {
        ctx->sleep((const health_sleep_record_t *)rec, ctx->user);
    }
    return false;
}

static int visit_visible(app_health_domain_t domain, const char *visible_key,
                         uint32_t from, uint32_t to, visit_ctx_t *ctx)
{
    if (health_db_init() != 0)
    {
        return -EIO;
    }

    uint32_t visible_from = 0u;
    const int rc = health_db_load_synced_ts(visible_key, &visible_from);
    if (rc != 0)
    {
        return rc;
    }
    if (from < visible_from)
    {
        from = visible_from;
    }
    /* FlashDB iterates backwards when the bounds are reversed. */
    if (from >= to)
    {
        return 0;
    }
    (void)health_db_iter_domain(domain_index(domain), from, to - 1u,
                                visit_cb, ctx);
    return 0;
}

int health_db_pedo_foreach(uint32_t from, uint32_t to,
                           health_db_pedo_cb_t cb, void *user)
{
    if (cb == NULL)
    {
        return -EINVAL;
    }
    visit_ctx_t ctx = { .pedo = cb, .user = user };
    return visit_visible(APP_HEALTH_DOMAIN_PEDO, HEALTH_PEDO_VISIBLE_KEY,
                         from, to, &ctx);
}

int health_db_sleep_foreach(uint32_t from, uint32_t to,
                            health_db_sleep_cb_t cb, void *user)
{
    if (cb == NULL)
    {
        return -EINVAL;
    }
    visit_ctx_t ctx = { .sleep = cb, .user = user };
    return visit_visible(APP_HEALTH_DOMAIN_SLEEP, HEALTH_SLEEP_VISIBLE_KEY,
                         from, to, &ctx);
}

static int hide_domain(fdb_tsdb_t tsdb, const char *visible_key)
{
    if (tsdb == NULL)
    {
        return -EIO;
    }

    fdb_time_t last = 0;
    db_lock();
    fdb_tsdb_control(tsdb, FDB_TSDB_CTRL_GET_LAST_TIME, &last);
    db_unlock();
    if (last <= 0 || last >= (fdb_time_t)UINT32_MAX)
    {
        return 0;
    }
    return health_db_save_synced_ts(visible_key, (uint32_t)last + 1u);
}

int health_db_hide_history(void)
{
    if (health_db_init() != 0)
    {
        return -EIO;
    }
    const int pedo_rc = hide_domain(flashdb_registry_get_pedo_tsdb(),
                                    HEALTH_PEDO_VISIBLE_KEY);
    const int sleep_rc = hide_domain(flashdb_registry_get_sleep_tsdb(),
                                     HEALTH_SLEEP_VISIBLE_KEY);
    return pedo_rc != 0 ? pedo_rc : sleep_rc;
}

/* Unfinished data of a session, one fixed-size blob per key. */
static bool open_load(const char *key, void *data, size_t size)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (kvdb == NULL || data == NULL || health_db_init() != 0)
    {
        return false;
    }

    struct fdb_blob blob;
    db_lock();
    const size_t got = fdb_kv_get_blob(kvdb, key,
                                       fdb_blob_make(&blob, data, size));
    db_unlock();
    return got == size;
}

static int open_save(const char *key, const void *data, size_t size)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (kvdb == NULL || data == NULL || health_db_init() != 0)
    {
        return -EIO;
    }

    struct fdb_blob blob;
    db_lock();
    const fdb_err_t e = fdb_kv_set_blob(kvdb, key,
                                        fdb_blob_make(&blob, (void *)data,
                                                      size));
    db_unlock();
    return (e == FDB_NO_ERR) ? 0 : -EIO;
}

static void open_delete(const char *key)
{
    db_lock();
    const fdb_err_t e = fdb_kv_del(flashdb_registry_get_env_kvdb(), key);
    db_unlock();
    if (e != FDB_NO_ERR)
    {
        APP_LOGE("open record delete err=%d", (int)e);
    }
}

bool health_db_load_open_bucket(health_pedo_record_t *rec)
{
    return open_load(HEALTH_PEDO_OPEN_KEY, rec, sizeof(*rec));
}

int health_db_save_open_bucket(const health_pedo_record_t *rec)
{
    return open_save(HEALTH_PEDO_OPEN_KEY, rec, sizeof(*rec));
}

void health_db_clear_open_bucket(void)
{
    health_pedo_record_t rec;
    /* Deleting a missing key would still be reported as an error. */
    if (health_db_load_open_bucket(&rec))
    {
        open_delete(HEALTH_PEDO_OPEN_KEY);
    }
}

bool health_db_load_open_sleep(health_open_sleep_t *open)
{
    return open_load(HEALTH_SLEEP_OPEN_KEY, open, sizeof(*open));
}

int health_db_save_open_sleep(const health_open_sleep_t *open)
{
    return open_save(HEALTH_SLEEP_OPEN_KEY, open, sizeof(*open));
}

void health_db_clear_open_sleep(void)
{
    health_open_sleep_t open;
    if (health_db_load_open_sleep(&open))
    {
        open_delete(HEALTH_SLEEP_OPEN_KEY);
    }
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
    /* s_prefetch_buf is a fixed-stride [HISTORY_PREFETCH][18] table; index
     * rows by the table stride, not by the domain's (possibly smaller)
     * record size, or the reader sees stale bytes from a previous domain. */
    memcpy(fill->buf + fill->n * HEALTH_HISTORY_MAX_RECORD_SIZE, rec, len);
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
    if (domain == APP_HEALTH_DOMAIN_WORKOUT)
    {
        return health_workout_log_read(out, out_size);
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
    if (domain == APP_HEALTH_DOMAIN_WORKOUT)
    {
        return health_workout_log_commit();
    }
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
    const uint32_t new_ts = cursor->pending_ts;
    if (health_db_save_synced_ts(s_domain_desc[idx].synced_key, new_ts) != 0)
    {
        APP_LOGE("%s synced watermark save failed; commit not applied",
                 s_domain_desc[idx].name);
        return -EIO;
    }
    cursor->synced_ts = new_ts;
    cursor->has_pending = false;
    health_db_pending_invalidate(idx);

    const uint32_t now = app_period_now();
    if (now != 0u)
    {
        (void)health_db_save_synced_ts(s_domain_desc[idx].last_sync_key, now);
    }
    return 0;
}

void app_health_history_reset_uncommitted_domain(app_health_domain_t domain)
{
    if (domain == APP_HEALTH_DOMAIN_WORKOUT)
    {
        health_workout_log_reset_uncommitted();
        return;
    }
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
        kv_rc = fdb_kv_del(kvdb, s_domain_desc[i].last_sync_key);
        if (kv_rc != FDB_NO_ERR && kv_rc != FDB_KV_NAME_ERR)
        {
            APP_LOGE("factory reset: delete %s err=%d",
                     s_domain_desc[i].last_sync_key, (int)kv_rc);
            rc = -EIO;
        }
    }
    static const char *const extra_keys[] =
    {
        HEALTH_PEDO_VISIBLE_KEY,
        HEALTH_SLEEP_VISIBLE_KEY,
        HEALTH_PEDO_OPEN_KEY,
        HEALTH_SLEEP_OPEN_KEY,
    };
    for (size_t i = 0u; i < sizeof(extra_keys) / sizeof(extra_keys[0]); i++)
    {
        const fdb_err_t kv_rc = fdb_kv_del(kvdb, extra_keys[i]);
        if (kv_rc != FDB_NO_ERR && kv_rc != FDB_KV_NAME_ERR)
        {
            APP_LOGE("factory reset: delete %s err=%d", extra_keys[i],
                     (int)kv_rc);
            rc = -EIO;
        }
    }
    db_unlock();
    if (health_workout_log_clear() != 0)
    {
        APP_LOGE("factory reset: workout log not cleared");
        rc = -EIO;
    }

    memset(s_cursors, 0, sizeof(s_cursors));
    memset(s_pending_cache, 0, sizeof(s_pending_cache));
    memset(s_pending_cache_valid, 0, sizeof(s_pending_cache_valid));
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
    if (domain == APP_HEALTH_DOMAIN_WORKOUT)
    {
        return health_workout_log_pending(out_count);
    }

    const int idx = domain_index(domain);
    if (idx < 0)
    {
        return -EINVAL;
    }
    if (health_db_init() != 0)
    {
        return -EIO;
    }

    db_lock();
    const bool cached = s_pending_cache_valid[idx];
    const uint32_t cached_count = s_pending_cache[idx];
    db_unlock();
    if (cached)
    {
        *out_count = cached_count;
        return 0;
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

    db_lock();
    s_pending_cache[idx] = ctx.count;
    s_pending_cache_valid[idx] = true;
    db_unlock();
    *out_count = ctx.count;
    return 0;
}

size_t app_health_history_record_size(app_health_domain_t domain)
{
    if (domain == APP_HEALTH_DOMAIN_WORKOUT)
    {
        return sizeof(app_workout_record_t);
    }
    const int idx = domain_index(domain);
    return (idx < 0) ? 0u : s_domain_desc[idx].record_size;
}

typedef struct
{
    uint32_t ts;
} first_ts_ctx_t;

static bool first_ts_cb(const uint8_t *rec, size_t len, void *user)
{
    if (len < sizeof(uint32_t))
    {
        return true;
    }
    memcpy(&((first_ts_ctx_t *)user)->ts, rec, sizeof(uint32_t));
    return true; /* stop after the first matching record */
}

static bool sleep_flags_cb(const uint8_t *rec, size_t len, void *user)
{
    if (len >= 6u)
    {
        *(uint8_t *)user = rec[5]; /* health_sleep_record_t.flags */
    }
    return false;
}

int app_health_history_get_domain_overview(app_health_domain_t domain,
                                           health_domain_overview_t *out)
{
    if (out == NULL)
    {
        return -EINVAL;
    }
    memset(out, 0, sizeof(*out));
    if (domain == APP_HEALTH_DOMAIN_WORKOUT)
    {
        return health_workout_log_overview(out);
    }

    const int idx = domain_index(domain);
    if (idx < 0)
    {
        return -EINVAL;
    }
    if (health_db_init() != 0)
    {
        return -EIO;
    }
    const health_domain_desc_t *desc = &s_domain_desc[idx];
    fdb_tsdb_t tsdb = desc->get_tsdb();
    if (tsdb == NULL)
    {
        return -EIO;
    }

    int rc = health_db_load_synced_ts(desc->synced_key, &out->confirmed_ts);
    if (rc != 0)
    {
        return rc;
    }
    (void)health_db_load_synced_ts(desc->last_sync_key, &out->last_success_ts);

    fdb_time_t last = 0;
    db_lock();
    fdb_tsdb_control(tsdb, FDB_TSDB_CTRL_GET_LAST_TIME, &last);
    db_unlock();
    if (last > 0 && last <= (fdb_time_t)UINT32_MAX)
    {
        out->retained_last_ts = (uint32_t)last;
    }
    if (out->retained_last_ts != 0u)
    {
        first_ts_ctx_t first = { .ts = 0u };
        (void)health_db_iter_domain(idx, 0u, 0u, first_ts_cb, &first);
        out->retained_first_ts = first.ts;
    }

    if (app_health_history_pending_count_domain(domain,
                                                &out->pending_count) == 0 &&
        out->pending_count > 0u && out->confirmed_ts != UINT32_MAX)
    {
        first_ts_ctx_t first = { .ts = 0u };
        const uint32_t from = (out->confirmed_ts == 0u)
                                  ? 0u
                                  : out->confirmed_ts + 1u;
        (void)health_db_iter_domain(idx, from, 0u, first_ts_cb, &first);
        out->first_pending_ts = first.ts;
    }

    if (domain == APP_HEALTH_DOMAIN_SLEEP && out->retained_last_ts != 0u)
    {
        uint8_t flags = 0u;
        (void)health_db_iter_domain(idx, out->retained_last_ts, 0u,
                                    sleep_flags_cb, &flags);
        out->whole_night_complete =
            (flags & HEALTH_SLEEP_FLAG_WHOLE_NIGHT_COMPLETE) != 0u;
    }
    return 0;
}

int app_health_history_pending_count(uint32_t *out_count)
{
    return app_health_history_pending_count_domain(APP_HEALTH_DOMAIN_PEDO,
                                                   out_count);
}
