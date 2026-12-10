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

/* EVT_GOD_SYSTEM_CONFIG_UPDATE_DONE status (last payload byte). */
#define APP_GOD_OK               0u
#define APP_GOD_BUSY             1u
#define APP_GOD_INVALID_SIZE     2u
#define APP_GOD_BAD_SEQ          3u
#define APP_GOD_INCOMPLETE       4u
#define APP_GOD_CRC_MISMATCH     5u
#define APP_GOD_NO_SESSION       6u
#define APP_GOD_INVALID_IMAGE    7u
#define APP_GOD_NO_MEMORY        8u
#define APP_GOD_WRITE_FAIL       9u
#define APP_GOD_VERIFY_FAIL      10u
#define APP_GOD_UNSUPPORTED_OP   11u

#ifdef __cplusplus
}
#endif

#endif /* __APP_GOD_H__ */
