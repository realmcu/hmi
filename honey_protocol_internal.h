#ifndef _HONEY_PROTOCOL_INTERNAL_H_
#define _HONEY_PROTOCOL_INTERNAL_H_

#include <stdint.h>
#include <stdbool.h>
#include "honey_protocol.h"

typedef bool (*honey_protocol_ack_fn_t)(uint16_t seq, bool ok);

void honey_protocol_init(honey_protocol_send_fn_t send, honey_protocol_receive_fn_t receive,
                         honey_protocol_frame_cb_t frame_cb,
                         honey_protocol_ack_fn_t ack_cb);

int honey_protocol_receive(uint8_t *data, uint16_t max_len);

void honey_protocol_handle(const uint8_t *data, uint16_t len);

/* Synchronous protocol send. Must only be called from the protocol send task,
 * where the transmit frame, sequence counter and ACK wait are serialized. */
bool honey_protocol_send_direct(const uint8_t *data, uint16_t len, bool ack_required);

/* Send a bare L1 ACK frame. Must only be called from the protocol ACK task. */
bool honey_protocol_send_ack_direct(uint16_t seq, bool ok);

#endif /* _HONEY_PROTOCOL_INTERNAL_H_ */
