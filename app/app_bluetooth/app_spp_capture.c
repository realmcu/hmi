/*
 * Copyright (c) 2024, Realtek Semiconductor Corporation. All rights reserved.
 */

#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <os_timer.h>
#include "audio.h"
#include "audio_track.h"
#include "app_event.h"
#include "app_event_defs.h"
#include "patch_header_check.h"
#include "img_ctrl_ext.h"
#include "trace.h"
#include "audio_probe.h"
#include "app_spp.h"
#include "app_spp_capture.h"

#define CAP_SYNC_BYTE           0xAA
#define CAP_CMD_ACK             0x0000
#define CAP_CMD_CAPTURE         0x0220
#define CAP_CMD_CAPTURE_DATA    0x0221
#define CAP_CMD_CAPTURE_MODE    0x0222

#define CAP_CMD_INFO_REQ        0x000C
#define CAP_CMD_MULTILINK       0x0019
#define CAP_CMD_IMAGE_INFO      0x0319
#define CAP_EVT_INFO_RSP        0x0011
#define CAP_FEATURE_STR_LEN     16
#define CAP_TYPE_RAW_DATA        0x01
#define CAP_TYPE_USER_MIC        0x04
#define CAP_INFO_GET_CAPABILITY 0x01
#define CAP_INFO_STATUS_VALID   0x00

/* RTL87X3G runs a two-bin DSP image, so the SDK reference deliberately keeps
 * audio_probe_dsp_test_bin_set() out of the capture flow on this family: the
 * call pins dsp_loader_matched_scenario_get() to scenario 3 for every later
 * DSP boot, and a two-bin runtime has no such scenario image. */
#ifndef CAP_TEST_BIN_ENABLE
#define CAP_TEST_BIN_ENABLE     0
#endif

#define CAP_HEADER_LEN          6       /* bandwidth, tpoll, flush_tout, type_num, enable */
#define CAP_HEADER_TOTAL        8       /* + bandwidth/tpoll padding before the type list */
#define CAP_RESULT_OK           0x00
#define CAP_FRAME_MAX           1088    /* 6 byte event header + one DSP frame */

/* Same layout the DSP side posts through the probe mailbox. */
typedef struct
{
    uint16_t data_len;
    uint8_t *p_data;
} T_CAP_MAILBOX_DATA;

static uint8_t  s_peer[6];
static bool     s_peer_valid;
static bool     s_active;
static uint8_t  s_tx_seqn;
static uint16_t s_dsp_seq = 0xFFFF;
static uint8_t  s_tx_frame[CAP_FRAME_MAX];
static bool     s_cb_registered;

static void cap_dsp_cback(uint32_t event, void *msg);

/* The SDK probe dispatcher walks every entry in its callback queue, so
 * registering the same function twice makes each mailbox frame arrive twice.
 * Register once and remember it. */
static void cap_register_probe_cb(void)
{
    if (!s_cb_registered)
    {
        s_cb_registered = audio_probe_dsp_evt_cback_register(cap_dsp_cback);
        APP_PRINT_INFO1("spp_cap: probe cb registered %d", s_cb_registered);
    }
}

static void cap_unregister_probe_cb(void)
{
    if (s_cb_registered)
    {
        (void)audio_probe_dsp_evt_cback_unregister(cap_dsp_cback);
        s_cb_registered = false;
    }
}

#define CAP_WARMUP_DELAY_MS   1800
#define CAP_RETRY_MAX         5
#define CAP_CFG_MAX           128
#define CAP_CFG_TIMER_ID      0x33u

static void *s_dsp_cfg_timer;
static uint8_t  s_cfg[CAP_CFG_MAX];
static uint16_t s_cfg_len;
static uint8_t  s_cfg_retry;

static void cap_send_event(uint16_t event_id, const uint8_t *data, uint16_t len)
{
    uint16_t total = (uint16_t)(len + 6);

    if (!s_peer_valid || total > sizeof(s_tx_frame))
    {
        return;
    }

    s_tx_seqn++;
    if (s_tx_seqn == 0)
    {
        s_tx_seqn = 1;
    }

    s_tx_frame[0] = CAP_SYNC_BYTE;
    s_tx_frame[1] = s_tx_seqn;
    s_tx_frame[2] = (uint8_t)(len + 2);
    s_tx_frame[3] = (uint8_t)((len + 2) >> 8);
    s_tx_frame[4] = (uint8_t)event_id;
    s_tx_frame[5] = (uint8_t)(event_id >> 8);
    if (len)
    {
        memcpy(&s_tx_frame[6], data, len);
    }

    if (!app_bt_spp_send(s_peer, s_tx_frame, total))
    {
        APP_PRINT_INFO1("spp_cap: tx full, dropped event 0x%04x", event_id);
    }
}

static void cap_report(uint16_t event_id, uint8_t status, uint8_t mask)
{
    uint8_t body[2];

    body[0] = status;
    body[1] = mask;
    cap_send_event(event_id, body, sizeof(body));
}

static void cap_ack(uint16_t cmd_id, uint8_t seqn)
{
    uint8_t body[3];

    body[0] = (uint8_t)cmd_id;
    body[1] = (uint8_t)(cmd_id >> 8);
    body[2] = seqn;
    cap_send_event(CAP_CMD_ACK, body, sizeof(body));
}

static void cap_cfg_work(void *timer)
{
    bool sent;

    (void)timer;

    if (s_cfg_len == 0)
    {
        return;
    }

    cap_register_probe_cb();

    sent = audio_probe_dsp_send(s_cfg, s_cfg_len);
    APP_PRINT_INFO2("spp_cap: dsp config %d bytes sent %d", s_cfg_len, sent);

    if (!sent && s_cfg_retry < CAP_RETRY_MAX)
    {
        s_cfg_retry++;
        (void)os_timer_restart(&s_dsp_cfg_timer, 400u);
        return;
    }

    if (!sent)
    {
        /* The DSP only takes capture commands while a stream keeps it alive;
         * report the refusal instead of pretending capture started. */
        APP_PRINT_ERROR0("spp_cap: dsp refused capture config");
        s_active = false;
        cap_report(CAP_CMD_CAPTURE, 0xFF, 0);
    }
    else
    {
        cap_report(CAP_CMD_CAPTURE, CAP_RESULT_OK, 0);
    }

    s_cfg_len = 0;
}

static void cap_dsp_cback(uint32_t event, void *msg)
{
    T_CAP_MAILBOX_DATA *info = (T_CAP_MAILBOX_DATA *)msg;
    uint16_t cur_seq;

    APP_PRINT_INFO3("spp_cap: dsp evt 0x%02x len %d active %d", event,
                    (info != NULL) ? info->data_len : 0, s_active);

    if (event != AUDIO_PROBE_DSP_EVT_MAILBOX_DSP_DATA || info == NULL ||
        info->p_data == NULL || info->data_len < 4 || !s_active)
    {
        return;
    }

    cur_seq = (uint16_t)(info->p_data[2] | (info->p_data[3] << 8));
    if (s_dsp_seq != 0xFFFF)
    {
        uint16_t delta = (uint16_t)(cur_seq - s_dsp_seq);

        if (delta == 0)
        {
            /* The probe dispatcher can hand the same frame over more than
             * once; forwarding it again just burns SPP bandwidth. */
            return;
        }
        if (delta > 1)
        {
            APP_PRINT_INFO2("spp_cap: seq gap, had %d got %d", s_dsp_seq, cur_seq);
        }
    }
    s_dsp_seq = cur_seq;

    cap_send_event(CAP_CMD_CAPTURE_DATA, info->p_data, info->data_len);
}

/* Start/stop capture: header, then the type list, then the DSP config block
 * the tool wants passed through untouched. */
static void cap_capture_cmd(const uint8_t *p, uint16_t len, bool *enable)
{
    uint16_t off = CAP_HEADER_LEN;
    uint8_t  type_num;
    uint16_t dsp_len;
    bool     user_mic = false;

    if (len < CAP_HEADER_LEN)
    {
        cap_report(CAP_CMD_CAPTURE, 0xFF, 0);
        return;
    }

    *enable = (p[5] != 0);
    type_num = p[4];

    for (uint8_t i = 0; i < type_num && (off + 2) <= len; i++)
    {
        /* RAW_DATA (0x01) and USER_MIC (0x04) both expect a live stream. This
         * device has no A2DP running in the capture test, so the record stream
         * is what keeps the DSP alive. */
        if (p[off] == CAP_TYPE_USER_MIC || p[off] == CAP_TYPE_RAW_DATA)
        {
            user_mic = true;
        }
        off = (uint16_t)(off + 2 + p[off + 1]);
    }
    if (off > len)
    {
        off = len;
    }
    dsp_len = (uint16_t)(len - off);

    if (*enable)
    {
        s_active = true;
        s_dsp_seq = 0xFFFF;
        app_bt_spp_link_boost(s_peer, true);

        /* "user mic" capture: bring the mic stream up ourselves, the same way
         * the phone-triggered record does. The DSP only accepts the capture
         * config while that stream is running. */
        if (user_mic)
        {
            (void)app_event_publish(EVT_RECORD_START_REQ, NULL, 0);
            APP_PRINT_INFO0("spp_cap: user mic capture, record started");
        }

        if (dsp_len && dsp_len <= sizeof(s_cfg))
        {
            audio_probe_disable_dsp_powerdown();
            memcpy(s_cfg, &p[off], dsp_len);
            s_cfg_len = dsp_len;
            s_cfg_retry = 0;
            (void)os_timer_restart(&s_dsp_cfg_timer, CAP_WARMUP_DELAY_MS);
            APP_PRINT_INFO1("spp_cap: dsp config queued, %d bytes", dsp_len);
            return;     /* the result is reported once the DSP answers */
        }
    }
    else
    {
        s_active = false;
        s_cfg_len = 0;
        (void)os_timer_stop(&s_dsp_cfg_timer);

        if (dsp_len && dsp_len <= sizeof(s_cfg))
        {
            memcpy(s_cfg, &p[off], dsp_len);
            s_cfg_len = dsp_len;
            (void)audio_probe_dsp_send(s_cfg, s_cfg_len);
            s_cfg_len = 0;
        }

        if (user_mic)
        {
            uint8_t reason = EVT_RECORD_STOP_COMPLETED;

            (void)app_event_publish(EVT_RECORD_STOP_REQ, &reason, sizeof(reason));
        }
        app_bt_spp_link_boost(s_peer, false);
    }

    cap_report(CAP_CMD_CAPTURE, CAP_RESULT_OK, 0);
}

static void cap_handle_cmd(uint16_t cmd_id, const uint8_t *p, uint16_t len, uint8_t seqn)
{
    bool enable = false;

    cap_ack(cmd_id, seqn);

    APP_PRINT_INFO2("spp_cap: cmd 0x%04x len %d", cmd_id, len);
    if (len > 0 && len <= 48)
    {
        APP_PRINT_INFO1("spp_cap: payload %b", TRACE_BINARY(len, (uint8_t *)p));
    }

    switch (cmd_id)
    {
    case CAP_CMD_CAPTURE:
        cap_capture_cmd(p, len, &enable);
        break;

    case CAP_CMD_CAPTURE_MODE:
        {
            bool enter = (len >= 1) && (p[0] != 0);

#if CAP_TEST_BIN_ENABLE
            audio_probe_dsp_test_bin_set(enter);
#endif

            /* Register here, not at boot: the audio subsystem is only ready
             * for probe events once a scenario is being loaded. */
            if (enter)
            {
                cap_register_probe_cb();
                APP_PRINT_INFO1("spp_cap: capture scenario %d", enter);
            }
            else
            {
                cap_unregister_probe_cb();
                APP_PRINT_INFO1("spp_cap: capture scenario %d", enter);
            }

            cap_report(CAP_CMD_CAPTURE_MODE, CAP_RESULT_OK, 0);
        }
        break;

    case 0x0223:
        /* Sample rate read-back is not exposed by this SDK; tell the tool it
         * is unsupported rather than leaving it waiting. */
        cap_report(0x0223, 0xFF, 0);
        break;

    case CAP_CMD_IMAGE_INFO:
        {
            uint16_t image_id = (uint16_t)(p[0] | (p[1] << 8));
            uint8_t  feat[CAP_FEATURE_STR_LEN] = {0};
            uint8_t  evt[CAP_FEATURE_STR_LEN + 2];

            (void)get_image_feature_info((IMG_ID)image_id, feat, CAP_FEATURE_STR_LEN);

            /* The build does not fill the feature string in our image header,
             * so report what this firmware actually implements: bit 48 =
             * SPP capture data v2. Without it the tool keeps the capture page
             * disabled. */
            if (image_id == (uint16_t)IMG_DSPAPP || image_id == (uint16_t)IMG_DSPSYSTEM)
            {
                feat[6] |= (uint8_t)(1u << 0);        /* bit 48: SPP capture v2 */
            }

            APP_PRINT_INFO2("spp_cap: image 0x%04x feature %b", image_id,
                            TRACE_BINARY(CAP_FEATURE_STR_LEN, feat));

            evt[0] = (uint8_t)image_id;
            evt[1] = (uint8_t)(image_id >> 8);
            memcpy(&evt[2], feat, CAP_FEATURE_STR_LEN);
            cap_send_event(CAP_CMD_IMAGE_INFO, evt, sizeof(evt));
        }
        break;

    case CAP_CMD_MULTILINK:
        {
            uint8_t yes = 1;

            cap_send_event(CAP_CMD_MULTILINK, &yes, 1);
        }
        break;

    case CAP_CMD_INFO_REQ:
        {
            uint8_t info_type = (len >= 1) ? p[0] : 0;

            if (info_type == CAP_INFO_GET_CAPABILITY)
            {
                /* [info_type, status, 9 capability bytes]. Byte 6 bit 0 is
                 * snk_support_data_capture (bit 48), which gates the capture
                 * UI. Bit 67 (DSP sample-rate report) stays clear because this
                 * SDK exposes no sample-rate read-back for 0x0223. */
                uint8_t rsp[11] = {0};

                rsp[0] = info_type;
                rsp[1] = CAP_INFO_STATUS_VALID;
                rsp[2 + 6] |= 0x01;     /* bit 48: data capture v2 */
                cap_send_event(CAP_EVT_INFO_RSP, rsp, sizeof(rsp));
                APP_PRINT_INFO1("spp_cap: capabilities %b",
                                TRACE_BINARY(9, &rsp[2]));
            }
            else
            {
                uint8_t rsp[6] = {0};

                rsp[0] = info_type;
                rsp[1] = CAP_INFO_STATUS_VALID;
                cap_send_event(CAP_EVT_INFO_RSP, rsp, sizeof(rsp));
            }
        }
        break;

    default:
        break;
    }
}

static void cap_on_rx(uint8_t *bd_addr, uint8_t *data, uint16_t len)
{
    uint16_t off = 0;

    memcpy(s_peer, bd_addr, sizeof(s_peer));
    s_peer_valid = true;

    while ((off + 4) <= len)
    {
        uint16_t plen;
        uint16_t cmd_id;

        if (data[off] != CAP_SYNC_BYTE)
        {
            off++;
            continue;
        }

        plen = (uint16_t)(data[off + 2] | (data[off + 3] << 8));
        if (plen < 2 || (uint16_t)(off + 4 + plen) > len)
        {
            break;
        }

        cmd_id = (uint16_t)(data[off + 4] | (data[off + 5] << 8));
        cap_handle_cmd(cmd_id, &data[off + 6], (uint16_t)(plen - 2), data[off + 1]);

        /* The tool appends a checksum byte, the loop skips it on the next pass. */
        off = (uint16_t)(off + 4 + plen);
    }
}

void app_spp_capture_init(void)
{
    (void)os_timer_create(&s_dsp_cfg_timer, "spp_cfg", CAP_CFG_TIMER_ID,
                          CAP_WARMUP_DELAY_MS, false, cap_cfg_work);
    app_bt_spp_set_rx_cb(cap_on_rx);
    APP_PRINT_INFO0("spp_cap: ready");
}
