/**
*****************************************************************************************
*     Copyright(c) 2017, Realtek Semiconductor Corporation. All rights reserved.
*****************************************************************************************
   * @file      ble_gap_init.c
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
#include <gap.h>
#include <string.h>
#include <gap_le.h>
#include <gap_bond_le.h>
#include <gap_adv.h>
#include <app_msg.h>
#include "app_ble_gap_cb.h"
#include "app_ble_gap_msg.h"
#include "trace.h"
#include "gatt.h"
#include "app_ota_mode.h"
#include "app_product.h"



/** @brief  Default minimum advertising interval when device is discoverable (units of 625us, 160=100ms) */
#define DEFAULT_ADVERTISING_INTERVAL_MIN            320
/** @brief  Default maximum advertising interval */
#define DEFAULT_ADVERTISING_INTERVAL_MAX            320


#define GATT_UUID128_BWPS_ADV   0x12, 0xA2, 0x4D, 0x2E, 0xFE, 0x14, 0x48, 0x8e, 0x93, 0xD2, 0x17, 0x3C, 0xFF, 0x01, 0x00, 0x00
#define GATT_UUID128_BEACON_SERVICE_ADV           0x12, 0xA2, 0x4D, 0x2E, 0xFE, 0x14, 0x48, 0x8e, 0x93, 0xD2, 0x17, 0x3C, 0xFF, 0x02, 0x00, 0x00
#define GATT_UUID128_DFU_SERVICE_ADV              0x12, 0xA2, 0x4D, 0x2E, 0xFE, 0x14, 0x48, 0x8e, 0x93, 0xD2, 0x17, 0x3C, 0x87, 0x62, 0x00, 0x00

// GAP - SCAN RSP data (max size = 31 bytes)
static uint8_t scan_rsp_data[] =
{
    /* Service */
    17,             /* length     */
    GAP_ADTYPE_128BIT_MORE,            /* type="Complete 128-bit UUIDs available" */
    GATT_UUID128_BWPS_ADV,

    /* place holder for Local Name, filled by BT stack. if not present */
    /* BT stack appends Local Name.                                    */
    0x03,           /* length     */
    GAP_ADTYPE_APPEARANCE,            /* type="Appearance" */
    LO_WORD(GAP_GATT_APPEARANCE_WRIST_WORN),
    HI_WORD(GAP_GATT_APPEARANCE_WRIST_WORN),
};

static uint8_t ota_adv_data[] =
{
    0x02,
    GAP_ADTYPE_FLAGS,
#ifdef CONFIG_RTK_BT_BREDR
    GAP_ADTYPE_FLAGS_GENERAL | GAP_ADTYPE_FLAGS_SIMULTANEOUS_LE_BREDR_CONTROLLER |
    GAP_ADTYPE_FLAGS_SIMULTANEOUS_LE_BREDR_HOST,
#else
    GAP_ADTYPE_FLAGS_GENERAL | GAP_ADTYPE_FLAGS_BREDR_NOT_SUPPORTED,
#endif

    0x11,
    GAP_ADTYPE_128BIT_COMPLETE,
    GATT_UUID128_DFU_SERVICE_ADV,

    0x09,
    GAP_ADTYPE_MANUFACTURER_SPECIFIC,
    0x5D, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

static uint8_t ota_scan_rsp_data[] =
{
    0x06,
    GAP_ADTYPE_LOCAL_NAME_COMPLETE,
    'B', 'e', 'T', 'g', 't',
};

/* Keep the public identity in manufacturer data stable while the OTA-only
 * image advertises with an isolated static random address. */
static uint8_t public_bd_addr[GAP_BD_ADDR_LEN];
static bool public_bd_addr_valid;
static bool random_addr_request_pending;

// GAP - Advertisement data (max size = 31 bytes, though this is
// best kept short to conserve power while advertisting)
// **note**: adverdata array will used to store device name which can be re-configured, so except to
// the first 5 Bytes, remaining 26 Byte space will used for device name configure.
uint8_t adv_data[] =
{
    /* Core spec. Vol. 3, Part C, Chapter 18 */
    /* Flags */
    0x02,            /* length     */
    GAP_ADTYPE_FLAGS,
#ifdef CONFIG_RTK_BT_BREDR
    GAP_ADTYPE_FLAGS_GENERAL | GAP_ADTYPE_FLAGS_SIMULTANEOUS_LE_BREDR_CONTROLLER |
    GAP_ADTYPE_FLAGS_SIMULTANEOUS_LE_BREDR_HOST,
#else
    GAP_ADTYPE_FLAGS_GENERAL | GAP_ADTYPE_FLAGS_BREDR_NOT_SUPPORTED,
#endif

    /* Local name */
    0x06,           /* length     */
    GAP_ADTYPE_LOCAL_NAME_COMPLETE, /* type="Complete local name" */
    'W', 'a', 't', 'c', 'h', /* Watch */

    /* Service */
    0x03,           /* length     */
    GAP_ADTYPE_16BIT_COMPLETE, /* type="More 16-bit UUIDs available, service uuid 0xFEE7 0xA00A" */
    0xE7,
    0xFE,
    /* Manufacture specified data*/
    0x0B,           /* length     */
    0xFF,           /* type: manufacture specific data*/
    0xC5, 0xFE,     /* company id */
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, /* mac address, filled at runtime */
    /* product type, big-endian; keep after the mac so its offset is stable */
    (uint8_t)(APP_PRODUCT_TYPE >> 8), (uint8_t)APP_PRODUCT_TYPE,
};



/*============================================================================*
 *                              Functions
 *============================================================================*/
/**
  * @brief  Initialize peripheral and gap bond manager related parameters
  * @return void
  */
void app_ble_gap_init(void)
{
    bool ota_mode = app_ota_mode_is_active();
    /* Device name and device appearance */
    uint8_t  device_name[GAP_DEVICE_NAME_LEN] = "Watch";
    uint16_t appearance = GAP_GATT_APPEARANCE_WRIST_WORN;
    uint8_t  slave_init_mtu_req = true;



    /* Advertising parameters */
    uint8_t  adv_evt_type = GAP_ADTYPE_ADV_IND;
    uint8_t  adv_direct_type = GAP_REMOTE_ADDR_LE_PUBLIC;
    uint8_t  adv_direct_addr[GAP_BD_ADDR_LEN] = {0};
    uint8_t  adv_chann_map = GAP_ADVCHAN_ALL;
    uint8_t  adv_filter_policy = GAP_ADV_FILTER_ANY;
    uint16_t adv_int_min = DEFAULT_ADVERTISING_INTERVAL_MIN;
    uint16_t adv_int_max = DEFAULT_ADVERTISING_INTERVAL_MAX;

    /* GAP Bond Manager parameters */
    uint8_t  auth_pair_mode = GAP_PAIRING_MODE_PAIRABLE;
    uint16_t auth_flags = GAP_AUTHEN_BIT_BONDING_FLAG | GAP_AUTHEN_BIT_SC_FLAG;
    uint8_t  auth_io_cap = GAP_IO_CAP_NO_INPUT_NO_OUTPUT;
    uint8_t  auth_oob = false;
    uint8_t  auth_use_fix_passkey = false;
    uint32_t auth_fix_passkey = 0;

    /* HMIS uses application-level login/bind and its GATT attributes are
     * plaintext read/write. Requesting LE security on every connection makes
     * Android launch a system pairing flow that is unrelated to this protocol
     * and can drop the GATT link when pairing is cancelled or rejected. Keep
     * the device pairable, but let only a peer that explicitly needs bonding
     * initiate it. */
    uint8_t  auth_sec_req_enable = false;
    uint16_t auth_sec_req_flags = GAP_AUTHEN_BIT_BONDING_FLAG | GAP_AUTHEN_BIT_SC_FLAG;

    if (ota_mode)
    {
        memcpy(device_name, "BeTgt", sizeof("BeTgt"));
    }

    /* Set device name and device appearance */
    le_set_gap_param(GAP_PARAM_DEVICE_NAME, GAP_DEVICE_NAME_LEN, device_name);
    le_set_gap_param(GAP_PARAM_APPEARANCE, sizeof(appearance), &appearance);
    le_set_gap_param(GAP_PARAM_SLAVE_INIT_GATT_MTU_REQ, sizeof(slave_init_mtu_req),
                     &slave_init_mtu_req);

    uint8_t phys_prefer = GAP_PHYS_PREFER_ALL;
    uint8_t tx_phys_prefer = GAP_PHYS_PREFER_1M_BIT | GAP_PHYS_PREFER_2M_BIT |
                             GAP_PHYS_PREFER_CODED_BIT;
    uint8_t rx_phys_prefer = GAP_PHYS_PREFER_1M_BIT | GAP_PHYS_PREFER_2M_BIT |
                             GAP_PHYS_PREFER_CODED_BIT;
    //set 2M PHY
    le_set_gap_param(GAP_PARAM_DEFAULT_PHYS_PREFER, sizeof(phys_prefer), &phys_prefer);
    le_set_gap_param(GAP_PARAM_DEFAULT_TX_PHYS_PREFER, sizeof(tx_phys_prefer), &tx_phys_prefer);
    le_set_gap_param(GAP_PARAM_DEFAULT_RX_PHYS_PREFER, sizeof(rx_phys_prefer), &rx_phys_prefer);

    /* Set advertising parameters */
    le_adv_set_param(GAP_PARAM_ADV_EVENT_TYPE, sizeof(adv_evt_type), &adv_evt_type);
    le_adv_set_param(GAP_PARAM_ADV_DIRECT_ADDR_TYPE, sizeof(adv_direct_type), &adv_direct_type);
    le_adv_set_param(GAP_PARAM_ADV_DIRECT_ADDR, sizeof(adv_direct_addr), adv_direct_addr);
    le_adv_set_param(GAP_PARAM_ADV_CHANNEL_MAP, sizeof(adv_chann_map), &adv_chann_map);
    le_adv_set_param(GAP_PARAM_ADV_FILTER_POLICY, sizeof(adv_filter_policy), &adv_filter_policy);
    le_adv_set_param(GAP_PARAM_ADV_INTERVAL_MIN, sizeof(adv_int_min), &adv_int_min);
    le_adv_set_param(GAP_PARAM_ADV_INTERVAL_MAX, sizeof(adv_int_max), &adv_int_max);
    gap_get_param(GAP_PARAM_BD_ADDR, public_bd_addr);
    for (uint8_t i = 0; i < sizeof(public_bd_addr); i++)
    {
        public_bd_addr_valid |= public_bd_addr[i] != 0;
    }
    /* Fill the stable device identity into manufacturer data at runtime. */
    if (ota_mode)
    {
        for (uint8_t i = 0; i < 6; i++)
        {
            ota_adv_data[25 + i] = public_bd_addr[5 - i];
        }
        le_adv_set_param(GAP_PARAM_ADV_DATA, sizeof(ota_adv_data), ota_adv_data);
        le_adv_set_param(GAP_PARAM_SCAN_RSP_DATA, sizeof(ota_scan_rsp_data), ota_scan_rsp_data);
    }
    else
    {
        adv_data[18] = public_bd_addr[5];
        adv_data[19] = public_bd_addr[4];
        adv_data[20] = public_bd_addr[3];
        adv_data[21] = public_bd_addr[2];
        adv_data[22] = public_bd_addr[1];
        adv_data[23] = public_bd_addr[0];

        le_adv_set_param(GAP_PARAM_ADV_DATA, sizeof(adv_data), adv_data);
        le_adv_set_param(GAP_PARAM_SCAN_RSP_DATA, sizeof(scan_rsp_data), (void *)scan_rsp_data);
    }

    /* Setup the GAP Bond Manager */
    gap_set_param(GAP_PARAM_BOND_PAIRING_MODE, sizeof(auth_pair_mode), &auth_pair_mode);
    gap_set_param(GAP_PARAM_BOND_AUTHEN_REQUIREMENTS_FLAGS, sizeof(auth_flags), &auth_flags);
    gap_set_param(GAP_PARAM_BOND_IO_CAPABILITIES, sizeof(auth_io_cap), &auth_io_cap);
    gap_set_param(GAP_PARAM_BOND_OOB_ENABLED, sizeof(auth_oob), &auth_oob);
    le_bond_set_param(GAP_PARAM_BOND_FIXED_PASSKEY, sizeof(auth_fix_passkey), &auth_fix_passkey);
    le_bond_set_param(GAP_PARAM_BOND_FIXED_PASSKEY_ENABLE, sizeof(auth_use_fix_passkey),
                      &auth_use_fix_passkey);
    le_bond_set_param(GAP_PARAM_BOND_SEC_REQ_ENABLE, sizeof(auth_sec_req_enable), &auth_sec_req_enable);
    le_bond_set_param(GAP_PARAM_BOND_SEC_REQ_REQUIREMENT, sizeof(auth_sec_req_flags),
                      &auth_sec_req_flags);

    /* register gap message callback */
    le_register_app_cb(app_ble_gap_callback);

}

void app_ble_gap_update_adv_identity(void)
{
    if (!public_bd_addr_valid)
    {
        gap_get_param(GAP_PARAM_BD_ADDR, public_bd_addr);
        for (uint8_t i = 0; i < sizeof(public_bd_addr); i++)
        {
            public_bd_addr_valid |= public_bd_addr[i] != 0;
        }
    }
    /* Identify the unit on the bench: this is the address the controller
     * advertises with, and it comes from the OCCD config, so it also shows
     * whether a config write actually landed. */
    APP_PRINT_ERROR6("BLE adv MAC %02x:%02x:%02x:%02x:%02x:%02x",
                     public_bd_addr[5], public_bd_addr[4], public_bd_addr[3],
                     public_bd_addr[2], public_bd_addr[1], public_bd_addr[0]);

    if (app_ota_mode_is_active())
    {
        for (uint8_t i = 0; i < 6; i++)
        {
            ota_adv_data[25 + i] = public_bd_addr[5 - i];
        }
        le_adv_set_param(GAP_PARAM_ADV_DATA, sizeof(ota_adv_data), ota_adv_data);
    }
    else
    {
        for (uint8_t i = 0; i < 6; i++)
        {
            adv_data[18 + i] = public_bd_addr[5 - i];
        }
        le_adv_set_param(GAP_PARAM_ADV_DATA, sizeof(adv_data), adv_data);
    }
}

void app_ble_gap_start_adv_after_init(void)
{
    app_ble_gap_update_adv_identity();
    if (!app_ota_mode_is_active() || !public_bd_addr_valid)
    {
        app_ble_gap_start_adv();
        return;
    }

    /* The OTA-only GATT table must not reuse Android's normal-mode cache.
     * le_set_rand_addr() is asynchronous and only valid after Host ready, so
     * advertising starts from its completion callback. */
    uint8_t ota_random_addr[GAP_BD_ADDR_LEN];
    memcpy(ota_random_addr, public_bd_addr, sizeof(ota_random_addr));
    ota_random_addr[5] = (ota_random_addr[5] & 0x3F) | RANDOM_ADDR_MASK_STATIC;
    if (le_set_rand_addr(ota_random_addr) != GAP_CAUSE_SUCCESS)
    {
        APP_PRINT_ERROR0("app_ble_gap_start_adv_after_init: failed to set random address");
        app_ble_gap_start_adv();
        return;
    }

    T_GAP_LOCAL_ADDR_TYPE adv_addr_type = GAP_LOCAL_ADDR_LE_RANDOM;
    le_adv_set_param(GAP_PARAM_ADV_LOCAL_ADDR_TYPE, sizeof(adv_addr_type), &adv_addr_type);
    random_addr_request_pending = true;
}

void app_ble_gap_on_random_addr_result(uint16_t cause)
{
    if (!random_addr_request_pending)
    {
        return;
    }
    random_addr_request_pending = false;
    if (cause != GAP_CAUSE_SUCCESS)
    {
        APP_PRINT_ERROR1("app_ble_gap_on_random_addr_result: cause 0x%x", cause);
        T_GAP_LOCAL_ADDR_TYPE adv_addr_type = GAP_LOCAL_ADDR_LE_PUBLIC;
        le_adv_set_param(GAP_PARAM_ADV_LOCAL_ADDR_TYPE, sizeof(adv_addr_type), &adv_addr_type);
    }
    app_ble_gap_start_adv();
}

/** @} */ /* End of group PERIPH_APP_TASK */


