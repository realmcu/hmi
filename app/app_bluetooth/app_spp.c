/*
 * Copyright (c) 2024, Realtek Semiconductor Corporation. All rights reserved.
 */

#include <string.h>
#include <os_sync.h>
#include <os_sched.h>
#include "trace.h"
#include "bt_types.h"
#include "btm.h"
#include "bt_spp.h"
#include "bt_sdp.h"
#include "gap_br.h"
#include "app_br_edr_link.h"
#include "app_spp.h"

#define APP_BT_SPP_RFC_CHANN_NUM    0x03
/* Realtek vendor SPP service: the DSP config tool talks to this one, not to
 * the plain 0x1101 serial port. */
#define APP_BT_SPP_VENDOR_CHANN_NUM 0x08
#define APP_BT_SPP_DEFAULT_CREDITS  7

/* Used only when the peer reports frame_size 0 in the connect confirmation. */
#define APP_BT_SPP_FRAME_SIZE_FALLBACK  1011

/* Bytes buffered per link while waiting for the peer to return credits. One
 * full frame is enough to keep the link busy across a credit round trip;
 * raise it when a producer bursts harder than the link drains. */
#ifndef APP_BT_SPP_TX_BUF_SIZE
#define APP_BT_SPP_TX_BUF_SIZE      1024
#endif

/* Queued app_bt_spp_send() calls per link. A call stays one RFCOMM frame
 * boundary unless it is longer than frame_size. */
#ifndef APP_BT_SPP_TX_REC_MAX
#define APP_BT_SPP_TX_REC_MAX       8
#endif

/* Diagnostic TX throughput probe, see app_spp_bench_* below. Build with
 * -DAPP_BT_SPP_TX_BENCH=0 to drop it from the image. */
#ifndef APP_BT_SPP_TX_BENCH
#define APP_BT_SPP_TX_BENCH         1
#endif

/* Extra link reconfiguration (3-DH5 mask + guaranteed QoS) on top of sniff
 * suppression. Kept switchable while tuning: the peer is usually the master
 * and decides the packet type anyway. */
#ifndef APP_BT_SPP_LINK_BOOST_EXTRA
#define APP_BT_SPP_LINK_BOOST_EXTRA 0
#endif

/* Guaranteed-QoS request. Off by default: with tpoll 6 it stopped the link
 * dead a few seconds into a burst when the peer was master. */
#ifndef APP_BT_SPP_LINK_BOOST_QOS
#define APP_BT_SPP_LINK_BOOST_QOS   0
#endif

#ifndef APP_BT_SPP_LINK_BOOST_MASTER
#define APP_BT_SPP_LINK_BOOST_MASTER 0
#endif

static const uint8_t app_spp_uuid128[16] =
{
    0x00, 0x00, 0x11, 0x01, 0x00, 0x00, 0x10, 0x00,
    0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb
};

static const uint8_t app_spp_vendor_uuid128[16] =
{
    0x6a, 0x24, 0xee, 0xab, 0x4b, 0x65, 0x46, 0x93,
    0x98, 0x6b, 0x3c, 0x26, 0xc3, 0x52, 0x26, 0x4f
};

static const uint8_t app_spp_vendor_sdp_record[] =
{
    SDP_DATA_ELEM_SEQ_HDR,
    0x4E,
    /* SDP_ATTR_SRV_CLASS_ID_LIST */
    SDP_UNSIGNED_TWO_BYTE,
    (uint8_t)(SDP_ATTR_SRV_CLASS_ID_LIST >> 8),
    (uint8_t)SDP_ATTR_SRV_CLASS_ID_LIST,
    SDP_DATA_ELEM_SEQ_HDR,
    0x11,
    SDP_UUID128_HDR,
    0x6a, 0x24, 0xee, 0xab, 0x4b, 0x65, 0x46, 0x93,
    0x98, 0x6b, 0x3c, 0x26, 0xc3, 0x52, 0x26, 0x4f,
    /* SDP_ATTR_PROTO_DESC_LIST */
    SDP_UNSIGNED_TWO_BYTE,
    (uint8_t)(SDP_ATTR_PROTO_DESC_LIST >> 8),
    (uint8_t)SDP_ATTR_PROTO_DESC_LIST,
    SDP_DATA_ELEM_SEQ_HDR,
    0x0c,
    SDP_DATA_ELEM_SEQ_HDR,
    0x03,
    SDP_UUID16_HDR,
    (uint8_t)(UUID_L2CAP >> 8),
    (uint8_t)UUID_L2CAP,
    SDP_DATA_ELEM_SEQ_HDR,
    0x05,
    SDP_UUID16_HDR,
    (uint8_t)(UUID_RFCOMM >> 8),
    (uint8_t)UUID_RFCOMM,
    SDP_UNSIGNED_ONE_BYTE,
    APP_BT_SPP_VENDOR_CHANN_NUM,
    /* SDP_ATTR_BROWSE_GROUP_LIST */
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
    /* SDP_ATTR_SRV_NAME */
    SDP_UNSIGNED_TWO_BYTE,
    (uint8_t)((SDP_ATTR_SRV_NAME + SDP_BASE_LANG_OFFSET) >> 8),
    (uint8_t)(SDP_ATTR_SRV_NAME + SDP_BASE_LANG_OFFSET),
    SDP_STRING_HDR,
    0x0B,
    0x72, 0x74, 0x6b, 0x5f, 0x76, 0x6e, 0x64, 0x5f, 0x73, 0x70, 0x70  /* "rtk_vnd_spp" */
};

static const uint8_t app_spp_sdp_record[] =
{
    SDP_DATA_ELEM_SEQ_HDR,
    0x4C,
    /* SDP_ATTR_SRV_CLASS_ID_LIST */
    SDP_UNSIGNED_TWO_BYTE,
    (uint8_t)(SDP_ATTR_SRV_CLASS_ID_LIST >> 8),
    (uint8_t)SDP_ATTR_SRV_CLASS_ID_LIST,
    SDP_DATA_ELEM_SEQ_HDR,
    0x03,
    SDP_UUID16_HDR,
    (uint8_t)(UUID_SERIAL_PORT >> 8),
    (uint8_t)UUID_SERIAL_PORT,
    /* SDP_ATTR_PROTO_DESC_LIST */
    SDP_UNSIGNED_TWO_BYTE,
    (uint8_t)(SDP_ATTR_PROTO_DESC_LIST >> 8),
    (uint8_t)SDP_ATTR_PROTO_DESC_LIST,
    SDP_DATA_ELEM_SEQ_HDR,
    0x0c,
    SDP_DATA_ELEM_SEQ_HDR,
    0x03,
    SDP_UUID16_HDR,
    (uint8_t)(UUID_L2CAP >> 8),
    (uint8_t)UUID_L2CAP,
    SDP_DATA_ELEM_SEQ_HDR,
    0x05,
    SDP_UUID16_HDR,
    (uint8_t)(UUID_RFCOMM >> 8),
    (uint8_t)UUID_RFCOMM,
    SDP_UNSIGNED_ONE_BYTE,
    APP_BT_SPP_RFC_CHANN_NUM,
    /* SDP_ATTR_BROWSE_GROUP_LIST */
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
    /* SDP_ATTR_PROFILE_DESC_LIST */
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
    0x01, 0x02,  /* version 1.2 */
    /* SDP_ATTR_SRV_NAME */
    SDP_UNSIGNED_TWO_BYTE,
    (uint8_t)((SDP_ATTR_SRV_NAME + SDP_BASE_LANG_OFFSET) >> 8),
    (uint8_t)(SDP_ATTR_SRV_NAME + SDP_BASE_LANG_OFFSET),
    SDP_STRING_HDR,
    0x0B,
    0x73, 0x65, 0x72, 0x69, 0x61, 0x6c, 0x20, 0x70, 0x6f, 0x72, 0x74  /* "serial port" */
};

typedef struct
{
    /* Byte ring holding queued frames. Each app_bt_spp_send() call becomes one
     * record so a caller's frame boundary is never merged with the next one. */
    uint8_t  buf[APP_BT_SPP_TX_BUF_SIZE];
    uint16_t rec_len[APP_BT_SPP_TX_REC_MAX];
    uint16_t wr;
    uint16_t rd;
    uint16_t used;
    uint16_t sent;        /* bytes of the head record already handed to BLE */
    uint8_t  head;
    uint8_t  count;
    bool     draining;
    void    *space_sem;   /* given whenever a drain frees room */
} T_APP_BT_SPP_TX;

typedef struct
{
    bool          connected;
    uint8_t       local_server_chann;
    uint8_t       credit;
    uint16_t      frame_size;
    T_APP_BT_SPP_TX  tx;
} T_APP_BT_SPP_CHAN;

static T_APP_BT_SPP_CHAN spp_chan[MAX_BR_LINK_NUM];

static void *spp_lock_handle;
static void (*spp_rx_cb)(uint8_t *bd_addr, uint8_t *data, uint16_t len);

static void spp_lock(void)
{
    if (spp_lock_handle != NULL)
    {
        (void)os_mutex_take(spp_lock_handle, 0xFFFFFFFFu);
    }
}

static void spp_unlock(void)
{
    if (spp_lock_handle != NULL)
    {
        (void)os_mutex_give(spp_lock_handle);
    }
}

static T_APP_BT_SPP_CHAN *find_spp_chan(uint8_t *bd_addr, uint8_t local_server_chann)
{
    T_BR_EDR_LINK *p_link = app_br_edr_find_link(bd_addr);

    if (p_link &&
        spp_chan[p_link->id].connected &&
        spp_chan[p_link->id].local_server_chann == local_server_chann)
    {
        return &spp_chan[p_link->id];
    }
    return NULL;
}

static void spp_tx_reset(T_APP_BT_SPP_TX *tx)
{
    void *sem = tx->space_sem;

    memset(tx, 0, sizeof(*tx));
    tx->space_sem = sem;

    /* Wake producers parked in app_bt_spp_send_wait(); they re-check state. */
    if (sem != NULL)
    {
        (void)os_sem_give(sem);
    }
}

static void spp_chan_reset(T_APP_BT_SPP_CHAN *p_chan)
{
    p_chan->connected          = false;
    p_chan->local_server_chann = 0;
    p_chan->credit             = 0;
    p_chan->frame_size         = 0;
    spp_tx_reset(&p_chan->tx);
}

static uint16_t spp_tx_room(T_APP_BT_SPP_TX *tx)
{
    return (uint16_t)(APP_BT_SPP_TX_BUF_SIZE - tx->used);
}

/* Slide the live bytes down to the front so the next record can be written
 * without crossing the end of the ring. Records must stay contiguous because
 * bt_spp_data_send() charges one credit per frame: a record split at the ring
 * boundary would burn twice the credits for the same payload. */
static void spp_tx_compact(T_APP_BT_SPP_TX *tx)
{
    uint16_t i;

    for (i = 0; i < tx->used; i++)
    {
        tx->buf[i] = tx->buf[(uint16_t)(tx->rd + i) % APP_BT_SPP_TX_BUF_SIZE];
    }

    tx->rd = 0;
    tx->wr = tx->used;
}

/* Reserve len contiguous bytes for one record, or NULL when they do not fit. */
static uint8_t *spp_tx_reserve(T_APP_BT_SPP_TX *tx, uint16_t len)
{
    if (len == 0 || len > spp_tx_room(tx) || tx->count >= APP_BT_SPP_TX_REC_MAX)
    {
        return NULL;
    }

    if ((uint16_t)(tx->wr + len) > APP_BT_SPP_TX_BUF_SIZE)
    {
        spp_tx_compact(tx);
        if ((uint16_t)(tx->wr + len) > APP_BT_SPP_TX_BUF_SIZE)
        {
            return NULL;
        }
    }

    return &tx->buf[tx->wr];
}

/* Publish n bytes written at the reserved spot as one queued record. */
static uint16_t spp_tx_commit(T_APP_BT_SPP_TX *tx, uint16_t n)
{
    uint8_t slot;

    if (n == 0)
    {
        return 0;
    }

    slot = (uint8_t)((tx->head + tx->count) % APP_BT_SPP_TX_REC_MAX);
    tx->rec_len[slot] = n;
    tx->count++;
    tx->used = (uint16_t)(tx->used + n);
    tx->wr = (uint16_t)(tx->wr + n);
    if (tx->wr == APP_BT_SPP_TX_BUF_SIZE)
    {
        tx->wr = 0;
    }

    return n;
}

/* Queue up to len bytes as one record, limited by the free ring space.
 * Returns the number of bytes taken, 0 when the ring is full. */
static uint16_t spp_tx_push(T_APP_BT_SPP_TX *tx, const uint8_t *data, uint16_t len)
{
    uint16_t chunk = spp_tx_room(tx);
    uint8_t *dst;

    if (chunk > len)
    {
        chunk = len;
    }

    dst = spp_tx_reserve(tx, chunk);
    if (dst == NULL)
    {
        return 0;
    }

    memcpy(dst, data, chunk);

    return spp_tx_commit(tx, chunk);
}

/* --- TX throughput probe ------------------------------------------------
 * Answers "how many bytes per second can this SPP link really carry" without
 * a capture pipeline on top. A single 'B' byte received over SPP starts it,
 * 'S' stops it. The payload is a rolling byte counter, so the peer can check
 * that nothing was lost or reordered, and the rate is logged once a second.
 */
#if APP_BT_SPP_TX_BENCH
static bool     s_bench_on;
static uint32_t s_bench_seq;
static uint32_t s_bench_start_ms;
static uint32_t s_bench_mark_ms;
static uint32_t s_bench_rate_bytes;
static uint32_t s_bench_rate_frames;
static uint32_t s_bench_total_bytes;
static uint8_t  s_bench_bd[6];

static void app_spp_bench_start(T_APP_BT_SPP_CHAN *p_chan, uint8_t *bd_addr)
{
    memcpy(s_bench_bd, bd_addr, sizeof(s_bench_bd));
    spp_tx_reset(&p_chan->tx);
    app_bt_spp_link_boost(s_bench_bd, true);
    s_bench_on          = true;
    s_bench_seq         = 0;
    s_bench_start_ms    = (uint32_t)os_sys_time_get();
    s_bench_mark_ms     = s_bench_start_ms;
    s_bench_rate_bytes  = 0;
    s_bench_rate_frames = 0;
    s_bench_total_bytes = 0;
    APP_PRINT_INFO1("app_bt_spp bench: started, frame %d, send 'S' to stop",
                    p_chan->frame_size);
}

static void app_spp_bench_stop(void)
{
    uint32_t elapsed;

    if (!s_bench_on)
    {
        return;
    }

    s_bench_on = false;
    app_bt_spp_link_boost(s_bench_bd, false);
    elapsed = (uint32_t)((uint32_t)os_sys_time_get() - s_bench_start_ms);
    APP_PRINT_INFO3("app_bt_spp bench: stopped, %u bytes in %u ms, avg %u B/s",
                    s_bench_total_bytes, elapsed,
                    elapsed ? (s_bench_total_bytes * 1000u) / elapsed : 0u);
}

/* Top the ring up with one frame of probe payload. */
static void app_spp_bench_fill(T_APP_BT_SPP_CHAN *p_chan)
{
    T_APP_BT_SPP_TX *tx = &p_chan->tx;
    uint16_t frame_max = p_chan->frame_size ? p_chan->frame_size
                                            : APP_BT_SPP_FRAME_SIZE_FALLBACK;
    uint16_t chunk = spp_tx_room(tx);
    uint8_t *dst;
    uint16_t i;

    if (chunk > frame_max)
    {
        chunk = frame_max;
    }

    dst = spp_tx_reserve(tx, chunk);
    if (dst == NULL)
    {
        return;
    }

    for (i = 0; i < chunk; i++)
    {
        dst[i] = (uint8_t)(s_bench_seq + i);
    }

    s_bench_seq += spp_tx_commit(tx, chunk);
}

static void app_spp_bench_account(uint16_t chunk)
{
    uint32_t now;

    s_bench_rate_bytes  += chunk;
    s_bench_rate_frames += 1;
    s_bench_total_bytes += chunk;

    now = (uint32_t)os_sys_time_get();
    if ((uint32_t)(now - s_bench_mark_ms) >= 1000u)
    {
        APP_PRINT_INFO3("app_bt_spp bench: %u B/s, %u frames/s, total %u",
                        s_bench_rate_bytes, s_bench_rate_frames,
                        s_bench_total_bytes);
        s_bench_rate_bytes  = 0;
        s_bench_rate_frames = 0;
        s_bench_mark_ms     = now;
    }
}
#endif /* APP_BT_SPP_TX_BENCH */

/* True when there is something to send. While the probe runs it keeps the
 * ring fed, so the drain loop stays busy for as long as credits come back. */
static bool spp_tx_next(T_APP_BT_SPP_CHAN *p_chan)
{
#if APP_BT_SPP_TX_BENCH
    if (p_chan->tx.count == 0 && s_bench_on)
    {
        app_spp_bench_fill(p_chan);
    }
#endif
    return p_chan->tx.count > 0;
}

/* Hand queued bytes to the controller while the peer keeps credits available.
 * Runs from the credit callback and right after an enqueue, so the link is
 * refilled the moment it has room. */
static void spp_tx_drain(T_APP_BT_SPP_CHAN *p_chan, uint8_t *bd_addr)
{
    T_APP_BT_SPP_TX *tx = &p_chan->tx;
    uint16_t frame_max = p_chan->frame_size ? p_chan->frame_size
                                            : APP_BT_SPP_FRAME_SIZE_FALLBACK;
    bool     room_freed = false;

    if (tx->draining)
    {
        return;
    }
    tx->draining = true;

    while (p_chan->credit > 0 && spp_tx_next(p_chan))
    {
        uint16_t left   = (uint16_t)(tx->rec_len[tx->head] - tx->sent);
        uint16_t chunk  = left < frame_max ? left : frame_max;
        uint16_t contig = (uint16_t)(APP_BT_SPP_TX_BUF_SIZE - tx->rd);

        if (chunk > contig)
        {
            chunk = contig;
        }

        if (!bt_spp_data_send(bd_addr, p_chan->local_server_chann,
                              &tx->buf[tx->rd], chunk, false))
        {
            APP_PRINT_ERROR1("app_bt_spp: data send failed, chann 0x%02x",
                             p_chan->local_server_chann);
            break;
        }

        p_chan->credit--;
        tx->rd = (uint16_t)((tx->rd + chunk) % APP_BT_SPP_TX_BUF_SIZE);
        tx->used = (uint16_t)(tx->used - chunk);
        tx->sent = (uint16_t)(tx->sent + chunk);
        room_freed = true;
#if APP_BT_SPP_TX_BENCH
        app_spp_bench_account(chunk);
#endif

        if (tx->sent >= tx->rec_len[tx->head])
        {
            tx->sent = 0;
            tx->head = (uint8_t)((tx->head + 1) % APP_BT_SPP_TX_REC_MAX);
            tx->count--;
        }
    }

    tx->draining = false;

    if (room_freed && tx->space_sem != NULL)
    {
        (void)os_sem_give(tx->space_sem);
    }
}

static void app_spp_bt_cback(T_BT_EVENT event_type, void *event_buf, uint16_t buf_len)
{
    T_BT_EVENT_PARAM *param = event_buf;
    T_BR_EDR_LINK    *p_link;
    T_APP_BT_SPP_CHAN   *p_chan;

    switch (event_type)
    {
    case BT_EVENT_SPP_CONN_IND:
        p_link = app_br_edr_find_link(param->spp_conn_ind.bd_addr);
        if (p_link != NULL)
        {
            p_chan = &spp_chan[p_link->id];
            bt_spp_connect_cfm(p_link->bd_addr,
                               param->spp_conn_ind.local_server_chann,
                               !p_chan->connected,
                               param->spp_conn_ind.frame_size,
                               APP_BT_SPP_DEFAULT_CREDITS);
        }
        break;

    case BT_EVENT_SPP_CONN_CMPL:
        p_link = app_br_edr_find_link(param->spp_conn_cmpl.bd_addr);
        if (p_link != NULL)
        {
            p_chan = &spp_chan[p_link->id];
            spp_lock();
            spp_chan_reset(p_chan);
            p_chan->connected          = true;
            p_chan->local_server_chann = param->spp_conn_cmpl.local_server_chann;
            p_chan->credit             = param->spp_conn_cmpl.link_credit;
            p_chan->frame_size         = param->spp_conn_cmpl.frame_size;
            APP_PRINT_INFO3("app_bt_spp: connected, chann 0x%02x, credit %d, frame %d",
                            p_chan->local_server_chann,
                            p_chan->credit,
                            p_chan->frame_size);
            spp_unlock();
        }
        break;

    case BT_EVENT_SPP_CREDIT_RCVD:
        p_chan = find_spp_chan(param->spp_credit_rcvd.bd_addr,
                               param->spp_credit_rcvd.local_server_chann);
        if (p_chan != NULL)
        {
            spp_lock();
            p_chan->credit = param->spp_credit_rcvd.link_credit;
            spp_tx_drain(p_chan, param->spp_credit_rcvd.bd_addr);
            spp_unlock();
        }
        break;

    case BT_EVENT_SPP_DATA_IND:
        p_chan = find_spp_chan(param->spp_data_ind.bd_addr,
                               param->spp_data_ind.local_server_chann);
        if (p_chan != NULL)
        {
            bt_spp_credits_give(param->spp_data_ind.bd_addr,
                                param->spp_data_ind.local_server_chann, 1);
#if APP_BT_SPP_TX_BENCH
            if (param->spp_data_ind.len == 1)
            {
                spp_lock();
                if (param->spp_data_ind.data[0] == 'B')
                {
                    app_spp_bench_start(p_chan, param->spp_data_ind.bd_addr);
                    /* Start on the credits already granted at connect instead
                     * of waiting for the peer's next credit update. */
                    spp_tx_drain(p_chan, param->spp_data_ind.bd_addr);
                }
                else if (param->spp_data_ind.data[0] == 'S')
                {
                    app_spp_bench_stop();
                }
                spp_unlock();
            }
#endif
            if (spp_rx_cb != NULL)
            {
                spp_rx_cb(param->spp_data_ind.bd_addr,
                          param->spp_data_ind.data,
                          param->spp_data_ind.len);
            }
        }
        break;

    case BT_EVENT_SPP_DISCONN_CMPL:
        p_chan = find_spp_chan(param->spp_disconn_cmpl.bd_addr,
                               param->spp_disconn_cmpl.local_server_chann);
        if (p_chan != NULL)
        {
            spp_lock();
#if APP_BT_SPP_TX_BENCH
            app_spp_bench_stop();
#endif
            spp_chan_reset(p_chan);
            spp_unlock();
            APP_PRINT_INFO0("app_bt_spp: disconnected");
        }
        break;

    default:
        break;
    }
}

void app_bt_spp_link_boost(uint8_t *bd_addr, bool on)
{
    T_BR_EDR_LINK *p_link = app_br_edr_find_link(bd_addr);

    if (p_link == NULL)
    {
        return;
    }

    if (on)
    {
        /* Widest transfer mode the peer allows: 3-DH5, no sniff, guaranteed
         * QoS. A 1011 byte RFCOMM frame then fits one baseband packet instead
         * of being split in two. */
        (void)bt_sniff_mode_disable(p_link->bd_addr);
#if APP_BT_SPP_LINK_BOOST_MASTER
        /* The peer decides the packet type while it is master; take the role
         * so the 3-DH5 mask below can actually take effect. */
        (void)bt_link_role_switch(p_link->bd_addr, true);
#endif
#if APP_BT_SPP_LINK_BOOST_EXTRA
        (void)gap_br_cfg_acl_pkt_type(p_link->bd_addr,
                                      GAP_PKT_TYPE_DM1 | GAP_PKT_TYPE_DH1 |
                                      GAP_PKT_TYPE_DM3 | GAP_PKT_TYPE_DH3 |
                                      GAP_PKT_TYPE_DM5 | GAP_PKT_TYPE_DH5 |
                                      GAP_PKT_TYPE_NO_2DH1 | GAP_PKT_TYPE_NO_2DH3 |
                                      GAP_PKT_TYPE_NO_2DH5);
#if APP_BT_SPP_LINK_BOOST_QOS
        (void)bt_link_qos_set(p_link->bd_addr, BT_QOS_TYPE_GUARANTEED, 6);
#endif
#endif
    }
    else
    {
        (void)bt_acl_pkt_type_set(p_link->bd_addr, BT_ACL_PKT_TYPE_3M);
        (void)bt_link_qos_set(p_link->bd_addr, BT_QOS_TYPE_GUARANTEED, 40);
        (void)bt_sniff_mode_enable(p_link->bd_addr, 784, 816, 0, 0);
    }

    APP_PRINT_INFO1("app_bt_spp: link boost %d", on);
}

void app_bt_spp_set_rx_cb(void (*cb)(uint8_t *bd_addr, uint8_t *data, uint16_t len))
{
    spp_rx_cb = cb;
}

bool app_bt_spp_send(uint8_t *bd_addr, uint8_t *data, uint16_t len)
{
    T_BR_EDR_LINK  *p_link = app_br_edr_find_link(bd_addr);
    T_APP_BT_SPP_CHAN *p_chan;
    bool            queued = false;

    if (p_link == NULL)
    {
        return false;
    }

    p_chan = &spp_chan[p_link->id];

    spp_lock();
    if (p_chan->connected && len <= spp_tx_room(&p_chan->tx))
    {
        queued = (spp_tx_push(&p_chan->tx, data, len) == len);
        if (queued)
        {
            spp_tx_drain(p_chan, p_link->bd_addr);
        }
    }
    spp_unlock();

    return queued;
}

bool app_bt_spp_send_wait(uint8_t *bd_addr, const uint8_t *data, uint16_t len,
                          uint32_t timeout_ms)
{
    uint32_t deadline = (uint32_t)os_sys_time_get() + timeout_ms;
    uint16_t sent     = 0;

    while (sent < len)
    {
        T_BR_EDR_LINK  *p_link = app_br_edr_find_link(bd_addr);
        T_APP_BT_SPP_CHAN *p_chan;
        uint16_t        chunk;

        if (p_link == NULL)
        {
            return false;
        }

        p_chan = &spp_chan[p_link->id];

        spp_lock();
        if (!p_chan->connected)
        {
            spp_unlock();
            return false;
        }

        chunk = spp_tx_push(&p_chan->tx, data + sent, (uint16_t)(len - sent));
        if (chunk != 0)
        {
            spp_tx_drain(p_chan, p_link->bd_addr);
        }
        spp_unlock();

        if (chunk != 0)
        {
            sent = (uint16_t)(sent + chunk);
            continue;
        }

        if (p_chan->tx.space_sem == NULL)
        {
            return false;
        }

        {
            int32_t left = (int32_t)(deadline - (uint32_t)os_sys_time_get());

            if (left <= 0)
            {
                return false;
            }
            (void)os_sem_take(p_chan->tx.space_sem, (uint32_t)left);
        }
    }

    return true;
}

uint16_t app_bt_spp_tx_room(uint8_t *bd_addr)
{
    T_BR_EDR_LINK  *p_link = app_br_edr_find_link(bd_addr);
    T_APP_BT_SPP_CHAN *p_chan;
    uint16_t        room = 0;

    if (p_link == NULL)
    {
        return 0;
    }

    p_chan = &spp_chan[p_link->id];

    spp_lock();
    if (p_chan->connected)
    {
        room = spp_tx_room(&p_chan->tx);
    }
    spp_unlock();

    return room;
}

void app_bt_spp_init(void)
{
    uint8_t i;

    memset(spp_chan, 0, sizeof(spp_chan));

    if (spp_lock_handle == NULL && !os_mutex_create(&spp_lock_handle))
    {
        APP_PRINT_ERROR0("app_bt_spp: tx lock create failed");
    }

    for (i = 0; i < MAX_BR_LINK_NUM; i++)
    {
        if (!os_sem_create(&spp_chan[i].tx.space_sem, "spptx", 0,
                           APP_BT_SPP_TX_REC_MAX))
        {
            APP_PRINT_ERROR1("app_bt_spp: tx sem create failed, link %d", i);
        }
    }

    bt_sdp_record_add((void *)app_spp_sdp_record);
    bt_sdp_record_add((void *)app_spp_vendor_sdp_record);
    bt_spp_init();
    bt_spp_service_register((uint8_t *)app_spp_uuid128, APP_BT_SPP_RFC_CHANN_NUM);
    bt_spp_service_register((uint8_t *)app_spp_vendor_uuid128, APP_BT_SPP_VENDOR_CHANN_NUM);
    bt_mgr_cback_register(app_spp_bt_cback);
    bt_spp_ertm_mode_set(false);
}
