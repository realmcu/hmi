#ifndef _WATCH_L2_CMD_GESTURE_H_
#define _WATCH_L2_CMD_GESTURE_H_

#include "watch_l2_cmd_ids.h"

#ifdef __cplusplus
extern "C" {
#endif

/* CMD 0x18 gesture / double-pinch command keys. */
#define WATCH_L2_GESTURE_PINCH_EVENT  0x01u  /* Dev -> App, push on detection */
#define WATCH_L2_GESTURE_GET_STATE    0x02u  /* App -> Dev, empty value */
#define WATCH_L2_GESTURE_STATE        0x03u  /* Dev -> App, last score + count */

/* Value layout for PINCH_EVENT / STATE (3 bytes, big-endian):
 *   [0]   score, last pinch window probability, percent (0..100)
 *   [1:3] count, pinch events since boot (uint16, saturates at 0xFFFF) */
#define WATCH_L2_GESTURE_VALUE_LEN    3u

void watch_l2_gesture_register(void);

#ifdef __cplusplus
}
#endif

#endif /* _WATCH_L2_CMD_GESTURE_H_ */
