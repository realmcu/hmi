/* SPDX-License-Identifier: Apache-2.0 */

#include "honey_log_stream.h"

#include "honey_protocol.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define HONEY_LOG_STREAM_HDR_LEN   5u
#define HONEY_LOG_STREAM_LINE_MAX  512u

static volatile bool s_stream_open;

static char level_char(honey_log_stream_level_t level)
{
    switch (level)
    {
    case HONEY_LOG_STREAM_LEVEL_ERROR:
        return 'E';
    case HONEY_LOG_STREAM_LEVEL_WARN:
        return 'W';
    case HONEY_LOG_STREAM_LEVEL_INFO:
        return 'I';
    case HONEY_LOG_STREAM_LEVEL_DEBUG:
    default:
        return 'D';
    }
}

static bool send_chunk(const uint8_t *data, uint16_t len)
{
    uint8_t frame[HONEY_LOG_STREAM_HDR_LEN + HONEY_LOG_STREAM_MAX_VALUE_LEN];

    if (data == NULL || len == 0u || len > HONEY_LOG_STREAM_MAX_VALUE_LEN)
    {
        return false;
    }

    frame[0] = HONEY_LOG_STREAM_L2_CMD;
    frame[1] = (uint8_t)(HONEY_LOG_STREAM_L2_VERSION << 4);
    frame[2] = HONEY_LOG_STREAM_L2_SEND;
    frame[3] = (uint8_t)(len >> 8);
    frame[4] = (uint8_t)(len & 0xFFu);
    memcpy(frame + HONEY_LOG_STREAM_HDR_LEN, data, len);

    return honey_protocol_try_send_without_ack(
        frame, (uint16_t)(HONEY_LOG_STREAM_HDR_LEN + len));
}

bool honey_log_stream_open(void)
{
    s_stream_open = true;
    return true;
}

void honey_log_stream_close(void)
{
    s_stream_open = false;
}

bool honey_log_stream_is_open(void)
{
    return s_stream_open;
}

bool honey_log_stream_write(const uint8_t *data, size_t len)
{
    if (!s_stream_open || data == NULL || len == 0u)
    {
        return false;
    }

    size_t off = 0u;
    while (off < len)
    {
        size_t chunk = len - off;
        if (chunk > HONEY_LOG_STREAM_MAX_VALUE_LEN)
        {
            chunk = HONEY_LOG_STREAM_MAX_VALUE_LEN;
        }

        if (!send_chunk(data + off, (uint16_t)chunk))
        {
            return false;
        }
        off += chunk;
    }
    return true;
}

bool honey_log_stream_log(honey_log_stream_level_t level, const char *tag,
                          const char *fmt, ...)
{
    if (!s_stream_open || fmt == NULL)
    {
        return false;
    }

    char line[HONEY_LOG_STREAM_LINE_MAX];
    const char *safe_tag = (tag != NULL && tag[0] != '\0') ? tag : "app";
    int pos = snprintf(line, sizeof(line), "[%c] %s: ",
                       level_char(level), safe_tag);
    if (pos < 0 || (size_t)pos >= sizeof(line))
    {
        return false;
    }

    size_t used = (size_t)pos;
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(line + used, sizeof(line) - used, fmt, ap);
    va_end(ap);
    if (n < 0)
    {
        return false;
    }

    if ((size_t)n >= sizeof(line) - used)
    {
        used = sizeof(line) - 1u;
    }
    else
    {
        used += (size_t)n;
    }

    if (used < sizeof(line) - 1u && (used == 0u || line[used - 1u] != '\n'))
    {
        line[used++] = '\n';
        line[used] = '\0';
    }

    return honey_log_stream_write((const uint8_t *)line, used);
}
