#ifndef _WATCH_L2_CMD_HEALTH_H_
#define _WATCH_L2_CMD_HEALTH_H_

#include "watch_l2_cmd_ids.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* CMD 0x05, L2 version 1. Wire authority: HoneyProtocol
 * docs/protocol/0x05-data.rst. */
#define WATCH_L2_HEALTH_VER             0x10u

#define WATCH_L2_HEALTH_KEY_REQUEST_ALL  0x00u
#define WATCH_L2_HEALTH_KEY_ACTIVITY_REQ 0x01u
#define WATCH_L2_HEALTH_KEY_ACTIVITY     0x21u
#define WATCH_L2_HEALTH_KEY_SLEEP        0x22u
#define WATCH_L2_HEALTH_KEY_SYNC_START   0x40u
#define WATCH_L2_HEALTH_KEY_SYNC_END     0x41u
#define WATCH_L2_HEALTH_KEY_SYNC_ACK     0x42u
#define WATCH_L2_HEALTH_KEY_TODAY_REQ    0x60u
#define WATCH_L2_HEALTH_KEY_TODAY_DATA   0x61u

#define WATCH_L2_HEALTH_REC_SIZE        18u
#define WATCH_L2_HEALTH_RECS_MAX        8u

void watch_l2_health_register(void);
bool watch_l2_health_sync_is_active(void);

#ifdef __cplusplus
}
#endif

#endif /* _WATCH_L2_CMD_HEALTH_H_ */
