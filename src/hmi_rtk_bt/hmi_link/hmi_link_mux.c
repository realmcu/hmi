/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation.
 *
 * SPDX-License-Identifier: LicenseRef-Realtek-5-Clause
 */

#include <string.h>
#include "hmi_link_mux.h"
#include "hmi_proto.h"
#include "trace.h"

static hmi_link_tx_fn_t s_tx[HMI_LINK_COUNT];
static bool             s_ready[HMI_LINK_COUNT];

void hmi_link_mux_init(void)
{
    memset(s_tx, 0, sizeof(s_tx));
    memset(s_ready, 0, sizeof(s_ready));
}

void hmi_link_mux_bind(hmi_link_t link, hmi_link_tx_fn_t tx)
{
    if (link >= HMI_LINK_COUNT)
    {
        return;
    }
    s_tx[link] = tx;
}

void hmi_link_mux_set_ready(hmi_link_t link, bool ready)
{
    if (link >= HMI_LINK_COUNT || s_ready[link] == ready)
    {
        return;
    }
    s_ready[link] = ready;
    APP_PRINT_INFO3("hmi_link: carrier %d ready %d, active %d",
                    link, ready, hmi_link_mux_active());
}

bool hmi_link_mux_ready(hmi_link_t link)
{
    return (link < HMI_LINK_COUNT) ? s_ready[link] : false;
}

hmi_link_t hmi_link_mux_active(void)
{
    if (s_ready[HMI_LINK_SPP] && s_tx[HMI_LINK_SPP] != NULL)
    {
        return HMI_LINK_SPP;
    }
    if (s_ready[HMI_LINK_BLE] && s_tx[HMI_LINK_BLE] != NULL)
    {
        return HMI_LINK_BLE;
    }
    return HMI_LINK_NONE;
}

void hmi_link_mux_tx(const uint8_t *data, uint16_t len)
{
    hmi_link_t link = hmi_link_mux_active();

    if (link == HMI_LINK_NONE || data == NULL || len == 0)
    {
        return;
    }
    s_tx[link](data, len);
}

void hmi_link_mux_rx(hmi_link_t link, const uint8_t *data, uint16_t len)
{
    if (data == NULL || len == 0)
    {
        return;
    }
    if (link != hmi_link_mux_active())
    {
        return;
    }
    proto_rx_feed(data, len);
}
