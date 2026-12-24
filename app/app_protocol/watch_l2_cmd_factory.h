#ifndef _WATCH_L2_CMD_FACTORY_H_
#define _WATCH_L2_CMD_FACTORY_H_

#include "watch_l2_cmd_ids.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

void watch_l2_factory_register(void);

/**
 * @brief  Copy the device serial number as printable ASCII.
 *
 * Uses the factory-provisioned @c fac.sn value when it is valid, otherwise
 * derives the existing 8773Gxxxxxx serial from the local Bluetooth address.
 * The output is always NUL-terminated when capacity is non-zero.
 *
 * @return Serial length (0 on unavailable/invalid serial or small buffer).
 */
size_t watch_l2_factory_get_serial(char *out, size_t capacity);

#ifdef __cplusplus
}
#endif

#endif /* _WATCH_L2_CMD_FACTORY_H_ */
