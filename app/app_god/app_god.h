#ifndef __APP_GOD_H__
#define __APP_GOD_H__

#include "app_module.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file  app_god.h
 * @brief Privileged ("god view") operations.
 *
 * The protocol layer owns the session buffer and publishes END with
 * {buffer, size}; this module validates/writes it and publishes DONE with
 * {buffer, status} so the protocol layer can release the buffer. Event IDs
 * and payload layouts live in app_event_defs.h.
 */

extern const app_module_t app_god_module;

#ifdef __cplusplus
}
#endif

#endif /* __APP_GOD_H__ */
