/*
 * Copyright (c) 2024, Realtek Semiconductor Corporation. All rights reserved.
 */

#ifndef _APP_BT_SPP_H_
#define _APP_BT_SPP_H_

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Bring the SPP server up. A single-byte 'B' received on the link starts the
 * built-in TX probe, 'S' stops it (see app_spp_bench_* in app_bt_spp.c, build
 * with -DAPP_BT_SPP_TX_BENCH=0 to drop it). Those two single-byte frames are also
 * forwarded to the RX callback.
 */
void app_bt_spp_init(void);

/*
 * Queue one frame for transmission. The call keeps its own RFCOMM frame
 * boundary unless it is longer than the negotiated frame_size, so a receiver
 * that parses by length keeps seeing whole messages.
 *
 * Non-blocking. Returns false when the link is down, when the TX queue is
 * still draining a previous burst, or when len exceeds the queue capacity
 * (APP_BT_SPP_TX_BUF_SIZE). Accepted data is never dropped: it goes out as soon
 * as the peer returns credits.
 */
bool app_bt_spp_send(uint8_t *bd_addr, uint8_t *data, uint16_t len);

/*
 * Same as app_bt_spp_send() but applies back pressure: waits while the queue
 * is full instead of failing and splits len into pieces that fit. Use this for
 * bulk streams (audio, capture dumps) so the producer slows down to the link
 * rate instead of losing data. Returns false on timeout or disconnect.
 */
bool app_bt_spp_send_wait(uint8_t *bd_addr, const uint8_t *data, uint16_t len,
                          uint32_t timeout_ms);

/*
 * Widen or restore the BR/EDR link for bulk transfers: 3-DH5 only, no sniff,
 * guaranteed QoS. Use it before a large upload (capture/record streaming) and
 * switch it off when the burst ends so audio links return to normal.
 */
void app_bt_spp_link_boost(uint8_t *bd_addr, bool on);

/* Free bytes in the TX queue. 0 means the link is down or the queue is full. */
uint16_t app_bt_spp_tx_room(uint8_t *bd_addr);

void app_bt_spp_set_rx_cb(void (*cb)(uint8_t *bd_addr, uint8_t *data, uint16_t len));

#ifdef __cplusplus
}
#endif

#endif /* _APP_BT_SPP_H_ */
