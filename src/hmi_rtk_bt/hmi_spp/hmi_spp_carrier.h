/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation.
 *
 * SPDX-License-Identifier: LicenseRef-Realtek-5-Clause
 */

#ifndef _HMI_SPP_CARRIER_H_
#define _HMI_SPP_CARRIER_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif


void hmi_spp_carrier_init(void);

/** True while an RFCOMM channel is connected and usable. */
bool hmi_spp_carrier_ready(void);

/** proto_tx_fn_t implementation: queue / send one L1 frame. */
void hmi_spp_carrier_tx(const uint8_t *data, uint16_t len);

void hmi_spp_carrier_poll(void);

/** Negotiated peer frame size in bytes, 0 while disconnected. */
uint16_t hmi_spp_carrier_peer_frame_size(void);

#ifdef __cplusplus
}
#endif

#endif /* _HMI_SPP_CARRIER_H_ */
