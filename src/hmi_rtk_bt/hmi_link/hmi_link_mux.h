/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation.
 *
 * SPDX-License-Identifier: LicenseRef-Realtek-5-Clause
 */

#ifndef _HMI_LINK_MUX_H_
#define _HMI_LINK_MUX_H_

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif


typedef enum
{
    HMI_LINK_NONE = 0,
    HMI_LINK_BLE,
    HMI_LINK_SPP,
    HMI_LINK_COUNT
} hmi_link_t;

typedef void (*hmi_link_tx_fn_t)(const uint8_t *data, uint16_t len);

void hmi_link_mux_init(void);

/** Register a carrier's frame sink. Passing NULL unbinds. */
void hmi_link_mux_bind(hmi_link_t link, hmi_link_tx_fn_t tx);

/** Mark a carrier as able / unable to carry bytes. */
void hmi_link_mux_set_ready(hmi_link_t link, bool ready);
bool hmi_link_mux_ready(hmi_link_t link);

hmi_link_t hmi_link_mux_active(void);

/** proto_tx_fn_t: send one L1 frame on the active carrier. */
void hmi_link_mux_tx(const uint8_t *data, uint16_t len);

void hmi_link_mux_rx(hmi_link_t link, const uint8_t *data, uint16_t len);

#ifdef __cplusplus
}
#endif

#endif /* _HMI_LINK_MUX_H_ */
