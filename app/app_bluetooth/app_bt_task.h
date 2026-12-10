#ifndef _APP_BT_TASK_H_
#define _APP_BT_TASK_H_

#include <stdbool.h>
#include "app_msg.h"

/* Queue a message to the BT task (bt_task). */
bool app_bt_send_msg_to_bt_task(T_IO_MSG *p_msg);

/* Ask the BT task to drain app_ble_ctrl's TX queue (safe from any task). */
bool app_bt_notify_hmi_tx(void);

/* IO message used for that request. */
#define APP_BT_MSG_HMI_TX   0x0100u

#endif /* _APP_BT_TASK_H_ */
