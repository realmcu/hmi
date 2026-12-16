#ifndef _HONEY_PROTOCOL_LOG_H_
#define _HONEY_PROTOCOL_LOG_H_

#include <stdint.h>
#include <stdio.h>
#include "trace.h"

/* HONEY_PROTOCOL_LOG_ENABLE  1 / 0  (default 1) */
#ifndef HONEY_PROTOCOL_LOG_ENABLE
#define HONEY_PROTOCOL_LOG_ENABLE  1
#endif

#if HONEY_PROTOCOL_LOG_ENABLE
/* Log through the SDK trace port (log_direct).  printf() pulls in newlib's
 * stdio buffer allocation (_malloc_r -> _sbrk), and libnosys' _sbrk heap
 * starts at the RTL8762D RTOS heap base, so it corrupts RTOS objects. */
#define HONEY_PROTOCOL_LOG(fmt, ...)  DBG_DIRECT("[HONEY_PROTOCOL] " fmt, ##__VA_ARGS__)

/* Dump up to HONEY_PROTOCOL_LOG_HEX_MAX bytes of a buffer, hex, space-separated.
 * Truncates with a trailing "..." when longer. */
#ifndef HONEY_PROTOCOL_LOG_HEX_MAX
#define HONEY_PROTOCOL_LOG_HEX_MAX  32
#endif
#define HONEY_PROTOCOL_LOG_HEX(prefix, buf, buflen) do {                            \
        const uint8_t *_b = (const uint8_t *)(buf);                                 \
        uint16_t _n = (uint16_t)(buflen);                                           \
        uint16_t _cap = (_n > HONEY_PROTOCOL_LOG_HEX_MAX) ? HONEY_PROTOCOL_LOG_HEX_MAX : _n; \
        char _line[128];                                                            \
        int _len = snprintf(_line, sizeof(_line),                                   \
                            "[HONEY_PROTOCOL] " prefix " len=%u data=",             \
                            (unsigned)_n);                                          \
        if (_len < 0) { _len = 0; }                                                 \
        if (_len >= (int)sizeof(_line)) { _len = (int)sizeof(_line) - 1; }          \
        for (uint16_t _i = 0; _i < _cap && _len + 4 < (int)sizeof(_line); _i++) {   \
            int _w = snprintf(_line + _len, sizeof(_line) - (size_t)_len,           \
                              "%02X ", _b[_i]);                                     \
            if (_w < 0) { break; }                                                  \
            _len += _w;                                                             \
            if (_len >= (int)sizeof(_line)) { _len = (int)sizeof(_line) - 1; break; } \
        }                                                                           \
        if (_len + 4 < (int)sizeof(_line)) {                                        \
            (void)snprintf(_line + _len, sizeof(_line) - (size_t)_len, "%s",        \
                           (_n > HONEY_PROTOCOL_LOG_HEX_MAX) ? "..." : "");         \
        }                                                                           \
        DBG_DIRECT("%s", _line);                                                    \
    } while (0)
#else
#define HONEY_PROTOCOL_LOG(fmt, ...)             do {} while(0)
#define HONEY_PROTOCOL_LOG_HEX(prefix, buf, len) do {} while(0)
#endif

#endif /* _HONEY_PROTOCOL_LOG_H_ */
