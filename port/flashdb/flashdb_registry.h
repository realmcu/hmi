#ifndef FLASHDB_REGISTRY_H
#define FLASHDB_REGISTRY_H

#include <flashdb.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initialise FAL, the "env" KV database and the "pedo" TSDB. Idempotent. */
int flashdb_registry_init(void);

/* KV database handle used by the L2 protocol (bind / factory keys). */
fdb_kvdb_t flashdb_registry_get_env_kvdb(void);

/* Pedometer TSDB ("pedo" on the fdb_tsdb1 partition). */
fdb_tsdb_t flashdb_registry_get_pedo_tsdb(void);

#ifdef FDB_USING_BF
/* Asset big-file store (directory in env KVDB, data in bf_data). */
fdb_bf_t flashdb_registry_get_asset_bf(void);
#endif

/* Wall-clock seconds from /dev/rtc0, used as the TSDB time source. */
fdb_time_t flashdb_get_time(void);

#ifdef __cplusplus
}
#endif

#endif /* FLASHDB_REGISTRY_H */
