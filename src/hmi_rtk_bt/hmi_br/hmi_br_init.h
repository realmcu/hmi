/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation.
 *
 * SPDX-License-Identifier: LicenseRef-Realtek-5-Clause
 */

#ifndef _HMI_BR_INIT_H_
#define _HMI_BR_INIT_H_

#ifdef __cplusplus
extern "C" {
#endif


/* Call from main(), in this order; profile_init runs after the stack starts. */
void hmi_br_framework_init(void);

void hmi_br_gap_init(void);

void hmi_br_profile_init(void);

#ifdef __cplusplus
}
#endif

#endif /* _HMI_BR_INIT_H_ */
