#ifndef FLASHDB_REGISTRY_H
#define FLASHDB_REGISTRY_H

#include <flashdb.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Initialise FAL and the "env" KV database. Idempotent. */
int flashdb_registry_init(void);

/* KV database handle used by the L2 protocol (bind / factory keys). */
fdb_kvdb_t flashdb_registry_get_env_kvdb(void);

#ifdef __cplusplus
}
#endif

#endif /* FLASHDB_REGISTRY_H */
