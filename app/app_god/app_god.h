#ifndef __APP_GOD_H__
#define __APP_GOD_H__

#include "app_module.h"
#include "app_event_defs.h"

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
#define APP_GOD_OK               EVT_GOD_STATUS_OK
#define APP_GOD_BUSY             EVT_GOD_STATUS_BUSY
#define APP_GOD_INVALID_SIZE     EVT_GOD_STATUS_INVALID_SIZE
#define APP_GOD_BAD_SEQ          EVT_GOD_STATUS_BAD_SEQ
#define APP_GOD_INCOMPLETE       EVT_GOD_STATUS_INCOMPLETE
#define APP_GOD_CRC_MISMATCH     EVT_GOD_STATUS_CRC_MISMATCH
#define APP_GOD_NO_SESSION       EVT_GOD_STATUS_NO_SESSION
#define APP_GOD_INVALID_IMAGE    EVT_GOD_STATUS_INVALID_IMAGE
#define APP_GOD_NO_MEMORY        EVT_GOD_STATUS_NO_MEMORY
#define APP_GOD_WRITE_FAIL       EVT_GOD_STATUS_WRITE_FAIL
#define APP_GOD_VERIFY_FAIL      EVT_GOD_STATUS_VERIFY_FAIL
#define APP_GOD_UNSUPPORTED_OP   EVT_GOD_STATUS_UNSUPPORTED_OP

#ifdef __cplusplus
}
#endif

#endif /* __APP_GOD_H__ */
