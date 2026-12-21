/*
 * app_ble_gap_msg.c
 *
 * GAP message handling of the BT task, modelled on the watch file of the same
 * name: track the device/connection state and keep the advertisement running.
 */
#include <string.h>

#include <app_msg.h>
#include <gap.h>
#include <gap_adv.h>
#include <gap_bond_le.h>
#include <gap_conn_le.h>
#include <trace.h>

#include "app_ble_gap_init.h"
#include "app_ble_gap_msg.h"
#include "app_ble_ctrl.h"
#include "app_bt_task.h"
#include "app_event.h"
#include "app_event_defs.h"
#include "app_ota.h"
#include "dfu_application.h"
#include "dfu_flash.h"
#include "dfu_service.h"

/* Defined in the SDK's dfu_application.c, but not exported by its header. */
extern void dfu_peripheral_handle_gap_msg(T_IO_MSG *p_gap_msg);

#define APP_BLE_ADV_RESTART_DELAY_MS    400u

static uint8_t s_adv_state = GAP_ADV_STATE_IDLE;
static uint8_t s_adv_retry;
static uint8_t s_conn_state = GAP_CONN_STATE_DISCONNECTED;

/* SWD-readable bring-up probes. */
volatile unsigned int g_adv_start_ret;
volatile unsigned int g_ble_state;

/* Publish [interval, latency, supervision timeout, MTU] for the L2 conn-param
 * cache, mirroring the watch's update_conn_info(). */
static void app_ble_publish_conn_info(uint8_t conn_id)
{
    uint16_t info[4] = {0u};

    (void)le_get_conn_param(GAP_PARAM_CONN_INTERVAL, &info[0], conn_id);
    (void)le_get_conn_param(GAP_PARAM_CONN_LATENCY, &info[1], conn_id);
    (void)le_get_conn_param(GAP_PARAM_CONN_TIMEOUT, &info[2], conn_id);
    (void)le_get_conn_param(GAP_PARAM_CONN_MTU_SIZE, &info[3], conn_id);

    (void)app_event_publish(EVT_BLE_CONN_PARAM, info, sizeof(info));
}

void app_ble_gap_start_adv(void)
{
    if (s_conn_state != GAP_CONN_STATE_DISCONNECTED)
    {
        return;
    }
    if (s_adv_state == GAP_ADV_STATE_ADVERTISING || s_adv_state == GAP_ADV_STATE_START)
    {
        return;
    }

    T_GAP_CAUSE cause = le_adv_start();
    g_adv_start_ret = (unsigned int)cause;

    if (cause == GAP_CAUSE_SUCCESS)
    {
        s_adv_retry = 0u;
        DBG_DIRECT("wristband: adv start ok");
        APP_PRINT_INFO0("app_ble_gap_start_adv: requested");
    }
    else
    {
        s_adv_retry++;
        APP_PRINT_WARN2("app_ble_gap_start_adv: cause 0x%x, retry #%d",
                        cause, s_adv_retry);
    }
}

uint8_t app_ble_gap_get_adv_state(void)
{
    return s_adv_state;
}

static void app_bt_handle_dev_state(const T_GAP_DEV_STATE_CHANGE *state)
{
    s_adv_state = state->new_state.gap_adv_state;
    g_ble_state = ((unsigned int)state->new_state.gap_init_state << 8) |
                  state->new_state.gap_adv_state;

    APP_PRINT_INFO3("dev state: init %d adv %d cause 0x%x",
                    state->new_state.gap_init_state,
                    state->new_state.gap_adv_state,
                    state->cause);

    if (state->new_state.gap_init_state == GAP_INIT_STATE_STACK_READY)
    {
        app_ble_gap_start_adv_after_init();
    }
    else if ((state->new_state.gap_adv_state == GAP_ADV_STATE_IDLE) &&
             (s_conn_state == GAP_CONN_STATE_DISCONNECTED))
    {
        if (state->new_state.gap_adv_sub_state != GAP_ADV_TO_IDLE_CAUSE_CONN)
        {
            app_ble_gap_start_adv();
        }
    }
}

static void app_bt_handle_conn_state(const T_GAP_CONN_STATE_CHANGE *state)
{
    s_conn_state = state->new_state;
    APP_PRINT_INFO3("conn state: conn_id %d new_state %d disc_cause 0x%x",
                    state->conn_id, state->new_state, state->disc_cause);

    if (state->new_state == GAP_CONN_STATE_DISCONNECTED)
    {
        app_ble_ctrl_set_connection(state->conn_id, false);
        (void)app_event_publish(EVT_BLE_DISCONNECTED, NULL, 0u);
        s_adv_state = GAP_ADV_STATE_IDLE;

        uint8_t reset_mode = 0u;
        if (app_ota_take_active_reset_request(&reset_mode))
        {
            /* Silent OTA completed: the image in the temp bank is marked
             * ready.  Reset so the bootloader copies it into the active bank
             * (mode 1 asks for the dedicated OTA mode instead, used when the
             * temp bank could not hold every image at once). */
            if (reset_mode != 0u)
            {
                dfu_switch_to_ota_mode();
            }
            else
            {
                dfu_fw_reboot(true);
            }
            return;
        }

        if (app_ota_take_switch_request())
        {
            /* The phone asked for the dedicated OTA mode; reset with the AON
             * flag set so the SDK's dfu_main() advertises the DFU service. */
            dfu_switch_to_ota_mode();
            return;
        }
        app_ble_gap_start_adv();
    }
    else if (state->new_state == GAP_CONN_STATE_CONNECTED)
    {
        app_ble_ctrl_set_connection(state->conn_id, true);
        (void)app_event_publish(EVT_BLE_CONNECTED, NULL, 0u);
        app_ble_publish_conn_info(state->conn_id);
    }
}

void app_bt_handle_bt_io_msg(T_IO_MSG io_msg)
{
    if ((io_msg.type == IO_MSG_TYPE_OTHERS) && (io_msg.subtype == APP_BT_MSG_HMI_TX))
    {
        app_ble_ctrl_tx_pump();
        return;
    }

    if (io_msg.type == IO_MSG_TYPE_DFU_VALID_FW)
    {
        dfu_service_handle_valid_fw((uint8_t)io_msg.u.param);
        return;
    }

    if (io_msg.type != IO_MSG_TYPE_BT_STATUS)
    {
        return;
    }

    switch (io_msg.subtype)
    {
    case GAP_MSG_LE_DEV_STATE_CHANGE:
        {
            T_GAP_DEV_STATE_CHANGE state;
            memcpy(&state, &io_msg.u.param, sizeof(state));
            app_bt_handle_dev_state(&state);
        }
        break;

    case GAP_MSG_LE_CONN_STATE_CHANGE:
        {
            T_GAP_CONN_STATE_CHANGE state;
            memcpy(&state, &io_msg.u.param, sizeof(state));
            app_bt_handle_conn_state(&state);
        }
        break;

    case GAP_MSG_LE_CONN_PARAM_UPDATE:
        {
            T_GAP_CONN_PARAM_UPDATE update;
            memcpy(&update, &io_msg.u.param, sizeof(update));
            if (update.status == GAP_CONN_PARAM_UPDATE_STATUS_SUCCESS)
            {
                app_ble_publish_conn_info(update.conn_id);
            }
            /* During silent OTA the DFU service asks for new connection
             * parameters and waits for the SDK to report the result back to
             * the phone. */
            if (is_ota_procedure)
            {
                dfu_peripheral_handle_gap_msg(&io_msg);
            }
        }
        break;

    case GAP_MSG_LE_CONN_MTU_INFO:
        {
            T_GAP_CONN_MTU_INFO mtu;
            memcpy(&mtu, &io_msg.u.param, sizeof(mtu));
            APP_PRINT_INFO2("BLE MTU update: conn_id=%u mtu=%u",
                            (unsigned)mtu.conn_id, (unsigned)mtu.mtu_size);
            app_ble_publish_conn_info(mtu.conn_id);
        }
        break;

    default:
        break;
    }
}
