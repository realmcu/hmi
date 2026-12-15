#ifndef __APP_KWS_H__
#define __APP_KWS_H__

#include <stdint.h>

#include "app_module.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const app_module_t app_kws_module;

/* Brought up once audio_mgr_init() succeeds; starts the MIC track. */
void app_kws_audio_ready(void);

/* Pause / resume the MIC track. Called when a call or a recording owns the
 * MIC, and when that consumer finishes. */
void app_kws_suspend(void);
void app_kws_resume(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_KWS_H__ */
