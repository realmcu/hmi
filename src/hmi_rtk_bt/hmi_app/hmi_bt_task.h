/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: LicenseRef-Realtek-5-Clause
 */

#ifndef _HMI_BT_TASK_H_
#define _HMI_BT_TASK_H_
#include "app_msg.h"
#include "stdbool.h"

/** Call from main() before hmi_bt_task_init(). */
void hmi_bt_early_init(void);

/** Create the BT task: starts the stack and dispatches messages. */
void hmi_bt_task_init(void);

/**
 * @brief  Post an IO message to the BT task queue.
 * @param  p_msg  Pointer to the IO message to enqueue.
 * @return true   Message enqueued successfully.
 * @return false  Failed to enqueue (queue full or send error).
 */
bool hmi_send_msg_to_bt_task(T_IO_MSG *p_msg);

/** BT task event queue, valid after the task starts. */
void *hmi_bt_get_evt_queue(void);

#endif

