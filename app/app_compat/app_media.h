#ifndef __APP_MEDIA_H__
#define __APP_MEDIA_H__

#include <stdbool.h>
#include <stdint.h>
#include "app_module.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file  app_media.h
 * @brief A2DP sink state and AVRCP metadata / transport controls.
 */
extern const app_module_t app_media_module;

typedef enum
{
    APP_MEDIA_STATE_IDLE,
    APP_MEDIA_STATE_PLAYING,
    APP_MEDIA_STATE_PAUSED,
} app_media_state_t;

void app_media_audio_ready(void);
app_media_state_t app_media_state(void);
bool app_media_connected(void);
int app_media_play(void);
int app_media_pause(void);
int app_media_next(void);
int app_media_prev(void);
int app_media_volume_set(uint8_t percent);
uint8_t app_media_volume_get(void);
const char *app_media_track_title(void);
const char *app_media_track_artist(void);

/* True while an A2DP playback audio track owns the output path. */
bool app_media_track_active(void);
bool app_media_speaker_free(void);

/** Play one voice prompt from the VP partition for on-device verification. */
bool app_media_voice_prompt_play(uint8_t index, uint8_t language, bool relay);

/* ---- Audio manager fan-out -------------------------------------------
 * The audio manager has a single callback (registered by app_media), so
 * modules that need raw audio events subscribe here instead of calling
 * each other. Callbacks run in the audio callback context and must not
 * block.
 */
typedef void (*app_media_audio_event_cb_t)(uint32_t event, void *param,
                                           uint16_t len);

/** Subscribe from module init(); returns 0 on success. */
int app_media_subscribe_audio_event(app_media_audio_event_cb_t cb);

/* ---- MIC handover -----------------------------------------------------
 * The always-on capture owner (KWS) registers a hook so other capture users
 * can borrow the codec ADC without knowing who owns it.
 */
typedef bool (*app_media_mic_owner_hook_t)(bool release);

/** Register the MIC owner. Only one owner is supported. */
int app_media_mic_owner_register(app_media_mic_owner_hook_t hook);

/** Ask the owner to release the MIC; true when it is free to use. */
bool app_media_mic_release(void);

/** Let the owner take the MIC back. */
void app_media_mic_acquire(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_MEDIA_H__ */
