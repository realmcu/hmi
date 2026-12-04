/*
 * watch_l2_cmd_god_mode.c
 *
 * Thin wire adapter for the privileged god-mode channel. It only parses the
 * L2 keys and publishes EVT_GOD_CMD; all privileged work (session state,
 * image validation, flash write, rollback and reboot) lives in app_god.
 */

#include "watch_l2_cmd_god_mode.h"
#include "watch_l2.h"
#include "honey_protocol.h"
#include "honey_protocol_log.h"

#include "app_event.h"
#include "app_event_defs.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint32_t be16(const uint8_t *p)
{
    return ((uint32_t)p[0] << 8) | (uint32_t)p[1];
}

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16)
           | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void god_mode_send(uint8_t key, const uint8_t *val, uint16_t val_len)
{
    uint8_t buf[2 + 3 + 8];
    if (val_len > 8u)
    {
        return;
    }

    uint16_t pos = 0;
    buf[pos++] = WATCH_L2_CMD_GOD_MODE;
    buf[pos++] = 0x00u;
    buf[pos++] = key;
    buf[pos++] = (uint8_t)((val_len >> 8) & 0xFFu);
    buf[pos++] = (uint8_t)(val_len & 0xFFu);
    for (uint16_t i = 0; i < val_len; i++)
    {
        buf[pos++] = val[i];
    }

    /* The config write can drop the BLE link and a reboot follows, so never
     * block app_task on a 3s x 3 ACK retry. The phone can retry/query. */
    (void)honey_protocol_send_without_ack(buf, pos);
}

static void send_ready(uint8_t status, uint16_t chunk_max)
{
    const uint8_t val[] =
    {
        status,
        (uint8_t)(chunk_max >> 8),
        (uint8_t)(chunk_max & 0xFFu),
    };
    god_mode_send(WATCH_L2_GOD_MODE_SYSTEM_CONFIG_UPDATE_READY, val,
                  sizeof(val));
}

static void send_result(uint8_t status)
{
    god_mode_send(WATCH_L2_GOD_MODE_SYSTEM_CONFIG_UPDATE_RESULT, &status, 1u);
}

static uint8_t ready_status(app_god_status_t status)
{
    switch (status)
    {
    case APP_GOD_OK:        return WATCH_L2_GOD_MODE_READY_OK;
    case APP_GOD_BUSY:      return WATCH_L2_GOD_MODE_READY_BUSY;
    case APP_GOD_NO_MEMORY: return WATCH_L2_GOD_MODE_READY_NO_MEMORY;
    default:                return WATCH_L2_GOD_MODE_READY_INVALID_SIZE;
    }
}

static uint8_t result_status(app_god_status_t status)
{
    switch (status)
    {
    case APP_GOD_OK:            return WATCH_L2_GOD_MODE_RESULT_OK;
    case APP_GOD_CRC_MISMATCH:  return WATCH_L2_GOD_MODE_RESULT_CRC_MISMATCH;
    case APP_GOD_NO_SESSION:    return WATCH_L2_GOD_MODE_RESULT_NO_SESSION;
    case APP_GOD_INVALID_IMAGE: return WATCH_L2_GOD_MODE_RESULT_INVALID_IMAGE;
    case APP_GOD_NO_MEMORY:     return WATCH_L2_GOD_MODE_RESULT_NO_MEMORY;
    case APP_GOD_WRITE_FAIL:    return WATCH_L2_GOD_MODE_RESULT_WRITE_FAIL;
    case APP_GOD_VERIFY_FAIL:   return WATCH_L2_GOD_MODE_RESULT_VERIFY_FAIL;
    default:                    return WATCH_L2_GOD_MODE_RESULT_INCOMPLETE;
    }
}

static void on_god_ready(app_event_id_t id, const void *payload, size_t len,
                         void *user)
{
    (void)id;
    (void)user;

    if (payload == NULL || len != 3u)
    {
        return;
    }

    const uint8_t *val = payload;
    send_ready(ready_status((app_god_status_t)val[0]),
               (uint16_t)(((uint16_t)val[1] << 8) | val[2]));
}

static void on_god_result(app_event_id_t id, const void *payload, size_t len,
                          void *user)
{
    (void)id;
    (void)user;

    if (payload == NULL || len != 1u)
    {
        return;
    }

    send_result(result_status((app_god_status_t)*(const uint8_t *)payload));
}

static void on_cmd_god_mode(uint8_t version, const watch_l2_kv_t *kvs, uint8_t n)
{
    (void)version;

    for (uint8_t i = 0; i < n; i++)
    {
        switch (kvs[i].key)
        {
        case WATCH_L2_GOD_MODE_SYSTEM_CONFIG_UPDATE_REQUEST:
            {

                uint32_t size = be32(kvs[i].val);

                if (app_event_publish(EVT_GOD_SYSTEM_CONFIG_UPDATE_REQUEST,
                                      &size, sizeof(size)) != 0)
                {
                    HONEY_PROTOCOL_LOG("L2 GOD_MODE: BEGIN publish failed");
                    send_ready(WATCH_L2_GOD_MODE_READY_BUSY, 0u);
                }
                break;
            }
        case WATCH_L2_GOD_MODE_SYSTEM_CONFIG_UPDATE_DATA:
            {
                if (kvs[i].val_len <= 2u)
                {
                    send_result(WATCH_L2_GOD_MODE_RESULT_INCOMPLETE);
                    break;
                }

                uint16_t len = (uint16_t)(kvs[i].val_len - 2u);
                uint8_t *chunk = malloc((size_t)len + 4u);
                if (chunk == NULL)
                {
                    send_result(WATCH_L2_GOD_MODE_RESULT_NO_MEMORY);
                    break;
                }

                uint16_t seq = (uint16_t)be16(kvs[i].val);
                chunk[0] = (uint8_t)(seq >> 8);
                chunk[1] = (uint8_t)(seq & 0xFFu);
                chunk[2] = (uint8_t)(len >> 8);
                chunk[3] = (uint8_t)(len & 0xFFu);
                memcpy(chunk + 4, kvs[i].val + 2, len);

                const uint8_t *ptr = chunk;
                if (app_event_publish(EVT_GOD_SYSTEM_CONFIG_UPDATE_DATA,
                                      &ptr, sizeof(ptr)) != 0)
                {
                    free(chunk);
                    HONEY_PROTOCOL_LOG("L2 GOD_MODE: DATA publish failed");
                    send_result(WATCH_L2_GOD_MODE_RESULT_INCOMPLETE);
                }
                break;
            }
        case WATCH_L2_GOD_MODE_SYSTEM_CONFIG_UPDATE_END:
            {
                if (kvs[i].val_len < 4u)
                {
                    send_result(WATCH_L2_GOD_MODE_RESULT_INCOMPLETE);
                    break;
                }

                uint32_t crc = be32(kvs[i].val);

                if (app_event_publish(EVT_GOD_SYSTEM_CONFIG_UPDATE_END,
                                      &crc, sizeof(crc)) != 0)
                {
                    HONEY_PROTOCOL_LOG("L2 GOD_MODE: END publish failed");
                    send_result(WATCH_L2_GOD_MODE_RESULT_INCOMPLETE);
                }
                break;
            }
        case WATCH_L2_GOD_MODE_SYSTEM_CONFIG_UPDATE_READY:
        case WATCH_L2_GOD_MODE_SYSTEM_CONFIG_UPDATE_RESULT:
            HONEY_PROTOCOL_LOG("L2 GOD_MODE: watch-only key=0x%02x ignored",
                               kvs[i].key);
            break;
        default:
            {
                const uint8_t status =
                    WATCH_L2_GOD_MODE_STATUS_UNSUPPORTED_KEY;
                HONEY_PROTOCOL_LOG("L2 GOD_MODE: unsupported key=0x%02x",
                                   kvs[i].key);
                god_mode_send(kvs[i].key, &status, 1u);
                break;
            }
        }
    }
}

void watch_l2_god_mode_register(void)
{
    watch_l2_register(WATCH_L2_CMD_GOD_MODE, on_cmd_god_mode);
    if (app_event_subscribe(EVT_GOD_READY, on_god_ready, NULL) != 0)
    {
        HONEY_PROTOCOL_LOG("L2 GOD_MODE: EVT_GOD_READY subscribe failed");
    }
    if (app_event_subscribe(EVT_GOD_RESULT, on_god_result, NULL) != 0)
    {
        HONEY_PROTOCOL_LOG("L2 GOD_MODE: EVT_GOD_RESULT subscribe failed");
    }
}
