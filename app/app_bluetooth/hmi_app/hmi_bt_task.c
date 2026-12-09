/**
*****************************************************************************************
*     Copyright(c) 2017, Realtek Semiconductor Corporation. All rights reserved.
*****************************************************************************************
   * @file      bt_task.c
   * @brief     Routines to create App task and handle events & messages
   * @author    jane
   * @date      2017-06-02
   * @version   v1.0
   **************************************************************************************
   * @attention
   * <h2><center>&copy; COPYRIGHT 2017 Realtek Semiconductor Corporation</center></h2>
   **************************************************************************************
  */

/*============================================================================*
 *                              Header Files
 *============================================================================*/
#include <os_msg.h>
#include <os_task.h>
#include <gap.h>
#include <gap_le.h>
#include <gap_bond_le.h>
#include <app_msg.h>
#include <app_timer.h>
#include "hmi_bt_task.h"
#include "app_media.h"
#include "app_record.h"
#include "app_kws.h"
#include "trace.h"
#include "hmi_ble_gap_init.h"
#include "hmi_ble_gap_msg.h"
#include "hmi_ble_profile_init.h"


#ifdef CONFIG_RTK_BT_BREDR
#include "btm.h"
#include "bt_bond.h"
#include "bt_bond_api.h"
#if defined(CONFIG_RTK_BR_PROFILE_HFP) || defined(CONFIG_RTK_BR_PROFILE_A2DP)
#include "audio.h"
#endif
#include "sysm.h"
#include "remote.h"
#include "hmi_br_edr_gap_init.h"
#include "hmi_bt_spp.h"
#include "hmi_spp_capture.h"
#ifdef CONFIG_RTK_BR_PROFILE_A2DP
#include "hmi_bt_a2dp.h"
#endif
#ifdef CONFIG_RTK_BR_PROFILE_AVRCP
#include "hmi_bt_avrcp.h"
#endif
#ifdef CONFIG_RTK_BR_PROFILE_HFP
#include "hmi_bt_hfp.h"
#endif
#ifdef CONFIG_RTK_BR_PROFILE_PAN
#include "hmi_bt_pan.h"
#endif
#endif

/** @defgroup  PERIPH_BT_TASK Peripheral BT Task
    * @brief This file handles the implementation of application task related functions.
    *
    * Create App task and handle events & messages
    * @{
    */
/*============================================================================*
 *                              Macros
 *============================================================================*/
#define BLE_TASK_PRIORITY             1         //!< Task priorities
#define BLE_TASK_STACK_SIZE           1024 * 8   //!<  Task stack size
#define MAX_NUMBER_OF_GAP_MESSAGE     0x20      //!<  GAP message queue size
#define MAX_NUMBER_OF_IO_MESSAGE      0x20      //!<  IO message queue size
#define MAX_NUMBER_OF_APP_TIMER       0x30    //!< indicate app timer queue size
#define MAX_NUMBER_OF_EVENT_MESSAGE   (MAX_NUMBER_OF_GAP_MESSAGE + MAX_NUMBER_OF_IO_MESSAGE)    //!< Event message queue size

#define PLAYBACK_POOL_SIZE                  (10*1024)
#define VOICE_POOL_SIZE                     (2*1024)
#define RECORD_POOL_SIZE                    (1*1024)
#define NOTIFICATION_POOL_SIZE              (3*1024)

/*============================================================================*
 *                              Variables
 *============================================================================*/
void *app_task_handle;   //!< APP Task handle
void *evt_queue_handle;  //!< Event queue handle
void *io_queue_handle;   //!< IO queue handle
static bool ota_only_task;

#if defined(CONFIG_RTK_BR_PROFILE_HFP) || defined(CONFIG_RTK_BR_PROFILE_A2DP)
static bool audio_ready;
#endif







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
    }
    /* The IO queue owns the payload once it has been accepted, even if the
     * wake-up event is coalesced because the event queue is temporarily full. */
    return true;
}

#ifdef CONFIG_RTK_BT_BREDR
/**
 * @brief    Contains the initialization of framework
 * @return   void
 */
static void framework_init(void)
{
    /* System Manager */
    if (sys_mgr_init(evt_queue_handle) == true)
    {
        APP_PRINT_INFO0("System manager was initialized successfully!\n");
    }
    else
    {
        APP_PRINT_ERROR0("System manager was failed to initialize!\n");
    }

    /* RemoteController Manager */
    if (remote_mgr_init(REMOTE_SESSION_ROLE_SINGLE) == true)
    {
        APP_PRINT_INFO0("Remote controll manager was initialized successfully!\n");
    }
    else
    {
        APP_PRINT_ERROR0("Remote controll manager was failed to initialize!\n");
    }

    /* Bluetooth Manager */
    if (bt_mgr_init() == true)
    {
        APP_PRINT_INFO0("Bluetooth manager was initialized successfully!\n");
    }
    else
    {
        APP_PRINT_ERROR0("Bluetooth manager was failed to initialize!\n");
    }

#if defined(CONFIG_RTK_BR_PROFILE_HFP) || defined(CONFIG_RTK_BR_PROFILE_A2DP)
    audio_ready = audio_mgr_init(13 * 1024, 2 * 1024, 1024, 8 * 1024);
    if (!audio_ready)
    {
        APP_PRINT_ERROR0("Audio manager initialization failed");
    }
    else
    {
        app_media_audio_ready();
        app_record_audio_ready();
        app_kws_audio_ready();
    }
#endif

}
#endif


/**
 * @brief        App task to handle events & messages
 * @param[in]    p_param    Parameters sending to the task
 * @return       void
 */
void bt_task_entry(void *p_param)
{
    uint8_t event;

    os_msg_queue_create(&io_queue_handle, "ioQ", MAX_NUMBER_OF_IO_MESSAGE, sizeof(T_IO_MSG));
    os_msg_queue_create(&evt_queue_handle, "evtQ", MAX_NUMBER_OF_EVENT_MESSAGE, sizeof(uint8_t));
    app_init_timer(evt_queue_handle, MAX_NUMBER_OF_APP_TIMER);

    le_gap_init(1);
#ifndef CONFIG_RTK_BT_BREDR
    /* When BREDR is enabled, gap_lib_init() is called inside hmi_br_edr_gap_init() */
    gap_lib_init();
#else
    if (ota_only_task)
    {
        gap_lib_init();
    }
#endif
    hmi_ble_gap_init();
    hmi_ble_profile_init();

    if (!ota_only_task)
    {
#ifdef CONFIG_RTK_BT_BREDR
        bt_bond_init();
        bt_bond_key_init();
        framework_init();
        hmi_br_edr_gap_init();
        hmi_bt_spp_init();
        hmi_spp_capture_init();
#ifdef CONFIG_RTK_BR_PROFILE_A2DP
        hmi_bt_a2dp_init();
#endif
#ifdef CONFIG_RTK_BR_PROFILE_AVRCP
        hmi_bt_avrcp_init();
#endif
#ifdef CONFIG_RTK_BR_PROFILE_HFP
        hmi_bt_hfp_init();
#endif
#ifdef CONFIG_RTK_BR_PROFILE_PAN
        {
            uint8_t bd_addr[6];
            gap_get_param(GAP_PARAM_BD_ADDR, bd_addr);
            hmi_bt_pan_init(bd_addr);
        }
#endif
#endif
    }
    gap_start_bt_stack(evt_queue_handle, io_queue_handle, MAX_NUMBER_OF_GAP_MESSAGE);

    while (true)
    {
        if (os_msg_recv(evt_queue_handle, &event, 0xFFFFFFFF) == true)
        {
            if (event == EVENT_IO_TO_APP)
            {
                /* Drain below so a coalesced wake-up cannot leave messages. */
            }
            else if (EVENT_GROUP(event) == EVENT_GROUP_STACK)
            {
                gap_handle_msg(event);
            }
            else if (EVENT_GROUP(event) == EVENT_GROUP_APP)
            {
                app_timer_handle_msg(event);
            }
#ifdef CONFIG_RTK_BT_BREDR
            else if (EVENT_GROUP(event) == EVENT_GROUP_FRAMEWORK)
            {
                sys_mgr_event_handle(event);
            }
#endif

            T_IO_MSG io_msg;
            while (os_msg_recv(io_queue_handle, &io_msg, 0) == true)
            {
#ifdef CONFIG_RTK_BR_PROFILE_HFP
                if (io_msg.type == HMI_PHONE_IO_MSG_TYPE)
                {
                    hmi_phone_handle_command(io_msg.u.buf);
                }
                else
#endif
#ifdef CONFIG_RTK_BR_PROFILE_AVRCP
                if (io_msg.type == HMI_MEDIA_IO_MSG_TYPE)
                {
                    hmi_media_handle_command(io_msg.u.buf);
                }
                else if (io_msg.type == HMI_MEDIA_VOLUME_IO_MSG_TYPE)
                {
                    hmi_media_handle_volume(io_msg.u.buf);
                }
                else
#endif
                {
                    hmi_handle_bt_io_msg(io_msg);
                }
            }
        }
    }
}

#include "app_module.h"
#include "hmi_ble_ctrl.h"       /* hmi_ble_ctrl_send / _receive */
#include "watch_l2.h"             /* watch_l2_handle */
#include "honey_protocol_task.h"  /* honey_protocol_task_init */

static int hmi_bt_task_init(void)
{
    ota_only_task = false;
    os_task_create(&app_task_handle, "bt_task", bt_task_entry, 0, BLE_TASK_STACK_SIZE, 2);

    /* Wire our BLE transport into the (transport-agnostic) protocol stack;
     * this is the ONLY spot where "BLE" and "protocol" meet. Component
     * side no longer knows the transport exists. */
    honey_protocol_task_init(hmi_ble_ctrl_send, hmi_ble_ctrl_receive, watch_l2_handle);
    return 0;
}

bool hmi_bt_task_start_ota_mode(void)
{
    ota_only_task = true;
    return os_task_create(&app_task_handle, "ota_task", bt_task_entry, 0,
                          BLE_TASK_STACK_SIZE, 2);
}

const app_module_t app_bluetooth_module =
{
    .name  = "bluetooth",
    .init  = hmi_bt_task_init,
};

/** @} */ /* End of group PERIPH_APP_TASK */
