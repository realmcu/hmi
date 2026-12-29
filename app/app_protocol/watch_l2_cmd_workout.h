#ifndef _WATCH_L2_CMD_WORKOUT_H_
#define _WATCH_L2_CMD_WORKOUT_H_

#include "watch_l2.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Workout block of CMD 0x11, keys 0x60..0x6A. Wire authority: HoneyProtocol
 * docs/protocol/0x11-measurement.rst. The 0x11 handler forwards the keys. */

#define WATCH_L2_WORKOUT_KEY_FIRST   0x60u
#define WATCH_L2_WORKOUT_KEY_LAST    0x6Au

void watch_l2_workout_register(void);
void watch_l2_workout_handle(const watch_l2_kv_t *kv);

#ifdef __cplusplus
}
#endif

#endif /* _WATCH_L2_CMD_WORKOUT_H_ */
