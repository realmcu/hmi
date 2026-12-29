#ifndef HONEY_LOG_STREAM_H
#define HONEY_LOG_STREAM_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Independent second log path, carried on HoneyProtocol L2 CMD 0x0A.
 *
 * The existing trace.h UART path is untouched and shares no formatting buffer
 * or state with this stream. Upper layers control it explicitly with
 * honey_log_stream_open()/close(); it is not tied to L2 command dispatch.
 * Bytes are emitted as L2 0x0A/0x03 frames.
 *
 * This API formats ordinary C printf arguments. Do not pass trace.h
 * TRACE_STRING()/TRACE_BINARY() tokens here; use normal strings and values.
 */

#define HONEY_LOG_STREAM_L2_VERSION      0x00u
#define HONEY_LOG_STREAM_L2_CMD          0x0Au
#define HONEY_LOG_STREAM_L2_SEND         0x03u
#define HONEY_LOG_STREAM_MAX_VALUE_LEN   499u

typedef enum
{
    HONEY_LOG_STREAM_LEVEL_ERROR = 0,
    HONEY_LOG_STREAM_LEVEL_WARN,
    HONEY_LOG_STREAM_LEVEL_INFO,
    HONEY_LOG_STREAM_LEVEL_DEBUG,
} honey_log_stream_level_t;

/* Enable/disable the HoneyProtocol log stream from the upper layer. */
bool honey_log_stream_open(void);
void honey_log_stream_close(void);
bool honey_log_stream_is_open(void);

/* Forward raw bytes as 0x0A/0x03. Large buffers are split into <=499-byte
 * values. Never blocks: returns false when the stream is closed or the TX
 * queue is full. Call from task context, not from an interrupt handler. */
bool honey_log_stream_write(const uint8_t *data, size_t len);

/* Format "[E|W|I|D] tag: message\n" into a private stack buffer and send it.
 * The stream is checked before formatting so disabled logging is cheap. */
bool honey_log_stream_log(honey_log_stream_level_t level, const char *tag,
                          const char *fmt, ...);

#define HONEY_LOG_STREAM_E(tag, ...) \
    honey_log_stream_log(HONEY_LOG_STREAM_LEVEL_ERROR, tag, __VA_ARGS__)
#define HONEY_LOG_STREAM_W(tag, ...) \
    honey_log_stream_log(HONEY_LOG_STREAM_LEVEL_WARN, tag, __VA_ARGS__)
#define HONEY_LOG_STREAM_I(tag, ...) \
    honey_log_stream_log(HONEY_LOG_STREAM_LEVEL_INFO, tag, __VA_ARGS__)
#define HONEY_LOG_STREAM_D(tag, ...) \
    honey_log_stream_log(HONEY_LOG_STREAM_LEVEL_DEBUG, tag, __VA_ARGS__)

#ifdef __cplusplus
}
#endif

#endif /* HONEY_LOG_STREAM_H */
