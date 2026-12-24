/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef WIFI_SDIO_H_
#define WIFI_SDIO_H_

#include <stdint.h>

/* Initialize the SDIO link to the z2plus Wi-Fi module (sdhc0, SDIO func 1)
 * and arm the RX interrupt. */
int wifi_sdio_init(void);

/* Counters updated by the SDIO RX thread. */
struct wifi_sdio_stats
{
    uint32_t packets;
    uint32_t bytes;
    uint32_t last_len;
    uint8_t  first_bytes[8];
    uint32_t first_valid;
    uint32_t first_word;
    uint32_t sum;
};

void wifi_sdio_get_stats(struct wifi_sdio_stats *out);

#endif /* WIFI_SDIO_H_ */
