/*
 * app_ble_adv.c
 *
 * First bring-up step: start a connectable advertisement and log every GAP
 * state change. No GATT service and no protocol yet.
 *
 * The RTL8762D GAP stack is started from a task, as in
 * sdk/src/sample/ble_peripheral/app_task.c: the queues and
 * gap_start_bt_stack() need a running scheduler, and the stack reports device
 * state changes through the IO message queue, not through le_register_app_cb.
 */
#include <string.h>

#include <app_msg.h>
#include <gap.h>
#include <gap_le.h>
#include <gap_adv.h>
#include <gap_msg.h>
#include <os_msg.h>
#include <os_task.h>
#include <trace.h>

#include "app_module.h"
#include "app_log.h"

APP_LOG_MODULE_REGISTER(ble_adv);

#define APP_BLE_ADV_NAME            "WB-8762D"
#define APP_BLE_ADV_INTERVAL_MIN    320u   /* 0.625 ms units -> 200 ms */
#define APP_BLE_ADV_INTERVAL_MAX    320u

#define BLE_TASK_NAME               "ble_task"
#define BLE_TASK_STACK              2048u
#define BLE_TASK_PRIORITY           2u
#define BLE_IO_QUEUE_NUM            10u
#define BLE_EVT_QUEUE_NUM           10u
#define BLE_GAP_MSG_NUM             0x20u

static const uint8_t s_adv_data[] =
{
    0x02, GAP_ADTYPE_FLAGS,
    GAP_ADTYPE_FLAGS_LIMITED | GAP_ADTYPE_FLAGS_BREDR_NOT_SUPPORTED,
    0x09, GAP_ADTYPE_LOCAL_NAME_COMPLETE,
    'W', 'B', '-', '8', '7', '6', '2', 'D',
};

static const uint8_t s_scan_rsp_data[] =
{
    0x03, GAP_ADTYPE_APPEARANCE,
    0x00, 0x00,                       /* GAP_GATT_APPEARANCE_UNKNOWN */
};

static void *s_io_queue;
static void *s_evt_queue;
static void *s_ble_task;
static T_GAP_DEV_STATE  s_dev_state = {0};

/* SWD-readable bring-up probes. */
volatile unsigned int g_adv_stage;
volatile unsigned int g_adv_start_ret;
volatile unsigned int g_ble_state;

static T_APP_RESULT app_ble_adv_gap_cb(uint8_t cb_type, void *p_cb_data)
{
    switch (cb_type)
    {
    case GAP_MSG_LE_ADV_UPDATE_PARAM:
        {
            T_LE_CB_DATA *p_data = (T_LE_CB_DATA *)p_cb_data;
            APP_LOGI("adv param rsp cause 0x%x",
                     p_data->p_le_adv_update_param_rsp->cause);
        }
        break;

    default:
        break;
    }

    return APP_RESULT_SUCCESS;
}

static void app_ble_adv_handle_io_msg(const T_IO_MSG *io_msg)
{
    if (io_msg->type != IO_MSG_TYPE_BT_STATUS)
    {
        return;
    }

    switch (io_msg->subtype)
    {
    case GAP_MSG_LE_DEV_STATE_CHANGE:
        {
            T_GAP_DEV_STATE_CHANGE st;
            memcpy(&st, &io_msg->u.param, sizeof(st));

            APP_LOGI("dev state: init %d adv %d cause 0x%x",
                     st.new_state.gap_init_state, st.new_state.gap_adv_state,
                     st.cause);
            g_ble_state = ((unsigned int)st.new_state.gap_init_state << 8) |
                          st.new_state.gap_adv_state;

            if (st.new_state.gap_init_state == GAP_INIT_STATE_STACK_READY &&
                s_dev_state.gap_init_state != GAP_INIT_STATE_STACK_READY)
            {
                T_GAP_CAUSE cause = le_adv_start();
                g_adv_start_ret = (unsigned int)cause;
                g_adv_stage = 5u;
                APP_LOGI("le_adv_start -> 0x%x", cause);
            }
            s_dev_state = st.new_state;
        }
        break;

    case GAP_MSG_LE_CONN_STATE_CHANGE:
        {
            T_GAP_CONN_STATE_CHANGE st;
            memcpy(&st, &io_msg->u.param, sizeof(st));

            APP_LOGI("conn state %d cause 0x%x", st.new_state, st.disc_cause);
            if (st.new_state == GAP_CONN_STATE_DISCONNECTED)
            {
                (void)le_adv_start();
            }
        }
        break;

    default:
        break;
    }
}

static void ble_stack_task(void *param)
{
    uint8_t event;
    T_IO_MSG io_msg;

    (void)param;

    os_msg_queue_create(&s_io_queue, BLE_IO_QUEUE_NUM, sizeof(T_IO_MSG));
    os_msg_queue_create(&s_evt_queue, BLE_EVT_QUEUE_NUM, sizeof(uint8_t));
    gap_start_bt_stack(s_evt_queue, s_io_queue, BLE_GAP_MSG_NUM);
    g_adv_stage = 4u;
    APP_LOGI("bt stack started");

    for (;;)
    {
        if (!os_msg_recv(s_evt_queue, &event, 0xFFFFFFFFu))
        {
            continue;
        }

        if (event == EVENT_IO_TO_APP)
        {
            if (os_msg_recv(s_io_queue, &io_msg, 0u))
            {
                app_ble_adv_handle_io_msg(&io_msg);
            }
        }
        else
        {
            gap_handle_msg(event);
        }
    }
}

static int app_ble_adv_init(void)
{
    uint8_t  device_name[GAP_DEVICE_NAME_LEN] = APP_BLE_ADV_NAME;
    uint16_t appearance = GAP_GATT_APPEARANCE_UNKNOWN;
    uint8_t  adv_evt_type = GAP_ADTYPE_ADV_IND;
    uint8_t  adv_direct_type = GAP_REMOTE_ADDR_LE_PUBLIC;
    uint8_t  adv_direct_addr[GAP_BD_ADDR_LEN] = {0};
    uint8_t  adv_chann_map = GAP_ADVCHAN_ALL;
    uint8_t  adv_filter_policy = GAP_ADV_FILTER_ANY;
    uint16_t adv_int_min = APP_BLE_ADV_INTERVAL_MIN;
    uint16_t adv_int_max = APP_BLE_ADV_INTERVAL_MAX;

    APP_LOGI("init");
    g_adv_stage = 1u;

    if (!le_gap_init(1))
    {
        APP_LOGE("le_gap_init failed");
        return -1;
    }
    g_adv_stage = 2u;

    gap_lib_init();
    le_register_app_cb(app_ble_adv_gap_cb);

    le_set_gap_param(GAP_PARAM_DEVICE_NAME, GAP_DEVICE_NAME_LEN, device_name);
    le_set_gap_param(GAP_PARAM_APPEARANCE, sizeof(appearance), &appearance);

    le_adv_set_param(GAP_PARAM_ADV_EVENT_TYPE, sizeof(adv_evt_type), &adv_evt_type);
    le_adv_set_param(GAP_PARAM_ADV_DIRECT_ADDR_TYPE, sizeof(adv_direct_type), &adv_direct_type);
    le_adv_set_param(GAP_PARAM_ADV_DIRECT_ADDR, sizeof(adv_direct_addr), adv_direct_addr);
    le_adv_set_param(GAP_PARAM_ADV_CHANNEL_MAP, sizeof(adv_chann_map), &adv_chann_map);
    le_adv_set_param(GAP_PARAM_ADV_FILTER_POLICY, sizeof(adv_filter_policy), &adv_filter_policy);
    le_adv_set_param(GAP_PARAM_ADV_INTERVAL_MIN, sizeof(adv_int_min), &adv_int_min);
    le_adv_set_param(GAP_PARAM_ADV_INTERVAL_MAX, sizeof(adv_int_max), &adv_int_max);
    le_adv_set_param(GAP_PARAM_ADV_DATA, sizeof(s_adv_data), (void *)s_adv_data);
    le_adv_set_param(GAP_PARAM_SCAN_RSP_DATA, sizeof(s_scan_rsp_data), (void *)s_scan_rsp_data);
    g_adv_stage = 3u;

    if (!os_task_create(&s_ble_task, BLE_TASK_NAME, ble_stack_task, NULL,
                        BLE_TASK_STACK, BLE_TASK_PRIORITY))
    {
        APP_LOGE("ble task create failed");
        return -2;
    }

    APP_LOGI("init done, name %s", TRACE_STRING(APP_BLE_ADV_NAME));
    return 0;
}

const app_module_t app_ble_adv_module =
{
    .name = "ble_adv",
    .init = app_ble_adv_init,
};
