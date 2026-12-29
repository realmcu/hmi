#ifndef _HONEY_PROTOCOL_H_
#define _HONEY_PROTOCOL_H_

#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
#include <stdbool.h>

/*============================================================================*
 *                              Macros
 *============================================================================*/

#define HONEY_PROTOCOL_MAX_PAYLOAD_LEN   (2048 + 8)     /* max payload per frame per spec; BLE L0 layer handles MTU chunking */

/*============================================================================*
 *                              Types
 *============================================================================*/

typedef int (*honey_protocol_send_fn_t)(const uint8_t *data, uint16_t len);
typedef int (*honey_protocol_receive_fn_t)(uint8_t *data,       uint16_t max_len);
typedef void (*honey_protocol_frame_cb_t)(const uint8_t *data, uint16_t len);

/*============================================================================*
 *                              Functions
 *============================================================================*/

/**
 * @brief  Send a framed payload and request an L1 ACK.
 *
 * On the protocol send task this sends synchronously and waits for ACK.
 * From any other task the payload is copied and queued to the send task. If
 * the send queue is full, the caller waits until the send task frees a slot.
 *
 * @param data  Payload pointer; must not exceed HONEY_PROTOCOL_MAX_PAYLOAD_LEN bytes.
 * @param len   Payload length.
 * @return In protocol context: true when ACKed, false on send error/timeout.
 *         Outside protocol context: true when accepted for async delivery.
 */
bool honey_protocol_send_with_ack(const uint8_t *data, uint16_t len);

/**
 * @brief  Send a framed payload without requesting an L1 ACK.
 *
 * Clears the ACK request bit (bit6) in the L1 header. On the protocol send
 * task this returns after the transport send completes. From any other task
 * the payload is copied and queued to the send task; if the send queue is full,
 * the caller waits until the send task frees a slot.
 *
 * @param data  Payload pointer; must not exceed HONEY_PROTOCOL_MAX_PAYLOAD_LEN bytes.
 * @param len   Payload length.
 * @return In protocol context: true when the transport send succeeds.
 *         Outside protocol context: true when accepted for async delivery.
 */
bool honey_protocol_send_without_ack(const uint8_t *data, uint16_t len);

/**
 * @brief  Try to queue a framed payload without an L1 ACK, never blocking.
 *
 * This is intended for best-effort streams such as the live log path. If the
 * protocol TX queue is full or the protocol tasks are not ready, the payload
 * is dropped and false is returned immediately.
 *
 * @param data  Payload pointer; must not exceed HONEY_PROTOCOL_MAX_PAYLOAD_LEN bytes.
 * @param len   Payload length.
 * @return true when the payload was queued for delivery, false when dropped.
 */
bool honey_protocol_try_send_without_ack(const uint8_t *data, uint16_t len);

#ifdef __cplusplus
}
#endif

#endif /* _HONEY_PROTOCOL_H_ */
