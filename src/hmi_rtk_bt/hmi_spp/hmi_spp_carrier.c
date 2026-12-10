/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation.
 *
 * SPDX-License-Identifier: LicenseRef-Realtek-5-Clause
 */

#include <string.h>
#include <zephyr/kernel.h>

#include "btm.h"
#include "gap_br.h"
#include "bt_spp.h"
#include "bt_sdp.h"
#include "bt_bond.h"
#include "bt_types.h"
#include "trace.h"

#include "hmi_spp_carrier.h"
#include "hmi_link_mux.h"
#include "hmi_proto.h"
#include "hmi_bt_log.h"

extern uint32_t sys_timestamp_get(void);


#define HMI_SPP_SERVER_CHANN        3

#define HMI_SPP_RX_FRAME_SIZE       1011

#define HMI_SPP_TX_CREDITS          32

#define HMI_SPP_TX_FIFO_DEPTH       4
#define HMI_SPP_TX_ITEM_MAX         PROTO_L1_MAX_FRAME

#define HMI_SPP_CREDIT_ASSUME_MS    200

#define HMI_SPP_CREDIT_BATCH        1

#define HMI_SPP_ACL_IDLE_S          255
#define HMI_SPP_ACL_IDLE_PAIRING_S  255


static const uint8_t hmi_spp_sdp_record[] =
{
    SDP_DATA_ELEM_SEQ_HDR,
    0x4C,
    /* SDP_ATTR_SRV_CLASS_ID_LIST: Serial Port */
    SDP_UNSIGNED_TWO_BYTE,
    (uint8_t)(SDP_ATTR_SRV_CLASS_ID_LIST >> 8),
    (uint8_t)SDP_ATTR_SRV_CLASS_ID_LIST,
    SDP_DATA_ELEM_SEQ_HDR,
    0x03,
    SDP_UUID16_HDR,
    (uint8_t)(UUID_SERIAL_PORT >> 8),
    (uint8_t)(UUID_SERIAL_PORT),

    /* SDP_ATTR_PROTO_DESC_LIST: L2CAP -> RFCOMM -> channel */
    SDP_UNSIGNED_TWO_BYTE,
    (uint8_t)(SDP_ATTR_PROTO_DESC_LIST >> 8),
    (uint8_t)SDP_ATTR_PROTO_DESC_LIST,
    SDP_DATA_ELEM_SEQ_HDR,
    0x0c,
    SDP_DATA_ELEM_SEQ_HDR,
    03,
    SDP_UUID16_HDR,
    (uint8_t)(UUID_L2CAP >> 8),
    (uint8_t)UUID_L2CAP,
    SDP_DATA_ELEM_SEQ_HDR,
    0x05,
    SDP_UUID16_HDR,
    (uint8_t)(UUID_RFCOMM >> 8),
    (uint8_t)UUID_RFCOMM,
    SDP_UNSIGNED_ONE_BYTE,
    HMI_SPP_SERVER_CHANN,

    /* SDP_ATTR_BROWSE_GROUP_LIST: Public Browse Root */
    SDP_UNSIGNED_TWO_BYTE,
    (uint8_t)(SDP_ATTR_BROWSE_GROUP_LIST >> 8),
    (uint8_t)SDP_ATTR_BROWSE_GROUP_LIST,
    SDP_DATA_ELEM_SEQ_HDR,
    0x03,
    SDP_UUID16_HDR,
    (uint8_t)(UUID_PUBLIC_BROWSE_GROUP >> 8),
    (uint8_t)UUID_PUBLIC_BROWSE_GROUP,

    /* SDP_ATTR_LANG_BASE_ATTR_ID_LIST */
    SDP_UNSIGNED_TWO_BYTE,
    (uint8_t)(SDP_ATTR_LANG_BASE_ATTR_ID_LIST >> 8),
    (uint8_t)SDP_ATTR_LANG_BASE_ATTR_ID_LIST,
    SDP_DATA_ELEM_SEQ_HDR,
    0x09,
    SDP_UNSIGNED_TWO_BYTE,
    (uint8_t)(SDP_LANG_ENGLISH >> 8),
    (uint8_t)SDP_LANG_ENGLISH,
    SDP_UNSIGNED_TWO_BYTE,
    (uint8_t)(SDP_CHARACTER_UTF8 >> 8),
    (uint8_t)SDP_CHARACTER_UTF8,
    SDP_UNSIGNED_TWO_BYTE,
    (uint8_t)(SDP_BASE_LANG_OFFSET >> 8),
    (uint8_t)SDP_BASE_LANG_OFFSET,

    /* SDP_ATTR_PROFILE_DESC_LIST: Serial Port 1.2 */
    SDP_UNSIGNED_TWO_BYTE,
    (uint8_t)(SDP_ATTR_PROFILE_DESC_LIST >> 8),
    (uint8_t)SDP_ATTR_PROFILE_DESC_LIST,
    SDP_DATA_ELEM_SEQ_HDR,
    0x08,
    SDP_DATA_ELEM_SEQ_HDR,
    0x06,
    SDP_UUID16_HDR,
    (uint8_t)(UUID_SERIAL_PORT >> 8),
    (uint8_t)UUID_SERIAL_PORT,
    SDP_UNSIGNED_TWO_BYTE,
    0x01,   /* version 1.2 */
    0x02,

    /* SDP_ATTR_SRV_NAME */
    SDP_UNSIGNED_TWO_BYTE,
    (uint8_t)((SDP_ATTR_SRV_NAME + SDP_BASE_LANG_OFFSET) >> 8),
    (uint8_t)(SDP_ATTR_SRV_NAME + SDP_BASE_LANG_OFFSET),
    SDP_STRING_HDR,
    0x0B,
    0x73, 0x65, 0x72, 0x69, 0x61, 0x6c, 0x20, 0x70, 0x6f, 0x72, 0x74  /* "serial port" */
};

static const uint8_t hmi_spp_service_uuid128[16] =
{
    0x00, 0x00, 0x11, 0x01, 0x00, 0x00, 0x10, 0x00,
    0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb
};


static uint8_t  s_bd_addr[6];
static uint8_t  s_chann;
static uint16_t s_peer_frame_size;
static uint8_t  s_credit;
static uint8_t  s_credit_pending;
static uint32_t s_last_credit_ms;
static bool     s_connected;

static uint8_t  s_fifo[HMI_SPP_TX_FIFO_DEPTH][HMI_SPP_TX_ITEM_MAX];
static uint16_t s_fifo_len[HMI_SPP_TX_FIFO_DEPTH];
static uint8_t  s_fifo_head;
static uint8_t  s_fifo_tail;
static uint8_t  s_fifo_count;
static bool     s_draining;

static struct k_spinlock s_fifo_lock;


static bool hmi_spp_fifo_enqueue(const uint8_t *data, uint16_t len)
{
    k_spinlock_key_t key = k_spin_lock(&s_fifo_lock);
    bool ok = false;

    if (s_fifo_count < HMI_SPP_TX_FIFO_DEPTH)
    {
        memcpy(s_fifo[s_fifo_tail], data, len);
        s_fifo_len[s_fifo_tail] = len;
        s_fifo_tail = (uint8_t)((s_fifo_tail + 1U) % HMI_SPP_TX_FIFO_DEPTH);
        s_fifo_count++;
        ok = true;
    }
    k_spin_unlock(&s_fifo_lock, key);
    return ok;
}

static const uint8_t *hmi_spp_fifo_take(uint16_t *len)
{
    k_spinlock_key_t key = k_spin_lock(&s_fifo_lock);
    const uint8_t *frame = NULL;

    if (s_fifo_count > 0)
    {
        frame = s_fifo[s_fifo_head];
        *len = s_fifo_len[s_fifo_head];
        s_fifo_head = (uint8_t)((s_fifo_head + 1U) % HMI_SPP_TX_FIFO_DEPTH);
        s_fifo_count--;
    }
    k_spin_unlock(&s_fifo_lock, key);
    return frame;
}

static void hmi_spp_fifo_clear(void)
{
    k_spinlock_key_t key = k_spin_lock(&s_fifo_lock);

    s_fifo_head  = 0;
    s_fifo_tail  = 0;
    s_fifo_count = 0;
    k_spin_unlock(&s_fifo_lock, key);
}

static void hmi_spp_drain(void)
{
    const uint8_t *frame;
    uint16_t len;

    if (!s_connected || s_draining)
    {
        return;
    }
    s_draining = true;

    while (s_connected && s_credit > 0 && (frame = hmi_spp_fifo_take(&len)) != NULL)
    {
        if (!bt_spp_data_send(s_bd_addr, s_chann, (uint8_t *)frame, len, false))
        {
            APP_PRINT_WARN1("hmi_spp: send failed, %d bytes requeued", len);
            (void)hmi_spp_fifo_enqueue(frame, len);
            break;
        }
        s_credit--;
    }

    s_draining = false;
}


bool hmi_spp_carrier_ready(void)
{
    return s_connected;
}

uint16_t hmi_spp_carrier_peer_frame_size(void)
{
    return s_peer_frame_size;
}

void hmi_spp_carrier_tx(const uint8_t *data, uint16_t len)
{
    if (!s_connected || data == NULL || len == 0)
    {
        return;
    }
    if (len > HMI_SPP_TX_ITEM_MAX)
    {
        APP_PRINT_ERROR1("hmi_spp: tx frame %d bytes exceeds L1 max", len);
        return;
    }

    if (!hmi_spp_fifo_enqueue(data, len))
    {
        APP_PRINT_ERROR0("hmi_spp: tx queue full, frame dropped");
        return;
    }
    hmi_spp_drain();
}

void hmi_spp_carrier_poll(void)
{
    {
        static bool s_mode_logged;

        if (!s_mode_logged && k_uptime_get() > 3000)
        {
            s_mode_logged = true;
            DBG_DIRECT("hmi_spp: deferred mode check, mode now %d",
                       (int)bt_device_mode_get());
        }
    }

    if (!s_connected)
    {
        return;
    }

    if (s_credit > 0 || s_fifo_count == 0)
    {
        hmi_spp_drain();
        return;
    }
    if ((sys_timestamp_get() - s_last_credit_ms) < HMI_SPP_CREDIT_ASSUME_MS)
    {
        return;
    }

    APP_PRINT_WARN2("hmi_spp: no credit for %u ms, sending optimistically (%d queued)",
                    (unsigned)(sys_timestamp_get() - s_last_credit_ms), s_fifo_count);
    s_credit = 1;
    hmi_spp_drain();
}


static bool hmi_spp_addr_matches(const uint8_t addr[6])
{
    return s_connected && memcmp(addr, s_bd_addr, sizeof(s_bd_addr)) == 0;
}

static void hmi_spp_on_conn_ind(T_BT_EVENT_PARAM_SPP_CONN_IND *ind)
{
    bool     accept = !s_connected;
    uint16_t frame  = ind->frame_size;

    if (frame == 0U || frame > HMI_SPP_RX_FRAME_SIZE)
    {
        frame = HMI_SPP_RX_FRAME_SIZE;
    }

    APP_PRINT_INFO3("hmi_spp: conn ind chann %d peer frame %d, answer %d",
                    ind->local_server_chann, ind->frame_size, frame);

    bt_spp_connect_cfm(ind->bd_addr, ind->local_server_chann, accept,
                       frame, HMI_SPP_TX_CREDITS);
}

static void hmi_spp_on_conn_cmpl(T_BT_EVENT_PARAM_SPP_CONN_CMPL *cmpl)
{
    memcpy(s_bd_addr, cmpl->bd_addr, sizeof(s_bd_addr));
    s_chann           = cmpl->local_server_chann;
    s_peer_frame_size = cmpl->frame_size;
    s_credit          = cmpl->link_credit;
    s_credit_pending  = 0;
    s_last_credit_ms  = sys_timestamp_get();
    s_connected       = true;
    s_draining        = false;
    hmi_spp_fifo_clear();

    APP_PRINT_INFO2("hmi_spp: connected chann %d, peer frame %d",
                    s_chann, s_peer_frame_size);
    APP_PRINT_INFO1("hmi_spp: initial credit %d", s_credit);

    hmi_link_mux_set_ready(HMI_LINK_SPP, true);
}

static void hmi_spp_on_disconn(T_BT_EVENT_PARAM_SPP_DISCONN_CMPL *disconn)
{
    APP_PRINT_INFO2("hmi_spp: disconnected chann %d cause 0x%x",
                    disconn->local_server_chann, disconn->cause);

    s_connected       = false;
    s_credit          = 0;
    s_credit_pending  = 0;
    s_peer_frame_size = 0;
    hmi_spp_fifo_clear();
    hmi_link_mux_set_ready(HMI_LINK_SPP, false);
}

static void hmi_spp_on_data_ind(T_BT_EVENT_PARAM_SPP_DATA_IND *ind)
{
    if (!hmi_spp_addr_matches(ind->bd_addr) ||
        ind->local_server_chann != s_chann ||
        ind->data == NULL || ind->len == 0)
    {
        return;
    }

    s_credit_pending += 1;
    if (s_credit_pending >= HMI_SPP_CREDIT_BATCH)
    {
        bt_spp_credits_give(s_bd_addr, s_chann, s_credit_pending);
        s_credit_pending = 0;
    }

    hmi_link_mux_rx(HMI_LINK_SPP, ind->data, ind->len);
}

static void hmi_spp_on_credit_rcvd(T_BT_EVENT_PARAM_SPP_CREDIT_RCVD *credit)
{
    if (!hmi_spp_addr_matches(credit->bd_addr) ||
        credit->local_server_chann != s_chann)
    {
        return;
    }

    s_credit         = credit->link_credit;
    s_last_credit_ms = sys_timestamp_get();
    hmi_spp_drain();
}

static void hmi_spp_bt_cback(T_BT_EVENT event_type, void *event_buf, uint16_t buf_len)
{
    T_BT_EVENT_PARAM *param = (T_BT_EVENT_PARAM *)event_buf;

    (void)buf_len;

    if (param == NULL)
    {
        return;
    }

    switch (event_type)
    {
    case BT_EVENT_SPP_CONN_IND:
        hmi_spp_on_conn_ind(&param->spp_conn_ind);
        break;

    case BT_EVENT_SPP_CONN_CMPL:
        hmi_spp_on_conn_cmpl(&param->spp_conn_cmpl);
        break;

    case BT_EVENT_SPP_CONN_FAIL:
        APP_PRINT_WARN1("hmi_spp: connect failed cause 0x%x",
                        param->spp_conn_fail.cause);
        break;

    case BT_EVENT_SPP_DISCONN_CMPL:
        hmi_spp_on_disconn(&param->spp_disconn_cmpl);
        break;

    case BT_EVENT_SPP_DATA_IND:
        hmi_spp_on_data_ind(&param->spp_data_ind);
        break;

    case BT_EVENT_SPP_CREDIT_RCVD:
        hmi_spp_on_credit_rcvd(&param->spp_credit_rcvd);
        break;

    case BT_EVENT_DEVICE_MODE_RSP:
        DBG_DIRECT("hmi_spp: device mode rsp %d, cause 0x%x",
                   (int)param->device_mode_rsp.dev_mode, param->device_mode_rsp.cause);
        break;

    case BT_EVENT_READY:
        {
            bool ok = bt_device_mode_set(BT_DEVICE_MODE_DISCOVERABLE_CONNECTABLE);
            T_GAP_CAUSE tout = gap_br_cfg_acl_disconn_tout(HMI_SPP_ACL_IDLE_S,
                                                           HMI_SPP_ACL_IDLE_PAIRING_S);
            bool rfcomm_ok = bt_spp_init();

            if (rfcomm_ok)
            {
                rfcomm_ok = bt_spp_service_register((uint8_t *)hmi_spp_service_uuid128,
                                                    HMI_SPP_SERVER_CHANN);
            }

            DBG_DIRECT("hmi_spp: BT ready, mode set %d now %d, acl idle %d/%d s "
                       "cause %d, rfcomm %d",
                       (int)ok, (int)bt_device_mode_get(),
                       HMI_SPP_ACL_IDLE_S, HMI_SPP_ACL_IDLE_PAIRING_S,
                       (int)tout, (int)rfcomm_ok);

#if defined(CONFIG_RTK_SPP_ERTM)
            DBG_DIRECT("hmi_spp: ertm enable %d", (int)bt_spp_ertm_mode_set(true));
#endif
        }
        break;

    case BT_EVENT_ADD_SDP_RECORD_RSP:
        DBG_DIRECT("hmi_spp: sdp record rsp, cause 0x%x",
                   (unsigned)param->sdp_add_record.cause);
        break;

    case BT_EVENT_ACL_CONN_IND:
        {
            bool accepted = bt_acl_conn_accept(param->acl_conn_ind.bd_addr,
                                               BT_LINK_ROLE_SLAVE);

            DBG_DIRECT("hmi_spp: ACL conn ind, accepted %d, cod 0x%x",
                       (int)accepted, (unsigned)param->acl_conn_ind.cod);
        }
        break;

    case BT_EVENT_ACL_CONN_SUCCESS:
        DBG_DIRECT("hmi_spp: ACL connected");
        break;

    case BT_EVENT_ACL_CONN_DISCONN:
        DBG_DIRECT("hmi_spp: ACL disconnected");
        break;

    case BT_EVENT_LINK_KEY_REQ:
        {
            uint8_t link_key[16];
            T_BT_LINK_KEY_TYPE type = (T_BT_LINK_KEY_TYPE)0;
            bool found = bt_bond_key_get(param->link_key_req.bd_addr, link_key,
                                         (uint8_t *)&type);

            bt_link_key_cfm(param->link_key_req.bd_addr, found, type, link_key);
            DBG_DIRECT("hmi_spp: link key req answered, found %d", (int)found);
        }
        break;

    case BT_EVENT_LINK_PIN_CODE_REQ:
        {
            static const uint8_t pin_code[4] = { '1', '2', '3', '4' };

            bt_link_pin_code_cfm(param->link_pin_code_req.bd_addr, (uint8_t *)pin_code, 4, true);
            DBG_DIRECT("hmi_spp: LEGACY pin code req answered with \"1234\" (SSP not used)");
        }
        break;

    case BT_EVENT_ACL_AUTHEN_START:
        DBG_DIRECT("hmi_spp: ACL authen start");
        break;

    case BT_EVENT_ACL_AUTHEN_SUCCESS:
        DBG_DIRECT("hmi_spp: ACL authen success");
        break;

    case BT_EVENT_ACL_AUTHEN_FAIL:
        DBG_DIRECT("hmi_spp: ACL authen FAIL, cause 0x%x",
                   (unsigned)param->acl_authen_fail.cause);
        break;

    case BT_EVENT_ACL_CONN_BR_SC_START:
        DBG_DIRECT("hmi_spp: BR secure connections start");
        break;

    case BT_EVENT_ACL_CONN_BR_SC_CMPL:
        DBG_DIRECT("hmi_spp: BR secure connections complete, cause 0x%x",
                   (unsigned)param->acl_conn_br_sc_cmpl.cause);
        break;

    case BT_EVENT_ACL_CONN_ENCRYPTED:
        DBG_DIRECT("hmi_spp: ACL encrypted");
        break;

    case BT_EVENT_ACL_CONN_NOT_ENCRYPTED:
        DBG_DIRECT("hmi_spp: ACL NOT encrypted");
        break;

    case BT_EVENT_LINK_KEY_INFO:
        DBG_DIRECT("hmi_spp: link key stored, type 0x%x",
                   (unsigned)param->link_key_info.key_type);
        break;

    case BT_EVENT_LINK_USER_CONFIRMATION_REQ:
        DBG_DIRECT("hmi_spp: user confirmation req, just_works %d, value %u -> accept",
                   (int)param->link_user_confirmation_req.just_works,
                   (unsigned)param->link_user_confirmation_req.display_value);
        gap_br_user_cfm_req_cfm(param->link_user_confirmation_req.bd_addr,
                                GAP_CFM_CAUSE_ACCEPT);
        break;

    case BT_EVENT_LINK_USER_PASSKEY_REQ:
        DBG_DIRECT("hmi_spp: user passkey req (unexpected with NoInputNoOutput)");
        break;

    case BT_EVENT_LINK_USER_PASSKEY_NOTIF:
        DBG_DIRECT("hmi_spp: passkey notif %u",
                   (unsigned)param->link_user_passkey_notif.display_value);
        break;

    default:
        break;
    }
}


void hmi_spp_carrier_init(void)
{
    DBG_DIRECT("hmi_spp: init enter");

    if (!bt_mgr_cback_register(hmi_spp_bt_cback))
    {
        DBG_DIRECT("hmi_spp: FAILED bt_mgr_cback_register");
    }

    hmi_link_mux_bind(HMI_LINK_SPP, hmi_spp_carrier_tx);

    if (!bt_sdp_record_add((void *)hmi_spp_sdp_record))
    {
        DBG_DIRECT("hmi_spp: FAILED sdp record add");
    }

    DBG_DIRECT("hmi_spp: sdp record queued, chann %d, rx frame %d",
               HMI_SPP_SERVER_CHANN, HMI_SPP_RX_FRAME_SIZE);
}
