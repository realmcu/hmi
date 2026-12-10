/*
 * Copyright (c) 2024, Realtek Semiconductor Corporation. All rights reserved.
 */

#ifndef _APP_SPP_CAPTURE_H_
#define _APP_SPP_CAPTURE_H_

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Minimal DSP data-capture channel over SPP, speaking the RTK vendor command
 * set (0x0220 start/stop, 0x0221 data, 0x0222 scenario). The DSP formats and
 * encodes the frames; this side only forwards them.
 */
void app_spp_capture_init(void);

#ifdef __cplusplus
}
#endif

#endif /* _APP_SPP_CAPTURE_H_ */
