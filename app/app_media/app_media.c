/* Audio event bridge for record/KWS, plus optional A2DP/AVRCP playback. */
#include "app_media.h"
#include "app_event.h"
#include "app_event_defs.h"
#include "trace.h"

static void on_voice_prompt_request(app_event_id_t id, const void *payload,
                                    size_t len, void *user)
{
    (void)id;
    (void)user;
    uint16_t packed = 0u;
    if (payload != NULL && len == sizeof(packed))
    {
        packed = *(const uint16_t *)payload;
    }
    const uint8_t index = (uint8_t)(packed & 0xFFu);
    const uint8_t language = (uint8_t)((packed >> 8) & 0xFFu);
    bool ok = app_media_voice_prompt_play(index, language, false);
    const uint8_t response = ok ? 1u : 0u;
    if (app_event_publish(EVT_VOICE_PROMPT_RSP, &response, sizeof(response)) != 0)
    {
        APP_PRINT_WARN0("media: VP response publish failed");
    }
}

#include <stddef.h>
#include <string.h>
#include <zephyr/kernel.h>
#include "app_timer.h"
#include "audio.h"
#include "audio_plugin.h"
#include "audio_route.h"
#include "audio_track.h"
#include "audio_volume.h"
#include "voice_prompt.h"
#include "bt_a2dp.h"
#include "hal_gpio.h"
#if __has_include("app_a2dp.h") && __has_include("app_avrcp.h")
#include "app_a2dp.h"
#include "app_avrcp.h"
#define MEDIA_HAVE_BT 1
#else
/* app_bluetooth deleted: keep the audio hub, drop A2DP/AVRCP playback. */
#define MEDIA_HAVE_BT 0
#endif
#include "app_event.h"
#include "app_event_defs.h"
#include "trace.h"

#define MEDIA_LATENCY_MS 120
#define SPEAKER_AMP_PIN P1_1
#define MEDIA_AUDIO_SUBS_MAX 4

static T_AUDIO_PLUGIN_HANDLE plugin;
static uint8_t timer_module;
static uint8_t timer_index;
static void *amp_context;
static T_AUDIO_TRACK_HANDLE track;
static bool audio_ready;
static bool started;
static uint8_t volume = 8;
static unsigned packets;
static unsigned dropped;
static app_media_audio_event_cb_t s_audio_subs[MEDIA_AUDIO_SUBS_MAX];
static app_media_mic_owner_hook_t s_mic_owner;
static bool s_record_active;

int app_media_subscribe_audio_event(app_media_audio_event_cb_t cb)
{
    if (cb == NULL)
    {
        return -1;
    }
    for (size_t i = 0; i < MEDIA_AUDIO_SUBS_MAX; ++i)
    {
        if (s_audio_subs[i] == cb)
        {
            return 0;
        }
        if (s_audio_subs[i] == NULL)
        {
            s_audio_subs[i] = cb;
            return 0;
        }
    }
    return -1;
}

int app_media_mic_owner_register(app_media_mic_owner_hook_t hook)
{
    if (hook == NULL || s_mic_owner != NULL)
    {
        return -1;
    }
    s_mic_owner = hook;
    return 0;
}

bool app_media_mic_release(void)
{
    return (s_mic_owner == NULL) ? true : s_mic_owner(true);
}

void app_media_mic_acquire(void)
{
    if (s_mic_owner != NULL)
    {
        (void)s_mic_owner(false);
    }
}

static void amp_timer(uint8_t event, uint16_t param)
{
    (void)event;
    (void)param;
    app_stop_timer(&timer_index);
    if (amp_context != NULL)
    {
        void *context = amp_context;
        amp_context = NULL;
        audio_plugin_msg_send(plugin, context);
    }
}

static void amp_on(T_AUDIO_PLUGIN_HANDLE handle, T_AUDIO_PLUGIN_PARAM param, void *context)
{
    (void)handle;
    (void)param;
    if (hal_gpio_set_level(SPEAKER_AMP_PIN, GPIO_LEVEL_HIGH) != GPIO_STATUS_OK)
    {
        APP_PRINT_ERROR0("media: amplifier enable failed");
    }
    amp_context = context;
    if (app_start_timer(&timer_index, "media_amp", timer_module, 0, 0, false, 200) != 0)
    {
        amp_timer(0, 0);
    }
}

static void amp_digital_on(T_AUDIO_PLUGIN_HANDLE handle, T_AUDIO_PLUGIN_PARAM param,
                           void *context)
{
    (void)handle;
    (void)param;
    audio_plugin_msg_send(plugin, context);
}

static void amp_off(T_AUDIO_PLUGIN_HANDLE handle, T_AUDIO_PLUGIN_PARAM param, void *context)
{
    (void)handle;
    (void)param;
    app_stop_timer(&timer_index);
    amp_context = NULL;
    (void)hal_gpio_set_level(SPEAKER_AMP_PIN, GPIO_LEVEL_LOW);
    audio_plugin_msg_send(plugin, context);
}

static void release_track(void)
{
    started = false;
    if (track != NULL)
    {
        audio_track_release(track);
        track = NULL;
    }
}

#if MEDIA_HAVE_BT

static bool sbc_format(T_AUDIO_FORMAT_INFO *format, const T_APP_BT_A2DP_CODEC_SBC *sbc)
{
    memset(format, 0, sizeof(*format));
    format->type = AUDIO_FORMAT_TYPE_SBC;
    format->frame_num = 5;
    switch (sbc->sampling_frequency)
    {
    case BT_A2DP_SBC_SAMPLING_FREQUENCY_44_1KHZ: format->attr.sbc.sample_rate = 44100; break;
    case BT_A2DP_SBC_SAMPLING_FREQUENCY_48KHZ: format->attr.sbc.sample_rate = 48000; break;
    default: return false;
    }
    switch (sbc->channel_mode)
    {
    case BT_A2DP_SBC_CHANNEL_MODE_MONO:
        format->attr.sbc.chann_mode = AUDIO_SBC_CHANNEL_MODE_MONO;
        format->attr.sbc.chann_location = AUDIO_CHANNEL_LOCATION_MONO;
        break;
    case BT_A2DP_SBC_CHANNEL_MODE_DUAL_CHANNEL:
        format->attr.sbc.chann_mode = AUDIO_SBC_CHANNEL_MODE_DUAL;
        break;
    case BT_A2DP_SBC_CHANNEL_MODE_STEREO:
        format->attr.sbc.chann_mode = AUDIO_SBC_CHANNEL_MODE_STEREO;
        break;
    case BT_A2DP_SBC_CHANNEL_MODE_JOINT_STEREO:
        format->attr.sbc.chann_mode = AUDIO_SBC_CHANNEL_MODE_JOINT_STEREO;
        break;
    default: return false;
    }
    if (format->attr.sbc.chann_location != AUDIO_CHANNEL_LOCATION_MONO)
    {
        format->attr.sbc.chann_location = AUDIO_CHANNEL_LOCATION_FL | AUDIO_CHANNEL_LOCATION_FR;
    }
    switch (sbc->block_length)
    {
    case BT_A2DP_SBC_BLOCK_LENGTH_4: format->attr.sbc.block_length = 4; break;
    case BT_A2DP_SBC_BLOCK_LENGTH_8: format->attr.sbc.block_length = 8; break;
    case BT_A2DP_SBC_BLOCK_LENGTH_12: format->attr.sbc.block_length = 12; break;
    case BT_A2DP_SBC_BLOCK_LENGTH_16: format->attr.sbc.block_length = 16; break;
    default: return false;
    }
    switch (sbc->subbands)
    {
    case BT_A2DP_SBC_SUBBANDS_4: format->attr.sbc.subband_num = 4; break;
    case BT_A2DP_SBC_SUBBANDS_8: format->attr.sbc.subband_num = 8; break;
    default: return false;
    }
    format->attr.sbc.allocation_method =
        sbc->allocation_method == BT_A2DP_SBC_ALLOCATION_METHOD_SNR ? 1 : 0;
    return true;
}

static bool on_sink_start(uint8_t *addr, T_APP_BT_A2DP_CODEC_SBC *codec)
{
    (void)addr;
    if (!audio_ready)
    {
        return false;
    }

    T_AUDIO_FORMAT_INFO format;
    release_track();
    if (!sbc_format(&format, codec))
    {
        APP_PRINT_ERROR0("media: unsupported SBC configuration");
        return false;
    }

    track = audio_track_create(AUDIO_STREAM_TYPE_PLAYBACK, AUDIO_STREAM_MODE_NORMAL,
                               AUDIO_STREAM_USAGE_LOCAL, format, volume, 0,
                               AUDIO_DEVICE_OUT_SPK, NULL, NULL);
    if (track == NULL)
    {
        APP_PRINT_ERROR0("media: playback track create failed");
        return false;
    }
    (void)audio_track_latency_set(track, MEDIA_LATENCY_MS, true);

    if (format.attr.sbc.chann_location != AUDIO_CHANNEL_LOCATION_MONO)
    {
        T_AUDIO_ROUTE_PATH path = audio_route_path_take(AUDIO_CATEGORY_AUDIO,
                                                        AUDIO_DEVICE_OUT_SPK);
        for (uint8_t i = 0; path.entry != NULL && i < path.entry_num; ++i)
        {
            if (path.entry[i].endpoint_type == AUDIO_ROUTE_ENDPOINT_SPK &&
                path.entry[i].io_type == AUDIO_ROUTE_IO_AUDIO_PRIMARY_OUT &&
                __builtin_popcount(path.entry[i].gateway_attr.channs) == 1)
            {
                uint32_t mix = AUDIO_CHANNEL_LOCATION_FL | AUDIO_CHANNEL_LOCATION_FR;
                (void)audio_track_channel_out_set(track, 1, &mix);
                break;
            }
        }
        audio_route_path_give(&path);
    }

    packets = 0;
    dropped = 0;
    if (!audio_track_start(track))
    {
        release_track();
        return false;
    }
    uint32_t sample_rate = format.attr.sbc.sample_rate;
    APP_PRINT_INFO1("media: SBC %d Hz playback started", sample_rate);
    return true;
}

static void on_stop(uint8_t *addr)
{
    (void)addr;
    APP_PRINT_INFO2("media: stopped, packets=%d, dropped=%d", packets, dropped);
    release_track();
}

static void on_packet(uint8_t *addr, uint32_t clock, uint16_t seq, uint8_t frames,
                      uint8_t *data, uint16_t len)
{
    (void)addr;
    if (track != NULL)
    {
        uint16_t written = 0;
        bool ok = audio_track_write(track, clock, seq, AUDIO_STREAM_STATUS_CORRECT,
                                    frames, data, len, &written);
        if (!ok || written != len)
        {
            dropped++;
        }
    }
    else
    {
        dropped++;
    }
    if (++packets % 500u == 0u)
    {
        APP_PRINT_INFO2("media: packets=%d, dropped=%d", packets, dropped);
    }
}

#endif /* MEDIA_HAVE_BT */

static void on_audio(T_AUDIO_EVENT event, void *buf, uint16_t len)
{
    T_AUDIO_EVENT_PARAM *param = buf;
    if (param == NULL)
    {
        return;
    }
    for (size_t i = 0; i < MEDIA_AUDIO_SUBS_MAX; ++i)
    {
        if (s_audio_subs[i] != NULL)
        {
            s_audio_subs[i]((uint32_t)event, param, len);
        }
    }
    if (event == AUDIO_EVENT_VOICE_PROMPT_STARTED &&
        len >= sizeof(T_AUDIO_EVENT_PARAM_VOICE_PROMPT_STARTED))
    {
        APP_PRINT_INFO1("media: VP started index=%u",
                        (unsigned)param->voice_prompt_started.index);
    }
    else if (event == AUDIO_EVENT_VOICE_PROMPT_STOPPED &&
             len >= sizeof(T_AUDIO_EVENT_PARAM_VOICE_PROMPT_STOPPED))
    {
        APP_PRINT_INFO1("media: VP stopped index=%u",
                        (unsigned)param->voice_prompt_stopped.index);
    }
    if (event == AUDIO_EVENT_TRACK_STATE_CHANGED &&
        len >= sizeof(T_AUDIO_EVENT_PARAM_TRACK_STATE_CHANGED) &&
        param->track_state_changed.handle == track)
    {
        T_AUDIO_TRACK_STATE state = param->track_state_changed.state;
        started = state == AUDIO_TRACK_STATE_STARTED ||
                  state == AUDIO_TRACK_STATE_RESTARTED;
        APP_PRINT_INFO2("media: track state=%d, cause=%d", state,
                        param->track_state_changed.cause);
    }
    else if (event == AUDIO_EVENT_TRACK_ERROR_REPORT &&
             len >= sizeof(T_AUDIO_EVENT_PARAM_TRACK_ERROR_REPORT) &&
             param->track_error_report.handle == track)
    {
        started = false;
        APP_PRINT_ERROR0("media: playback track error");
    }
}

static const int16_t media_dac_gain_table[16] =
{
    (int16_t)0xc000, (int16_t)0xeb00, (int16_t)0xec80, (int16_t)0xee00,
    (int16_t)0xef80, (int16_t)0xf100, (int16_t)0xf280, (int16_t)0xf400,
    (int16_t)0xf580, (int16_t)0xf700, (int16_t)0xf880, (int16_t)0xfa00,
    (int16_t)0xfb80, (int16_t)0xfd00, (int16_t)0xfe80, (int16_t)0x0000
};

static bool media_dac_gain_get(T_AUDIO_CATEGORY category, uint32_t level,
                               T_AUDIO_ROUTE_DAC_GAIN *gain)
{
    if ((category != AUDIO_CATEGORY_AUDIO &&
         category != AUDIO_CATEGORY_TONE &&
         category != AUDIO_CATEGORY_VP) || gain == NULL)
    {
        return false;
    }
    if (level > 15u)
    {
        level = 15u;
    }
    gain->left_gain = media_dac_gain_table[level];
    gain->right_gain = media_dac_gain_table[level];
    return true;
}

#if MEDIA_HAVE_BT

static void on_volume(uint8_t *addr, uint8_t level)
{
    (void)addr;
    uint8_t next = (uint8_t)(((unsigned)level * 15u + 63u) / 127u);
    if (next == volume)
    {
        return;
    }
    volume = next;
    (void)audio_volume_out_set(AUDIO_STREAM_TYPE_PLAYBACK, volume);
    if (track != NULL)
    {
        (void)audio_track_volume_out_set(track, volume);
    }
    APP_PRINT_INFO2("media: speaker volume %d/15 (avrcp %d)", volume, level);
}

#endif /* MEDIA_HAVE_BT */

void app_media_audio_ready(void)
{
    static const T_AUDIO_PLUGIN_POLICY policies[] = {
        { AUDIO_CATEGORY_AUDIO, AUDIO_PLUGIN_OCCASION_ANALOG_DOMAIN_ON, amp_on },
        { AUDIO_CATEGORY_AUDIO, AUDIO_PLUGIN_OCCASION_DIGITAL_DOMAIN_ON, amp_digital_on },
        { AUDIO_CATEGORY_AUDIO, AUDIO_PLUGIN_OCCASION_DIGITAL_DOMAIN_OFF, amp_off },
        { AUDIO_CATEGORY_VOICE, AUDIO_PLUGIN_OCCASION_ANALOG_DOMAIN_ON, amp_on },
        { AUDIO_CATEGORY_VOICE, AUDIO_PLUGIN_OCCASION_DIGITAL_DOMAIN_ON, amp_digital_on },
        { AUDIO_CATEGORY_VOICE, AUDIO_PLUGIN_OCCASION_DIGITAL_DOMAIN_OFF, amp_off },
        { AUDIO_CATEGORY_TONE, AUDIO_PLUGIN_OCCASION_ANALOG_DOMAIN_ON, amp_on },
        { AUDIO_CATEGORY_TONE, AUDIO_PLUGIN_OCCASION_DIGITAL_DOMAIN_ON, amp_digital_on },
        { AUDIO_CATEGORY_TONE, AUDIO_PLUGIN_OCCASION_DIGITAL_DOMAIN_OFF, amp_off },
        { AUDIO_CATEGORY_VP, AUDIO_PLUGIN_OCCASION_ANALOG_DOMAIN_ON, amp_on },
        { AUDIO_CATEGORY_VP, AUDIO_PLUGIN_OCCASION_DIGITAL_DOMAIN_ON, amp_digital_on },
        { AUDIO_CATEGORY_VP, AUDIO_PLUGIN_OCCASION_DIGITAL_DOMAIN_OFF, amp_off },
    };

    if (app_timer_reg_cb(amp_timer, &timer_module) != 0)
    {
        APP_PRINT_ERROR0("media: amplifier timer unavailable");
        return;
    }
    plugin = audio_plugin_create(policies, sizeof(policies) / sizeof(policies[0]));
    if (plugin == NULL || !audio_mgr_cback_register(on_audio))
    {
        APP_PRINT_ERROR0("media: audio plugin/callback init failed");
        return;
    }
    (void)audio_route_gain_register(AUDIO_CATEGORY_AUDIO, media_dac_gain_get, NULL);
    (void)audio_route_gain_register(AUDIO_CATEGORY_TONE, media_dac_gain_get, NULL);
    (void)audio_route_gain_register(AUDIO_CATEGORY_VP, media_dac_gain_get, NULL);
    (void)audio_volume_out_max_set(AUDIO_STREAM_TYPE_PLAYBACK, 15);
    (void)audio_volume_out_min_set(AUDIO_STREAM_TYPE_PLAYBACK, 0);
    (void)audio_volume_out_set(AUDIO_STREAM_TYPE_PLAYBACK, volume);
    audio_ready = true;
    APP_PRINT_INFO1("media: audio ready, volume %d/15", volume);
}

bool app_media_speaker_free(void)
{
    return audio_ready && track == NULL && !s_record_active;
}

bool app_media_voice_prompt_play(uint8_t index, uint8_t language, bool relay)
{
    if (!audio_ready)
    {
        return false;
    }
    if (language >= (uint8_t)VOICE_PROMPT_LANGUAGE_INVALID)
    {
        language = VOICE_PROMPT_LANGUAGE_ENGLISH;
    }
    T_VOICE_PROMPT_LANGUAGE_ID language_id = (T_VOICE_PROMPT_LANGUAGE_ID)language;
    (void)voice_prompt_mode_set(VOICE_PROMPT_MODE_AUDIBLE);
    (void)voice_prompt_language_set(language_id);
    uint8_t vp_max = voice_prompt_volume_max_get();
    uint8_t vp_min = voice_prompt_volume_min_get();
    uint8_t vp_volume = vp_max > vp_min ? (uint8_t)(vp_min + (vp_max - vp_min) / 2u) : vp_max;
    (void)voice_prompt_volume_set(vp_volume);
    bool ok = voice_prompt_play(index, language_id, relay);
    APP_PRINT_INFO5("media: VP request index=%u lang=%u volume=%u/%u result=%d",
                    (unsigned)index, (unsigned)language, (unsigned)vp_volume,
                    (unsigned)vp_max, (int)ok);
    return ok;
}

#if MEDIA_HAVE_BT

app_media_state_t app_media_state(void)
{
    app_bt_media_snapshot_t snapshot;
    app_bt_media_snapshot(&snapshot);
    if (!snapshot.connected)
    {
        return APP_MEDIA_STATE_IDLE;
    }
    return snapshot.playing ? APP_MEDIA_STATE_PLAYING : APP_MEDIA_STATE_PAUSED;
}

bool app_media_connected(void)
{
    app_bt_media_snapshot_t snapshot;
    app_bt_media_snapshot(&snapshot);
    return snapshot.connected;
}

bool app_media_track_active(void)
{
    return track != NULL;
}

int app_media_play(void)
{
    if (app_media_state() == APP_MEDIA_STATE_PLAYING)
    {
        return 0;
    }
    return app_bt_media_send(APP_BT_MEDIA_TOGGLE) ? 0 : -1;
}

int app_media_pause(void)
{
    if (app_media_state() != APP_MEDIA_STATE_PLAYING)
    {
        return 0;
    }
    return app_bt_media_send(APP_BT_MEDIA_TOGGLE) ? 0 : -1;
}

int app_media_next(void) { return app_bt_media_send(APP_BT_MEDIA_NEXT) ? 0 : -1; }
int app_media_prev(void) { return app_bt_media_send(APP_BT_MEDIA_PREVIOUS) ? 0 : -1; }

int app_media_volume_set(uint8_t percent)
{
    return app_bt_media_set_volume(percent) ? 0 : -1;
}

uint8_t app_media_volume_get(void)
{
    return (uint8_t)(((unsigned)volume * 100u + 7u) / 15u);
}

const char *app_media_track_title(void)
{
    static char title[APP_BT_MEDIA_NAME_MAX];
    app_bt_media_snapshot_t snapshot;
    app_bt_media_snapshot(&snapshot);
    memcpy(title, snapshot.title, sizeof(title));
    title[sizeof(title) - 1u] = '\0';
    return title;
}

const char *app_media_track_artist(void)
{
    static char artist[APP_BT_MEDIA_NAME_MAX];
    app_bt_media_snapshot_t snapshot;
    app_bt_media_snapshot(&snapshot);
    memcpy(artist, snapshot.artist, sizeof(artist));
    artist[sizeof(artist) - 1u] = '\0';
    return artist;
}

#else /* !MEDIA_HAVE_BT */

app_media_state_t app_media_state(void) { return APP_MEDIA_STATE_IDLE; }
bool app_media_connected(void) { return false; }
int app_media_play(void) { return -1; }
int app_media_pause(void) { return -1; }
int app_media_next(void) { return -1; }
int app_media_prev(void) { return -1; }
int app_media_volume_set(uint8_t percent) { (void)percent; return -1; }
uint8_t app_media_volume_get(void) { return 0u; }
bool app_media_track_active(void) { return false; }
const char *app_media_track_title(void) { return ""; }
const char *app_media_track_artist(void) { return ""; }

#endif /* MEDIA_HAVE_BT */

static void on_audio_ready(app_event_id_t id, const void *payload,
                           size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;
    app_media_audio_ready();
}

static void on_record_state(app_event_id_t id, const void *payload,
                            size_t len, void *user)
{
    (void)payload;
    (void)len;
    (void)user;
    s_record_active = (id == EVT_RECORD_STARTED);
}

static int media_init(void)
{
    if (app_event_subscribe(EVT_AUDIO_READY, on_audio_ready, NULL) != 0)
    {
        APP_PRINT_ERROR0("media: EVT_AUDIO_READY subscribe failed");
        return -1;
    }
    if (app_event_subscribe(EVT_RECORD_STARTED, on_record_state, NULL) != 0 ||
        app_event_subscribe(EVT_RECORD_STOPPED, on_record_state, NULL) != 0)
    {
        APP_PRINT_ERROR0("media: record state subscribe failed");
        return -1;
    }
    if (app_event_subscribe(EVT_VOICE_PROMPT_REQ, on_voice_prompt_request, NULL) != 0)
    {
        APP_PRINT_ERROR0("media: EVT_VOICE_PROMPT_REQ subscribe failed");
        return -1;
    }
    if (hal_gpio_init_pin(SPEAKER_AMP_PIN, GPIO_TYPE_AUTO, GPIO_DIR_OUTPUT,
                          GPIO_PULL_NONE) != GPIO_STATUS_OK ||
        hal_gpio_set_level(SPEAKER_AMP_PIN, GPIO_LEVEL_LOW) != GPIO_STATUS_OK)
    {
        APP_PRINT_ERROR0("media: speaker amplifier GPIO init failed");
        return -1;
    }
#if MEDIA_HAVE_BT
    app_bt_a2dp_set_sink_start_cb(on_sink_start);
    app_bt_a2dp_set_stream_stop_cb(on_stop);
    app_bt_a2dp_set_packet_cb(on_packet);
    app_bt_avrcp_set_volume_cb(on_volume);
#endif
    return 0;
}

const app_module_t app_media_module =
{
    .name = "media",
    .init = media_init,
};
