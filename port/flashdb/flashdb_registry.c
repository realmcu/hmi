/*
 * Minimal FlashDB registry for the RTL8762D: one KV database ("env") on the
 * FAL partition of the same name. TSDB / BigFile instances from the watch are
 * not ported yet; app_protocol only needs the KV handle.
 */
#include <flashdb.h>
#include <fal.h>

#include "flashdb_registry.h"

static struct fdb_kvdb s_env_kvdb;
static int s_init_state;      /* 0 = idle, 1 = ready, negative = failed */

int flashdb_registry_init(void)
{
    if (s_init_state == 1)
    {
        return 0;
    }
    if (s_init_state < 0)
    {
        return s_init_state;
    }

    fal_init();

    fdb_err_t err = fdb_kvdb_init(&s_env_kvdb, "env", "env", NULL, NULL);
    if (err != FDB_NO_ERR)
    {
        s_init_state = -1;
        return -1;
    }

    s_init_state = 1;
    return 0;
}

fdb_kvdb_t flashdb_registry_get_env_kvdb(void)
{
    if (flashdb_registry_init() != 0)
    {
        return NULL;
    }
    return &s_env_kvdb;
}
