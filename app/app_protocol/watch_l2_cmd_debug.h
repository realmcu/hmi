#ifndef _WATCH_L2_CMD_DEBUG_H_
#define _WATCH_L2_CMD_DEBUG_H_

#include "watch_l2_cmd_ids.h"

#ifdef __cplusplus
extern "C" {
#endif

/* CMD 0x17 debug command keys. */
#define WATCH_L2_DEBUG_GET_6AXIS     0x00u  /* App -> Dev, empty value */
#define WATCH_L2_DEBUG_RETURN_6AXIS  0x01u  /* Dev -> App, 20 x 12-byte samples */
#define WATCH_L2_DEBUG_STREAM        0x02u  /* App -> Dev action / Dev -> App state */

#define WATCH_L2_DEBUG_STREAM_STOP   0x00u  /* STREAM value: stop pushing */
#define WATCH_L2_DEBUG_STREAM_START  0x01u  /* STREAM value: keep pushing */

#define WATCH_L2_DEBUG_SAMPLES       20u
#define WATCH_L2_DEBUG_SAMPLE_LEN    12u
#define WATCH_L2_DEBUG_VALUE_LEN     (WATCH_L2_DEBUG_SAMPLES * WATCH_L2_DEBUG_SAMPLE_LEN)

void watch_l2_debug_register(void);

#ifdef __cplusplus
}
#endif

#endif /* _WATCH_L2_CMD_DEBUG_H_ */
