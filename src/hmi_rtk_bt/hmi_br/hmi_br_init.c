/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation.
 *
 * SPDX-License-Identifier: LicenseRef-Realtek-5-Clause
 */

#include <string.h>

#include "gap.h"
#include "gap_br.h"
#include "btm.h"
#include "sysm.h"
#include "remote.h"
#include "app_msg.h"
#include "trace.h"

#include "hmi_br_init.h"
#include "hmi_bt_task.h"


#define HMI_BR_NAME                 "HMI-Dashboard"

#define HMI_BR_CLASS_OF_DEVICE      ((uint32_t)(0x18 | (0x04 << 8) | (0x24 << 16)))

#define HMI_BR_PAGESCAN_INTERVAL    0x800
#define HMI_BR_PAGESCAN_WINDOW      0x12
#define HMI_BR_PAGE_TIMEOUT         0x4000
#define HMI_BR_SUPV_TIMEOUT         0x1f40      /* 8 s */
#define HMI_BR_INQUIRYSCAN_INTERVAL 0x800
#define HMI_BR_INQUIRYSCAN_WINDOW   0x12


void hmi_br_framework_init(void)
{
    DBG_DIRECT("hmi_br: framework init enter");

    sys_mgr_init(hmi_bt_get_evt_queue());
    remote_mgr_init(REMOTE_SESSION_ROLE_SINGLE);
    bt_mgr_init();

    DBG_DIRECT("hmi_br: framework ready");
}




void hmi_br_gap_init(void)
{
    uint8_t  name[GAP_DEVICE_NAME_LEN] = HMI_BR_NAME;
    uint32_t class_of_device           = HMI_BR_CLASS_OF_DEVICE;
    uint16_t supervision_timeout       = HMI_BR_SUPV_TIMEOUT;

    uint16_t link_policy = GAP_LINK_POLICY_ROLE_SWITCH;

    uint8_t  radio_mode          = GAP_RADIO_MODE_VISIBLE_CONNECTABLE;
    bool     limited_discoverable = false;

    bool     auto_accept_acl     = false;

    uint8_t  pagescan_type     = GAP_RADIO_MODE_VISIBLE_CONNECTABLE;
    uint16_t pagescan_interval = HMI_BR_PAGESCAN_INTERVAL;
    uint16_t pagescan_window   = HMI_BR_PAGESCAN_WINDOW;
    uint16_t page_timeout      = HMI_BR_PAGE_TIMEOUT;

    uint8_t  inquiryscan_type     = GAP_INQUIRY_SCAN_TYPE_STANDARD;
    uint16_t inquiryscan_window   = HMI_BR_INQUIRYSCAN_WINDOW;
    uint16_t inquiryscan_interval = HMI_BR_INQUIRYSCAN_INTERVAL;
    uint8_t  inquiry_mode         = GAP_INQUIRY_MODE_EXTENDED_RESULT;

    uint8_t  bt_mode = GAP_BT_MODE_21ENABLED;



    gap_br_set_param(GAP_BR_PARAM_NAME, GAP_DEVICE_NAME_LEN, name);
    gap_br_set_param(GAP_BR_PARAM_BT_MODE, sizeof(uint8_t), &bt_mode);

    {
        uint8_t  br_pairing_mode = GAP_PAIRING_MODE_PAIRABLE;
        uint16_t br_auth_flags   = GAP_AUTHEN_BIT_GENERAL_BONDING_FLAG |
                                   GAP_AUTHEN_BIT_SC_FLAG |
                                   GAP_AUTHEN_BIT_SC_BR_FLAG;
        uint8_t  br_io_cap       = GAP_IO_CAP_NO_INPUT_NO_OUTPUT;
        T_GAP_CAUSE mode_cause;
        T_GAP_CAUSE auth_cause;
        T_GAP_CAUSE io_cause;

        mode_cause = gap_set_param(GAP_PARAM_BOND_BR_PAIRING_MODE, sizeof(uint8_t),
                                   &br_pairing_mode);
        auth_cause = gap_set_param(GAP_PARAM_BOND_BR_AUTHEN_REQUIREMENTS_FLAGS, sizeof(uint16_t),
                                   &br_auth_flags);
        io_cause   = gap_set_param(GAP_PARAM_BOND_BR_IO_CAPABILITIES, sizeof(uint8_t), &br_io_cap);

        DBG_DIRECT("hmi_br: br bond params set, auth 0x%x, io 0x%x, causes %d/%d/%d",
                   (unsigned)br_auth_flags, (unsigned)br_io_cap,
                   (int)mode_cause, (int)auth_cause, (int)io_cause);
    }

    gap_br_set_param(GAP_BR_PARAM_COD, sizeof(uint32_t), &class_of_device);
    gap_br_set_param(GAP_BR_PARAM_LINK_POLICY, sizeof(uint16_t), &link_policy);
    gap_br_set_param(GAP_BR_PARAM_SUPV_TOUT, sizeof(uint16_t), &supervision_timeout);
    gap_br_set_param(GAP_BR_PARAM_AUTO_ACCEPT_ACL, sizeof(bool), &auto_accept_acl);

    gap_br_set_param(GAP_BR_PARAM_RADIO_MODE, sizeof(uint8_t), &radio_mode);
    gap_br_set_param(GAP_BR_PARAM_LIMIT_DISCOV, sizeof(bool), &limited_discoverable);

    gap_br_set_param(GAP_BR_PARAM_PAGE_SCAN_TYPE, sizeof(uint8_t), &pagescan_type);
    gap_br_set_param(GAP_BR_PARAM_PAGE_SCAN_INTERVAL, sizeof(uint16_t), &pagescan_interval);
    gap_br_set_param(GAP_BR_PARAM_PAGE_SCAN_WINDOW, sizeof(uint16_t), &pagescan_window);
    gap_br_set_param(GAP_BR_PARAM_PAGE_TIMEOUT, sizeof(uint16_t), &page_timeout);

    gap_br_set_param(GAP_BR_PARAM_INQUIRY_SCAN_TYPE, sizeof(uint8_t), &inquiryscan_type);
    gap_br_set_param(GAP_BR_PARAM_INQUIRY_SCAN_INTERVAL, sizeof(uint16_t), &inquiryscan_interval);
    gap_br_set_param(GAP_BR_PARAM_INQUIRY_SCAN_WINDOW, sizeof(uint16_t), &inquiryscan_window);
    gap_br_set_param(GAP_BR_PARAM_INQUIRY_MODE, sizeof(uint8_t), &inquiry_mode);

    gap_br_cfg_accept_role(0);

    APP_PRINT_INFO1("hmi_br: gap configured, cod 0x%x", class_of_device);
    DBG_DIRECT("hmi_br: params radio 0x%x, pstype 0x%x, psint 0x%x, pswin 0x%x, bt 0x%x",
               radio_mode, pagescan_type, pagescan_interval, pagescan_window, bt_mode);
}


void hmi_br_profile_init(void)
{
    DBG_DIRECT("hmi_br: profile init enter");

    {
        bool mode_ok = bt_device_mode_set(BT_DEVICE_MODE_DISCOVERABLE_CONNECTABLE);

        DBG_DIRECT("hmi_br: profile init done, mode set %d, mode now %d",
                   (int)mode_ok, (int)bt_device_mode_get());
    }
}
