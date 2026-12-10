#ifndef _APP_BT_TASK_H_
#define _APP_BT_TASK_H_

#include <stdbool.h>
#include "app_msg.h"

/* Queue a message to the BT task (bt_task). */
bool app_bt_send_msg_to_bt_task(T_IO_MSG *p_msg);

#endif /* _APP_BT_TASK_H_ */
