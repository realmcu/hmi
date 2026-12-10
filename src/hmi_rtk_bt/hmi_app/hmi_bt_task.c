/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: LicenseRef-Realtek-5-Clause
 */

#include <os_msg.h>
#include <os_task.h>
#include <gap.h>
#include <gap_le.h>
#include <app_msg.h>
#include <sysm.h>
#include "hmi_bt_task.h"
#include "trace.h"
#include "hmi_ble_gap_init.h"
#include "hmi_ble_gap_msg.h"
#include "hmi_ble_profile_init.h"
#include "app_timer.h"
#include "hmi_br_init.h"
#include "hmi_spp_carrier.h"
#include "hmi_link_mux.h"

#define BLE_TASK_PRIORITY             1
#define BLE_TASK_STACK_SIZE           (1024 * 8)
#define MAX_NUMBER_OF_GAP_MESSAGE     0x20
#define MAX_NUMBER_OF_IO_MESSAGE      0x20
#define MAX_NUMBER_OF_APP_TIMER       0x30
#define MAX_NUMBER_OF_EVENT_MESSAGE   (MAX_NUMBER_OF_GAP_MESSAGE + MAX_NUMBER_OF_IO_MESSAGE + 0x20)

void *app_task_handle;
void *evt_queue_handle;
void *io_queue_handle;

bool hmi_send_msg_to_bt_task(T_IO_MSG *p_msg)
{
    uint8_t event = EVENT_IO_TO_APP;

    if (os_msg_send(io_queue_handle, p_msg, 0) == false)
    {
        APP_PRINT_ERROR0("send_io_msg_to_app fail io queue");
        return false;
    }
    if (os_msg_send(evt_queue_handle, &event, 0) == false)
    {
        APP_PRINT_ERROR0("send_evt_msg_to_app fail event queue");
        return false;
    }
    return true;
}

/* Runs after main() finished the early init; it only starts the stack. */
static void bt_task_entry(void *p_param)
{
    uint8_t event;

    (void)p_param;

    gap_start_bt_stack(evt_queue_handle, io_queue_handle, MAX_NUMBER_OF_GAP_MESSAGE);
    /* Radio state only; every profile is already registered. */
    hmi_br_profile_init();

    while (true)
    {
        if (os_msg_recv(evt_queue_handle, &event, 0xFFFFFFFF) == true)
        {
            if (event == EVENT_IO_TO_APP)
            {
                T_IO_MSG io_msg;
                if (os_msg_recv(io_queue_handle, &io_msg, 0) == true)
                {
                    hmi_handle_bt_io_msg(io_msg);
                }
            }
            else if (EVENT_GROUP(event) == EVENT_GROUP_STACK)
            {
                gap_handle_msg(event);
            }
            else if (EVENT_GROUP(event) == EVENT_GROUP_FRAMEWORK)
            {
                sys_mgr_event_handle(event);
            }
            else if (EVENT_GROUP(event) == EVENT_GROUP_APP)
            {
                app_timer_handle_msg(event);
            }
        }
    }
}

/* Called from main() before the BT task exists. */
void hmi_bt_early_init(void)
{
    os_msg_queue_create(&io_queue_handle, "ioQ", MAX_NUMBER_OF_IO_MESSAGE, sizeof(T_IO_MSG));
    os_msg_queue_create(&evt_queue_handle, "evtQ", MAX_NUMBER_OF_EVENT_MESSAGE, sizeof(uint8_t));

    app_init_timer(evt_queue_handle, MAX_NUMBER_OF_APP_TIMER);

    /* L0 arbitration must exist before any carrier registers itself, and the
     * BR/EDR framework must know the event queue before the stack starts. */
    hmi_link_mux_init();
    hmi_br_framework_init();

    le_gap_init(1);
    gap_lib_init();
    hmi_ble_gap_init();
    /* BR/EDR parameters are latched by gap_start_bt_stack(), so they have to
     * be set between gap_lib_init() and that call. */
    hmi_br_gap_init();

    /* Profile registration, in the demo's order: SDP record and RFCOMM service
     * first, then the LE GATT services. No retries anywhere -- from this
     * context every request is queued for the stack to apply at start-up. */
    hmi_spp_carrier_init();
    hmi_ble_profile_init();
}

void hmi_bt_task_init(void)
{
    os_task_create(&app_task_handle, "bt_task", bt_task_entry, 0, BLE_TASK_STACK_SIZE, 3);
}

void *hmi_bt_get_evt_queue(void)
{
    return evt_queue_handle;
}
