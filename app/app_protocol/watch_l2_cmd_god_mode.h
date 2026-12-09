#ifndef _WATCH_L2_CMD_GOD_MODE_H_
#define _WATCH_L2_CMD_GOD_MODE_H_

#include "watch_l2_cmd_ids.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 0x15 god mode: privileged debug channel. The system-config update is a
 * START / READY / DATA* / END / RESULT session carried by five keys.
 *
 * This header only owns the wire keys and statuses. The protocol layer owns
 * the session buffer/CRC; app_god owns image validation, flash writes and
 * reboot policy. */
#define WATCH_L2_GOD_MODE_SYSTEM_CONFIG_UPDATE_REQUEST 0x01u
#define WATCH_L2_GOD_MODE_SYSTEM_CONFIG_UPDATE_READY   0x02u
#define WATCH_L2_GOD_MODE_SYSTEM_CONFIG_UPDATE_DATA    0x03u
#define WATCH_L2_GOD_MODE_SYSTEM_CONFIG_UPDATE_END     0x04u
#define WATCH_L2_GOD_MODE_SYSTEM_CONFIG_UPDATE_RESULT  0x05u

/* UPDATE_READY status. */
#define WATCH_L2_GOD_MODE_READY_OK           0x00u
#define WATCH_L2_GOD_MODE_READY_BUSY         0x01u
#define WATCH_L2_GOD_MODE_READY_INVALID_SIZE 0x02u
#define WATCH_L2_GOD_MODE_READY_NO_MEMORY    0x03u

/* UPDATE_RESULT status. */
#define WATCH_L2_GOD_MODE_RESULT_OK           0x00u
#define WATCH_L2_GOD_MODE_RESULT_CRC_MISMATCH 0x01u
#define WATCH_L2_GOD_MODE_RESULT_INCOMPLETE   0x02u
#define WATCH_L2_GOD_MODE_RESULT_NO_SESSION   0x03u
#define WATCH_L2_GOD_MODE_RESULT_INVALID_IMAGE 0x04u
#define WATCH_L2_GOD_MODE_RESULT_NO_MEMORY     0x05u
#define WATCH_L2_GOD_MODE_RESULT_WRITE_FAIL    0x06u
#define WATCH_L2_GOD_MODE_RESULT_VERIFY_FAIL   0x07u

/* Value of a response for a key the firmware does not define. */
#define WATCH_L2_GOD_MODE_STATUS_UNSUPPORTED_KEY 0x7Fu

/* Largest DATA payload the phone may put in one L2 frame. */
#define WATCH_L2_GOD_MODE_CHUNK_MAX 1024u

void watch_l2_god_mode_register(void);

#ifdef __cplusplus
}
#endif

#endif /* _WATCH_L2_CMD_GOD_MODE_H_ */
