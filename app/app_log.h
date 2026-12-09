#ifndef APP_LOG_H
#define APP_LOG_H

#include "trace.h"

/* Application log, goes out through the ROM log channel. */
#define APP_LOG(fmt, ...)   DBG_DIRECT("[app] " fmt, ##__VA_ARGS__)

#endif /* APP_LOG_H */
