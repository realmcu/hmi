/*
 * app_bt_task.c
 *
 * BT task entry of the app layer, modelled on the watch project but BLE only:
 * creates the io/evt queues, brings up the GAP stack and dispatches the stack
 * messages. Classic Bluetooth (CONFIG_RTK_BT_BREDR) and the audio profiles are
 * not part of the RTL8762D build.
 */
#include <os_msg.h>
#include <os_task.h>

#include <app_msg.h>
#include <gap.h>
#include <gap_le.h>
#include <trace.h>

#include "app_bt_task.h"
#include "app_ble_ctrl.h"
#include "app_log.h"
#include "app_ble_gap_init.h"
#include "app_ble_gap_msg.h"
#include "app_ble_profile_init.h"
#include "app_module.h"

#include "honey_protocol_task.h"
#include "watch_l2.h"

#define BT_TASK_NAME                 "bt_task"
#define BT_TASK_STACK_SIZE           (1024 * 4)
#define BT_TASK_PRIORITY             2

#define MAX_NUMBER_OF_GAP_MESSAGE    0x20
#define MAX_NUMBER_OF_IO_MESSAGE     0x20
#define MAX_NUMBER_OF_EVENT_MESSAGE  (MAX_NUMBER_OF_GAP_MESSAGE + MAX_NUMBER_OF_IO_MESSAGE)

void *app_task_handle;   /* BT task handle */
void *evt_queue_handle;  /* event queue (stack events + IO wakeups) */
void *io_queue_handle;   /* IO message queue */

static void app_bt_task_entry(void *p_param)
{
    uint8_t event;
    T_IO_MSG io_msg;

    (void)p_param;

    os_msg_queue_create(&io_queue_handle, MAX_NUMBER_OF_IO_MESSAGE, sizeof(T_IO_MSG));
    os_msg_queue_create(&evt_queue_handle, MAX_NUMBER_OF_EVENT_MESSAGE, sizeof(uint8_t));

    le_gap_init(1);
    gap_lib_init();
    app_ble_gap_init();
    app_ble_profile_init();

    gap_start_bt_stack(evt_queue_handle, io_queue_handle, MAX_NUMBER_OF_GAP_MESSAGE);
    APP_LOGI("bt stack started");

    for (;;)
    {
        if (!os_msg_recv(evt_queue_handle, &event, 0xFFFFFFFFu))
        {
            continue;
        }

        if (event == EVENT_IO_TO_APP)
        {
            while (os_msg_recv(io_queue_handle, &io_msg, 0u))
            {
                app_bt_handle_bt_io_msg(io_msg);
            }
        }
        else
        {
            gap_handle_msg(event);
        }
    }
}

bool app_bt_send_msg_to_bt_task(T_IO_MSG *p_msg)
{
    if ((p_msg == NULL) || (io_queue_handle == NULL))
    {
        return false;
    }
    if (!os_msg_send(io_queue_handle, p_msg, 0u))
    {
        return false;
    }

    /* The BT task blocks on evt_queue_handle and only drains the IO queue
     * after an EVENT_IO_TO_APP wake-up, so post one as well. */
    uint8_t event = EVENT_IO_TO_APP;
    if (!os_msg_send(evt_queue_handle, &event, 0u))
    {
        /* The IO message is already queued; a coalesced wake-up is enough for
         * the drain loop to pick it up. Do not report the send as failed. */
        APP_LOGW("BT wake-up queue full");
    }
    return true;
}

bool app_bt_notify_hmi_tx(void)
{
    T_IO_MSG msg;
    msg.type = IO_MSG_TYPE_OTHERS;
    msg.subtype = APP_BT_MSG_HMI_TX;
    msg.u.param = 0u;

    return app_bt_send_msg_to_bt_task(&msg);
}

static int app_bt_task_init(void)
{
    if (!os_task_create(&app_task_handle, BT_TASK_NAME, app_bt_task_entry, NULL,
                        BT_TASK_STACK_SIZE, BT_TASK_PRIORITY))
    {
        APP_LOGE("failed to create %s", TRACE_STRING(BT_TASK_NAME));
        return -1;
    }

    /* Wire the BLE transport into the transport-agnostic protocol stack. */
    honey_protocol_task_init(app_ble_ctrl_send, app_ble_ctrl_receive, watch_l2_handle);

    return 0;
}

const app_module_t app_bluetooth_module =
{
    .name = "bluetooth",
    .init = app_bt_task_init,
};

APP_MODULE_REGISTER(app_bluetooth_module, 110);
