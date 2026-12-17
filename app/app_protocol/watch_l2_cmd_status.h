#ifndef _WATCH_L2_CMD_STATUS_H_
#define _WATCH_L2_CMD_STATUS_H_

#include "watch_l2_cmd_ids.h"

#ifdef __cplusplus
extern "C" {
#endif

/* CMD 0x16 keys. */
#define WATCH_L2_STATUS_GET      0x01u  /* App -> Device, empty value */
#define WATCH_L2_STATUS_VALUE    0x02u  /* Device -> App */

void watch_l2_status_register(void);

#ifdef __cplusplus
}
#endif

#endif /* _WATCH_L2_CMD_STATUS_H_ */
