#include "watch_l2_cmd_bind.h"
#include "watch_l2.h"
#include "honey_protocol.h"
#include "honey_protocol_log.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_power.h"

#include <flashdb.h>
#include "flashdb_registry.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define BIND_USER_ID_LEN          32u
#define BIND_SUPER_KEY_LEN        32u
#define BIND_SUPER_VALUE_LEN      (BIND_USER_ID_LEN + BIND_SUPER_KEY_LEN)

/* Command 0x03 key 0x02 (bind result). */
#define BIND_RESULT_OK            0x00u
#define BIND_RESULT_TIMEOUT       0x01u
#define BIND_RESULT_REJECTED      0x02u

/* Command 0x03 key 0x07 (super bind result). */
#define SUPER_RESULT_OK           0x00u
#define SUPER_RESULT_TIMEOUT      0x01u
#define SUPER_RESULT_KEY_FAIL     0x02u
#define SUPER_RESULT_LOW_BATTERY  0x03u

#define BIND_LOW_BATTERY_PERCENT  20u

#define BIND_USER_ID_KV_KEY       "bind.user_id"
#define BIND_SUPER_KEY_KV_KEY     "fac.super_key"
#define BIND_SUPER_KEY_DEFAULT    "HONEYBOX_SUPER_BIND_KEY_00000000"

static bool send_bind_status(uint8_t key, uint8_t status)
{
    const uint8_t rsp[] =
    {
        WATCH_L2_CMD_BIND,
        0x00u,
        key,
        0x00u, 0x01u,
        status,
    };
    return honey_protocol_send_with_ack(rsp, sizeof(rsp));
}

/* 32 B ASCII, optionally zero padded. Reject embedded NULs followed by data. */
static bool valid_ascii_id(const uint8_t *value, uint16_t len)
{
    if (value == NULL || len != BIND_USER_ID_LEN)
    {
        return false;
    }
    bool seen = false;
    bool ended = false;
    for (uint16_t i = 0u; i < len; i++)
    {
        const uint8_t c = value[i];
        if (c == 0x00u)
        {
            ended = true;
            continue;
        }
        if (ended || c < 0x20u || c > 0x7Eu)
        {
            return false;
        }
        seen = true;
    }
    return seen;
}

static bool load_kv(const char *key, uint8_t *out, size_t len)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (kvdb == NULL)
    {
        return false;
    }

    struct fdb_blob blob;
    size_t got = fdb_kv_get_blob(kvdb, key,
                                 fdb_blob_make(&blob, out, len));
    return got == len;
}

static bool load_user_id(uint8_t out[BIND_USER_ID_LEN])
{
    return load_kv(BIND_USER_ID_KV_KEY, out, BIND_USER_ID_LEN);
}

static bool save_user_id(const uint8_t *value)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (kvdb == NULL)
    {
        return false;
    }

    struct fdb_blob blob;
    fdb_err_t err = fdb_kv_set_blob(
        kvdb, BIND_USER_ID_KV_KEY,
        fdb_blob_make(&blob, (void *)value, BIND_USER_ID_LEN));
    return err == FDB_NO_ERR;
}

static void delete_user_id(void)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (kvdb != NULL)
    {
        (void)fdb_kv_del(kvdb, BIND_USER_ID_KV_KEY);
    }
}

/* Factory-provisioned super key (fac.super_key) or the built-in default. */
static void load_expected_super_key(uint8_t out[BIND_SUPER_KEY_LEN])
{
    uint8_t stored[BIND_SUPER_KEY_LEN];
    if (load_kv(BIND_SUPER_KEY_KV_KEY, stored, sizeof(stored)))
    {
        memcpy(out, stored, BIND_SUPER_KEY_LEN);
        return;
    }
    memcpy(out, BIND_SUPER_KEY_DEFAULT, BIND_SUPER_KEY_LEN);
}

static void publish_user_bound(void)
{
    int rc = app_event_publish(EVT_USER_BOUND, NULL, 0);
    if (rc != 0)
    {
        HONEY_PROTOCOL_LOG("L2 BIND failed to publish EVT_USER_BOUND rc=%d", rc);
    }
}

static void publish_user_unbound(void)
{
    int rc = app_event_publish(EVT_USER_UNBOUND, NULL, 0);
    if (rc != 0)
    {
        HONEY_PROTOCOL_LOG("L2 BIND failed to publish EVT_USER_UNBOUND rc=%d", rc);
    }
}

static void handle_login(const watch_l2_kv_t *kv)
{
    uint8_t stored[BIND_USER_ID_LEN];
    bool ok = valid_ascii_id(kv->val, kv->val_len) &&
              load_user_id(stored) &&
              memcmp(stored, kv->val, BIND_USER_ID_LEN) == 0;
    uint8_t status = ok ? BIND_RESULT_OK : BIND_RESULT_TIMEOUT;
    (void)send_bind_status(WATCH_L2_LOGIN_RSP, status);
    HONEY_PROTOCOL_LOG("L2 BIND login status=0x%02x", status);
    if (ok)
    {
        publish_user_bound();
    }
}

/* The screenless band has no confirmation UI. Accept an unbound device or a
 * re-login by the same user; a different user must unbind first or use the
 * authenticated super-bind path. */
static void handle_bind_request(const watch_l2_kv_t *kv)
{
    if (!valid_ascii_id(kv->val, kv->val_len))
    {
        HONEY_PROTOCOL_LOG("L2 BIND invalid user id len=%u",
                           (unsigned)kv->val_len);
        return;
    }

    uint8_t stored[BIND_USER_ID_LEN];
    if (load_user_id(stored))
    {
        if (memcmp(stored, kv->val, BIND_USER_ID_LEN) == 0)
        {
            publish_user_bound();
            (void)send_bind_status(WATCH_L2_BIND_RSP, BIND_RESULT_OK);
            HONEY_PROTOCOL_LOG("L2 BIND already bound to this user");
        }
        else
        {
            (void)send_bind_status(WATCH_L2_BIND_RSP, BIND_RESULT_REJECTED);
            HONEY_PROTOCOL_LOG("L2 BIND rejected: bound to another user");
        }
        return;
    }

    if (!save_user_id(kv->val))
    {
        (void)send_bind_status(WATCH_L2_BIND_RSP, BIND_RESULT_TIMEOUT);
        HONEY_PROTOCOL_LOG("L2 BIND save failed");
        return;
    }
    publish_user_bound();
    (void)send_bind_status(WATCH_L2_BIND_RSP, BIND_RESULT_OK);
    HONEY_PROTOCOL_LOG("L2 BIND direct accept ok");
}

static void handle_unbind(const watch_l2_kv_t *kv)
{
    (void)kv;

    delete_user_id();
    publish_user_unbound();
    HONEY_PROTOCOL_LOG("L2 BIND unbind done");
}

static void handle_super_bind(const watch_l2_kv_t *kv)
{
    if (kv->val == NULL || kv->val_len != BIND_SUPER_VALUE_LEN)
    {
        HONEY_PROTOCOL_LOG("L2 BIND super invalid len=%u",
                           (unsigned)kv->val_len);
        return;
    }

    const uint8_t *uid = kv->val;
    const uint8_t *key = kv->val + BIND_USER_ID_LEN;
    if (!valid_ascii_id(uid, BIND_USER_ID_LEN))
    {
        HONEY_PROTOCOL_LOG("L2 BIND super invalid user id");
        return;
    }

    uint8_t expected[BIND_SUPER_KEY_LEN];
    load_expected_super_key(expected);
    if (memcmp(expected, key, BIND_SUPER_KEY_LEN) != 0)
    {
        HONEY_PROTOCOL_LOG("L2 BIND super key mismatch");
        (void)send_bind_status(WATCH_L2_SUPER_BIND_RSP, SUPER_RESULT_KEY_FAIL);
        return;
    }

    uint8_t battery = 100u;
    if (app_power_get_battery(&battery) &&
        battery <= BIND_LOW_BATTERY_PERCENT)
    {
        HONEY_PROTOCOL_LOG("L2 BIND super low battery=%u", (unsigned)battery);
        (void)send_bind_status(WATCH_L2_SUPER_BIND_RSP,
                               SUPER_RESULT_LOW_BATTERY);
        return;
    }

    /* Correct factory key is the authorization on a screenless band. */
    if (!save_user_id(uid))
    {
        (void)send_bind_status(WATCH_L2_SUPER_BIND_RSP, SUPER_RESULT_TIMEOUT);
        return;
    }
    publish_user_bound();
    (void)send_bind_status(WATCH_L2_SUPER_BIND_RSP, SUPER_RESULT_OK);
    HONEY_PROTOCOL_LOG("L2 BIND super direct bind ok");
}

static void on_cmd_bind(uint8_t version, const watch_l2_kv_t *kvs, uint8_t n)
{
    if (version != 0u)
    {
        HONEY_PROTOCOL_LOG("L2 BIND unsupported version=%u", (unsigned)version);
        return;
    }

    for (uint8_t i = 0u; i < n; i++)
    {
        HONEY_PROTOCOL_LOG("L2 BIND key=0x%02x val_len=%u",
                           (unsigned)kvs[i].key, (unsigned)kvs[i].val_len);

        switch (kvs[i].key)
        {
        case WATCH_L2_BIND_REQ:
            handle_bind_request(&kvs[i]);
            return;
        case WATCH_L2_LOGIN_REQ:
            handle_login(&kvs[i]);
            return;
        case WATCH_L2_UNBIND:
            handle_unbind(&kvs[i]);
            return;
        case WATCH_L2_SUPER_BIND_REQ:
            handle_super_bind(&kvs[i]);
            return;
        default:
            break;
        }
    }
}

void watch_l2_bind_register(void)
{
    watch_l2_register(WATCH_L2_CMD_BIND, on_cmd_bind);
}
