/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation.
 *
 * SPDX-License-Identifier: LicenseRef-Realtek-5-Clause
 */

#ifndef APP_FONT_CACHE_H
#define APP_FONT_CACHE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Cross-frame glyph cache for the six vector labels of the dashboard's second
 * view (see app_font_cache.c).  Bit i set: s_targets[i] is currently cached;
 * diagnostic only, the enable itself is automatic. */
uint32_t app_font_cache_state(void);

#ifdef __cplusplus
}
#endif

#endif /* APP_FONT_CACHE_H */
