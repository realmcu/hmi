#ifndef __APP_VAD_H__
#define __APP_VAD_H__

#include <stdint.h>
#include <stdbool.h>

#include "app_module.h"

#ifdef __cplusplus
extern "C" {
#endif

extern const app_module_t app_vad_module;

/* Bring up HW VAD once audio_mgr_init() succeeds. */
void app_vad_audio_ready(void);

bool app_vad_start(void);
void app_vad_stop(void);
bool app_vad_is_active(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_VAD_H__ */
