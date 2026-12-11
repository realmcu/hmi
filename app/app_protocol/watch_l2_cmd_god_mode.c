/*
 * watch_l2_cmd_god_mode.c
 *
 * Wire adapter and session owner for the privileged god-mode channel.
 *
 * The protocol layer owns the system-config buffer: REQUEST allocates it,
 * DATA fills it, and END publishes {buffer, size} to app_god. app_god
 * validates/writes the buffer and publishes {buffer, status} back; this
 * layer frees the buffer and replies to the phone.
 */

#include "watch_l2_cmd_god_mode.h"
#include "watch_l2.h"
#include "honey_protocol.h"
#include "honey_protocol_log.h"
#include "trace.h"

#include "app_event.h"
#include "app_event_defs.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

static uint8_t *s_buf;
static uint32_t s_size;
static uint32_t s_received;
static uint32_t s_crc;
static bool     s_active;

static uint32_t be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16)
           | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, uint16_t len)
{
    for (uint16_t i = 0; i < len; i++)
    {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8u; bit++)
        {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return crc;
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

    (void)honey_protocol_send_without_ack(buf, pos);
}

static void send_ready(uint8_t status, uint16_t chunk_max)
{
    APP_PRINT_ERROR2("L2 GOD ready status=%u chunk=%u",
                     (unsigned)status, (unsigned)chunk_max);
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
    APP_PRINT_ERROR1("L2 GOD result=%u", (unsigned)status);
    god_mode_send(WATCH_L2_GOD_MODE_SYSTEM_CONFIG_UPDATE_RESULT, &status, 1u);
}

static uint8_t result_status(uint8_t status)
{
    switch (status)
    {
    case EVT_GOD_STATUS_OK:            return WATCH_L2_GOD_MODE_RESULT_OK;
    case EVT_GOD_STATUS_CRC_MISMATCH:  return WATCH_L2_GOD_MODE_RESULT_CRC_MISMATCH;
    case EVT_GOD_STATUS_NO_SESSION:    return WATCH_L2_GOD_MODE_RESULT_NO_SESSION;
    case EVT_GOD_STATUS_INVALID_IMAGE: return WATCH_L2_GOD_MODE_RESULT_INVALID_IMAGE;
    case EVT_GOD_STATUS_NO_MEMORY:     return WATCH_L2_GOD_MODE_RESULT_NO_MEMORY;
    case EVT_GOD_STATUS_WRITE_FAIL:    return WATCH_L2_GOD_MODE_RESULT_WRITE_FAIL;
    case EVT_GOD_STATUS_VERIFY_FAIL:   return WATCH_L2_GOD_MODE_RESULT_VERIFY_FAIL;
    default:                    return WATCH_L2_GOD_MODE_RESULT_INCOMPLETE;
    }
}

static void session_free(void)
{
    free(s_buf);
    s_buf      = NULL;
    s_size     = 0;
    s_received = 0;
    s_crc      = 0;
    s_active   = false;
}

static void on_god_done(app_event_id_t id, const void *payload, size_t len,
                        void *user)
{
    (void)id;
    (void)user;

    if (payload == NULL || len != sizeof(const uint8_t *) + 1u)
    {
        return;
    }

    const uint8_t *buf;
    memcpy(&buf, payload, sizeof(buf));
    uint8_t status = ((const uint8_t *)payload)[sizeof(buf)];

    free((void *)buf);
    s_buf      = NULL;
    s_size     = 0;
    s_received = 0;
    s_crc      = 0;
    s_active   = false;

    send_result(result_status(status));
}

static void on_cmd_god_mode(uint8_t version, const watch_l2_kv_t *kvs, uint8_t n)
{
    (void)version;
    APP_PRINT_ERROR1("L2 GOD cmd n=%u", (unsigned)n);

    for (uint8_t i = 0; i < n; i++)
    {
        switch (kvs[i].key)
        {
        case WATCH_L2_GOD_MODE_SYSTEM_CONFIG_UPDATE_REQUEST:
            {
                session_free();

                uint32_t size = be32(kvs[i].val);
                APP_PRINT_ERROR1("L2 GOD req size=%u", (unsigned)size);
                if (size == 0u || size > 0x2000u)
                {
                    send_ready(WATCH_L2_GOD_MODE_READY_INVALID_SIZE, 0u);
                    break;
                }

                s_buf = malloc(size);
                if (s_buf == NULL)
                {
                    send_ready(WATCH_L2_GOD_MODE_READY_NO_MEMORY, 0u);
                    break;
                }

                s_size     = size;
                s_received = 0;
                s_crc      = 0xFFFFFFFFu;
                s_active   = true;
                send_ready(WATCH_L2_GOD_MODE_READY_OK,
                           WATCH_L2_GOD_MODE_CHUNK_MAX);
                break;
            }
        case WATCH_L2_GOD_MODE_SYSTEM_CONFIG_UPDATE_DATA:
            {
                uint16_t len = (kvs[i].val_len > 2u)
                                   ? (uint16_t)(kvs[i].val_len - 2u)
                                   : 0u;
                if (!s_active || len == 0u || s_received + len > s_size)
                {
                    break;
                }

                memcpy(s_buf + s_received, kvs[i].val + 2, len);
                s_crc = crc32_update(s_crc, kvs[i].val + 2, len);
                s_received += len;
                break;
            }
        case WATCH_L2_GOD_MODE_SYSTEM_CONFIG_UPDATE_END:
            {
                if (!s_active)
                {
                    send_result(WATCH_L2_GOD_MODE_RESULT_NO_SESSION);
                    break;
                }

                uint32_t crc = be32(kvs[i].val);
                if (s_received != s_size)
                {
                    session_free();
                    send_result(WATCH_L2_GOD_MODE_RESULT_INCOMPLETE);
                    break;
                }
                if ((s_crc ^ 0xFFFFFFFFu) != crc)
                {
                    session_free();
                    send_result(WATCH_L2_GOD_MODE_RESULT_CRC_MISMATCH);
                    break;
                }

                uint8_t msg[sizeof(const uint8_t *) + sizeof(uint32_t)];
                const uint8_t *buf = s_buf;
                uint32_t size = s_size;
                memcpy(msg, &buf, sizeof(buf));
                memcpy(msg + sizeof(buf), &size, sizeof(size));

                if (app_event_publish(EVT_GOD_SYSTEM_CONFIG_UPDATE_END,
                                      msg, sizeof(msg)) != 0)
                {
                    session_free();
                    send_result(WATCH_L2_GOD_MODE_RESULT_INCOMPLETE);
                    break;
                }

                /* app_god owns the buffer until it publishes DONE. */
                s_active = false;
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
    if (app_event_subscribe(EVT_GOD_SYSTEM_CONFIG_UPDATE_DONE,
                            on_god_done, NULL) != 0)
    {
        HONEY_PROTOCOL_LOG("L2 GOD_MODE: DONE subscribe failed");
    }
}
