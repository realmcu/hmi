/*
 * app_ble_ctrl.c
 *
 * BLE transport of the app layer on the RTL8762D: the private HMI service
 * (0xFFC1 write / 0xFFC2 notify) carries honey_protocol frames. The watch
 * version used the RTL87x3G extended profile API; this one uses the SDK's
 * profile server plus a chunked notify and a receive ring.
 */
#include <string.h>

#include <gap.h>
#include <gap_le.h>
#include <gap_conn_le.h>
#include <profile_server.h>
#include <trace.h>

#include "app_ble_ctrl.h"
#include "app_ble_ctrl_service.h"

#define APP_BLE_CTRL_INVALID_CONN   0xFFu
#define APP_BLE_RX_RING_SIZE        1024u

static uint8_t s_conn_id = APP_BLE_CTRL_INVALID_CONN;
static bool s_connected;
static uint16_t s_mtu = 23u;

static uint8_t s_rx_ring[APP_BLE_RX_RING_SIZE];
static uint16_t s_rx_head;
static uint16_t s_rx_tail;

static void app_ble_ctrl_on_write(uint8_t conn_id, uint8_t *data, uint16_t len)
{
    (void)conn_id;

    for (uint16_t i = 0; i < len; i++)
    {
        uint16_t next = (uint16_t)((s_rx_head + 1u) % APP_BLE_RX_RING_SIZE);
        if (next == s_rx_tail)
        {
            APP_PRINT_WARN0("hmi rx ring full, byte dropped");
            break;
        }
        s_rx_ring[s_rx_head] = data[i];
        s_rx_head = next;
    }

#ifdef WRISTBAND_BLE_LOOPBACK
    /* Bring-up aid: echo the CMD write back on EVENT to prove the notify path
     * before honey_protocol is wired in. */
    (void)app_ble_ctrl_send(data, len);
#endif
}

void app_ble_ctrl_init(void)
{
    if (!app_ble_ctrl_service_add(app_ble_ctrl_on_write))
    {
        APP_PRINT_ERROR0("app_ble_ctrl_init: service add failed");
        return;
    }
    s_rx_head = 0u;
    s_rx_tail = 0u;
}

void app_ble_ctrl_set_connection(uint8_t conn_id, bool connected)
{
    s_connected = connected;
    s_conn_id = connected ? conn_id : APP_BLE_CTRL_INVALID_CONN;
    s_rx_head = 0u;
    s_rx_tail = 0u;
}

bool app_ble_ctrl_is_connected(void)
{
    return s_connected;
}

int app_ble_ctrl_send(const uint8_t *data, uint16_t len)
{
    uint16_t chunk;
    uint16_t sent = 0u;

    if (!s_connected || (data == NULL))
    {
        return -1;
    }

    /* Read the negotiated MTU here, not from the GAP message handler: the call
     * is synchronous and would stall the BT task while it dispatches. */
    uint16_t mtu = 23u;
    le_get_conn_param(GAP_PARAM_CONN_MTU_SIZE, &mtu, s_conn_id);
    s_mtu = (mtu > 23u) ? mtu : 23u;

    chunk = (uint16_t)(s_mtu - 3u);
    while (sent < len)
    {
        uint16_t n = (uint16_t)((len - sent) > chunk ? chunk : (len - sent));
        if (!app_ble_ctrl_service_notify(s_conn_id, (uint8_t *)(data + sent), n))
        {
            APP_PRINT_ERROR2("app_ble_ctrl_send: notify failed at %d/%d", sent, len);
            return -1;
        }
        sent = (uint16_t)(sent + n);
    }

    return (int)len;
}

int app_ble_ctrl_receive(uint8_t *data, uint16_t max_len)
{
    uint16_t n = 0u;

    if (data == NULL)
    {
        return 0;
    }

    while ((n < max_len) && (s_rx_tail != s_rx_head))
    {
        data[n++] = s_rx_ring[s_rx_tail];
        s_rx_tail = (uint16_t)((s_rx_tail + 1u) % APP_BLE_RX_RING_SIZE);
    }

    return (int)n;
}
