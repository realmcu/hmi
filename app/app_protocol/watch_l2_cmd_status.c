#include "watch_l2_cmd_status.h"
#include "watch_l2.h"
#include "honey_protocol.h"
#include "honey_protocol_log.h"
#include "app_power.h"

#include <stdint.h>

#define STATUS_VALUE_UNKNOWN    0xFFu
#define STATUS_VOLTAGE_UNKNOWN  0xFFFFu
#define STATUS_VALUE_LEN        4u

static void send_status(void)
{
    uint8_t battery = STATUS_VALUE_UNKNOWN;
    uint8_t charging = STATUS_VALUE_UNKNOWN;
    int16_t millivolts = 0;
    uint16_t voltage = STATUS_VOLTAGE_UNKNOWN;

    (void)app_power_get_battery(&battery);
    (void)app_power_get_charger_state(&charging);
    if (app_power_get_voltage_mv(&millivolts) && millivolts > 0)
    {
        voltage = (uint16_t)millivolts;
    }

    const uint8_t rsp[] =
    {
        WATCH_L2_CMD_STATUS,
        0x00u,
        WATCH_L2_STATUS_VALUE,
        0x00u, STATUS_VALUE_LEN,
        battery,
        charging,
        (uint8_t)(voltage >> 8),
        (uint8_t)(voltage & 0xFFu),
    };
    if (!honey_protocol_send_with_ack(rsp, sizeof(rsp)))
    {
        HONEY_PROTOCOL_LOG("L2 STATUS response post failed");
    }
    else
    {
        HONEY_PROTOCOL_LOG("L2 STATUS battery=%u charging=%u voltage=%u mV",
                           (unsigned)battery, (unsigned)charging,
                           (unsigned)voltage);
    }
}

static void on_cmd_status(uint8_t version, const watch_l2_kv_t *kvs, uint8_t n)
{
    if (version != 0u)
    {
        HONEY_PROTOCOL_LOG("L2 STATUS unsupported version=%u", (unsigned)version);
        return;
    }

    for (uint8_t i = 0u; i < n; i++)
    {
        HONEY_PROTOCOL_LOG("L2 STATUS key=0x%02x val_len=%d",
                           kvs[i].key, kvs[i].val_len);
        if (kvs[i].key == WATCH_L2_STATUS_GET)
        {
            send_status();
        }
    }
}

void watch_l2_status_register(void)
{
    watch_l2_register(WATCH_L2_CMD_STATUS, on_cmd_status);
}
