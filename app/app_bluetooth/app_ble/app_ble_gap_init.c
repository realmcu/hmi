/*
 * app_ble_gap_init.c
 *
 * GAP parameters of the RTL8762D wristband: device name, appearance and the
 * connectable advertisement. Modelled on the watch file of the same name; the
 * OTA advertisement branches and the random-address identity are not ported
 * yet, so the board advertises on its public address.
 */
#include <string.h>

#include <app_msg.h>
#include <gap.h>
#include <gap_adv.h>
#include <gap_bond_le.h>
#include <gap_le.h>
#include <trace.h>

#include "app_ble_gap_cb.h"
#include "app_ble_gap_init.h"
#include "app_ble_gap_msg.h"

#define APP_BLE_ADV_NAME            "WB-8762D"
#define DEFAULT_ADVERTISING_INTERVAL_MIN    320
#define DEFAULT_ADVERTISING_INTERVAL_MAX    320

static const uint8_t adv_data[] =
{
    0x02, GAP_ADTYPE_FLAGS,
    GAP_ADTYPE_FLAGS_LIMITED | GAP_ADTYPE_FLAGS_BREDR_NOT_SUPPORTED,
    0x09, GAP_ADTYPE_LOCAL_NAME_COMPLETE,
    'W', 'B', '-', '8', '7', '6', '2', 'D',
};

static const uint8_t scan_rsp_data[] =
{
    0x03, GAP_ADTYPE_APPEARANCE,
    0x00, 0x00,                       /* GAP_GATT_APPEARANCE_UNKNOWN */
};

/* SWD-readable bring-up probe. */
volatile unsigned int g_adv_stage;

void app_ble_gap_init(void)
{
    uint8_t  device_name[GAP_DEVICE_NAME_LEN] = APP_BLE_ADV_NAME;
    uint16_t appearance = GAP_GATT_APPEARANCE_UNKNOWN;
    uint8_t  adv_evt_type = GAP_ADTYPE_ADV_IND;
    uint8_t  adv_direct_type = GAP_REMOTE_ADDR_LE_PUBLIC;
    uint8_t  adv_direct_addr[GAP_BD_ADDR_LEN] = {0};
    uint8_t  adv_chann_map = GAP_ADVCHAN_ALL;
    uint8_t  adv_filter_policy = GAP_ADV_FILTER_ANY;
    uint16_t adv_int_min = DEFAULT_ADVERTISING_INTERVAL_MIN;
    uint16_t adv_int_max = DEFAULT_ADVERTISING_INTERVAL_MAX;

    le_set_gap_param(GAP_PARAM_DEVICE_NAME, GAP_DEVICE_NAME_LEN, device_name);
    le_set_gap_param(GAP_PARAM_APPEARANCE, sizeof(appearance), &appearance);

    le_adv_set_param(GAP_PARAM_ADV_EVENT_TYPE, sizeof(adv_evt_type), &adv_evt_type);
    le_adv_set_param(GAP_PARAM_ADV_DIRECT_ADDR_TYPE, sizeof(adv_direct_type), &adv_direct_type);
    le_adv_set_param(GAP_PARAM_ADV_DIRECT_ADDR, sizeof(adv_direct_addr), adv_direct_addr);
    le_adv_set_param(GAP_PARAM_ADV_CHANNEL_MAP, sizeof(adv_chann_map), &adv_chann_map);
    le_adv_set_param(GAP_PARAM_ADV_FILTER_POLICY, sizeof(adv_filter_policy), &adv_filter_policy);
    le_adv_set_param(GAP_PARAM_ADV_INTERVAL_MIN, sizeof(adv_int_min), &adv_int_min);
    le_adv_set_param(GAP_PARAM_ADV_INTERVAL_MAX, sizeof(adv_int_max), &adv_int_max);
    le_adv_set_param(GAP_PARAM_ADV_DATA, sizeof(adv_data), (void *)adv_data);
    le_adv_set_param(GAP_PARAM_SCAN_RSP_DATA, sizeof(scan_rsp_data), (void *)scan_rsp_data);

    le_register_app_cb(app_ble_gap_callback);

    g_adv_stage = 3u;
    APP_PRINT_INFO1("app_ble_gap_init: name %s", TRACE_STRING(APP_BLE_ADV_NAME));
}

void app_ble_gap_update_adv_identity(void)
{
    /* Public address for now; the random-address flow of the watch is not
     * ported yet. */
}

void app_ble_gap_start_adv_after_init(void)
{
    app_ble_gap_start_adv();
}

void app_ble_gap_on_random_addr_result(uint16_t cause)
{
    (void)cause;
}
