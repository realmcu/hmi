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
#include <os_sync.h>

#include "app_ble_ctrl.h"
#include "app_ble_ctrl_service.h"
#include "app_bt_task.h"
#include "honey_log_stream.h"
#include "posix.h"
#include "posix_port.h"

static void app_ble_ctrl_kick_tx(void)
{
    if (!app_bt_notify_hmi_tx())
    {
        APP_PRINT_WARN0("app_ble_ctrl: failed to wake bt task for tx");
    }
}

#define APP_BLE_CTRL_INVALID_CONN   0xFFu
#define APP_BLE_RX_RING_SIZE        1024u
#define APP_BLE_TX_RING_SIZE        1024u
#define APP_BLE_TX_MAX_MTU          247u

static uint8_t s_conn_id = APP_BLE_CTRL_INVALID_CONN;
static bool s_connected;
static uint16_t s_mtu = 23u;

static uint8_t s_rx_ring[APP_BLE_RX_RING_SIZE];
static uint16_t s_rx_head;
static uint16_t s_rx_tail;

/* The protocol task polls app_ble_ctrl_receive() in a tight loop with a
 * higher priority than the BT task. Waiting on this semaphore instead of
 * spinning keeps the BT task scheduled; the CMD write callback gives it. */
static void *s_rx_sem;

/* Outbound frames are queued here and sent from the BT task by
 * app_ble_ctrl_tx_pump(): profile_server must not be called from the
 * protocol task. */
static uint8_t s_tx_ring[APP_BLE_TX_RING_SIZE];
static volatile uint16_t s_tx_head;
static volatile uint16_t s_tx_tail;

/* Cached so the pump does not have to query GAP from a non-BT context. */
static uint8_t s_tx_chunk[APP_BLE_TX_MAX_MTU];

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

    if (s_rx_sem != NULL)
    {
        (void)os_sem_give(s_rx_sem);
    }

#ifdef WRISTBAND_BLE_LOOPBACK
    /* Bring-up aid: echo the CMD write back on EVENT to prove the notify path
     * before honey_protocol is wired in. */
    (void)app_ble_ctrl_send(data, len);
#endif
}

void app_ble_ctrl_init(void)
{
    posix_port_init_all();

    if (s_rx_sem == NULL)
    {
        os_sem_create(&s_rx_sem, 0, 1);
    }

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
    s_tx_head = 0u;
    s_tx_tail = 0u;

    if (!connected)
    {
        /* Protocol rule: BLE disconnect stops the log stream; the phone must
         * send 0x0A/0x01 again after reconnecting. */
        honey_log_stream_close();
    }

    if (s_rx_sem != NULL)
    {
        (void)os_sem_give(s_rx_sem);   /* wake a blocked receiver */
    }
}

bool app_ble_ctrl_is_connected(void)
{
    return s_connected;
}

bool app_ble_ctrl_disconnect(void)
{
    if (!s_connected || s_conn_id == APP_BLE_CTRL_INVALID_CONN)
    {
        return false;
    }
    return le_disconnect(s_conn_id) == GAP_CAUSE_SUCCESS;
}

int app_ble_ctrl_send(const uint8_t *data, uint16_t len)
{
    if (!s_connected || (data == NULL) || (len == 0u))
    {
        return -1;
    }

    /* Single producer: copy into the TX ring inside a critical section. */
    const uint32_t lock = os_lock();
    const uint16_t used = (uint16_t)((s_tx_head + APP_BLE_TX_RING_SIZE - s_tx_tail) %
                                     APP_BLE_TX_RING_SIZE);
    if ((uint32_t)used + len >= APP_BLE_TX_RING_SIZE)
    {
        os_unlock(lock);
        APP_PRINT_ERROR1("app_ble_ctrl_send: tx ring full (%d dropped)", len);
        return -1;
    }
    for (uint16_t i = 0u; i < len; i++)
    {
        s_tx_ring[s_tx_head] = data[i];
        s_tx_head = (uint16_t)((s_tx_head + 1u) % APP_BLE_TX_RING_SIZE);
    }
    os_unlock(lock);

    app_ble_ctrl_kick_tx();
    return (int)len;
}

void app_ble_ctrl_tx_pump(void)
{
    if (!s_connected)
    {
        s_tx_tail = s_tx_head;
        return;
    }

    uint16_t mtu = 23u;
    le_get_conn_param(GAP_PARAM_CONN_MTU_SIZE, &mtu, s_conn_id);
    s_mtu = (mtu > 23u) ? mtu : 23u;

    const uint16_t chunk = (uint16_t)(s_mtu - 3u);
    const uint16_t cap = (chunk < sizeof(s_tx_chunk)) ? chunk : (uint16_t)sizeof(s_tx_chunk);

    while (s_tx_tail != s_tx_head)
    {
        uint16_t n = 0u;
        while ((n < cap) && (s_tx_tail != s_tx_head))
        {
            s_tx_chunk[n++] = s_tx_ring[s_tx_tail];
            s_tx_tail = (uint16_t)((s_tx_tail + 1u) % APP_BLE_TX_RING_SIZE);
        }
        if (!app_ble_ctrl_service_notify(s_conn_id, s_tx_chunk, n))
        {
            APP_PRINT_WARN1("app_ble_ctrl_tx_pump: notify failed, %d bytes dropped", n);
            break;
        }
    }
}

int app_ble_ctrl_receive(uint8_t *data, uint16_t max_len)
{
    uint16_t n = 0u;

    if (data == NULL)
    {
        return 0;
    }

    if (s_rx_tail == s_rx_head && s_rx_sem != NULL)
    {
        (void)os_sem_take(s_rx_sem, 0xFFFFFFFFu);
    }

    while ((n < max_len) && (s_rx_tail != s_rx_head))
    {
        data[n++] = s_rx_ring[s_rx_tail];
        s_rx_tail = (uint16_t)((s_rx_tail + 1u) % APP_BLE_RX_RING_SIZE);
    }

    return (int)n;
}
