/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: LicenseRef-Realtek-5-Clause
 */

/*
 * Always-on "hi realtek" wake word from the AIModel Tool static-AOT package.
 *
 * The audio manager delivers 16 kHz mono PCM on a RECORD track. Frames are
 * re-blocked to the frontend's 10 ms tick, passed to a worker thread (the
 * mel frontend and inference must not run on the audio callback), and every
 * 3 ticks (30 ms) invoke the model. A hit publishes EVT_KWS_WAKE.
 *
 * The tensor arena is a fixed 21,744 B plan from the AOT package. It lives in
 * the PSRAM block reserved by the board overlay (psram1_kws) to keep the
 * on-chip RAM free for the audio/UI stacks.
 */

#include "app_kws.h"

#include <string.h>

#include <os_msg.h>
#include <os_sync.h>
#include <os_task.h>

#include "app_event.h"
#include "app_event_defs.h"
#include "app_kws_flags.h"
#include "audio.h"
#include "audio_track.h"
#include "aimodel.h"
#include "aimodel_config.h"
#include "kws_frontend.h"
#include "trace.h"

#ifndef APP_KWS_USE_SAMPLE_PCM
#define APP_KWS_USE_SAMPLE_PCM 0
#endif

/* Temporary bring-up switch: 0 disables the wake-word task and all KWS
 * bring-up (event subscriptions, audio callback, model arena). */
#ifndef APP_KWS_ENABLE
#define APP_KWS_ENABLE 0
#endif

/* OSIF priority: larger value = more urgent. 0 maps to Zephyr priority 6,
 * the lowest OSIF priority, so inference never preempts audio/app tasks. */
#define KWS_TASK_PRIORITY        0
#define KWS_TASK_STACK_SIZE      (20 * 1024)

#define KWS_FRAMES_PER_STEP      3
#define KWS_INPUT_BYTES          (KWS_FRAMES_PER_STEP * KWS_NUM_CHANNELS)
#define KWS_SAMPLES_PER_STEP     (KWS_FRAMES_PER_STEP * KWS_SAMPLES_PER_TICK)

/* The codec delivers 15 ms (240 sample) PCM frames, three per 30 ms step. */
#define KWS_TRACK_FRAME_SAMPLES  240
#define KWS_READ_BYTES           (KWS_SAMPLES_PER_STEP * sizeof(int16_t))
#define KWS_QUEUE_DEPTH          4

#define KWS_FRONTEND_OUTPUT_SCALE 0.0390625f
#define KWS_WAKE_COOLDOWN_MS     2000u

/* The board linker script places PSRAM0_KWS in the PSRAM block reserved for
 * the KWS arena (board overlay psram0_kws). */
#define KWS_PSRAM_SECTION __attribute__((section("PSRAM0_KWS")))

static uint8_t s_model_context[256] KWS_PSRAM_SECTION
    __attribute__((aligned(AIMODEL_ARENA_ALIGNMENT)));
static uint8_t s_tensor_arena[AIMODEL_REQUIRED_ARENA_BYTES] KWS_PSRAM_SECTION
    __attribute__((aligned(AIMODEL_ARENA_ALIGNMENT)));

static T_AUDIO_TRACK_HANDLE s_track;
static void *s_task;
static void *s_lock;
static void *s_pcm_q;
static bool s_inited;
static bool s_audio_ready;
static bool s_active;
static bool s_engine_ready;
static volatile bool s_phone_active;
static bool s_record_active;

static uint8_t s_read_buf[KWS_READ_BYTES];
static int16_t s_stage[KWS_SAMPLES_PER_TICK];
static uint16_t s_stage_len;

static KwsFrontendState s_fe;
static aimodel_context_t *s_aimodel;
static aimodel_tensor_t s_model_input;
static aimodel_tensor_t s_model_output;
static int8_t s_features[KWS_INPUT_BYTES];
static uint8_t s_frame_in_step;
static uint8_t s_consecutive_hits;
static uint32_t s_last_wake_ms;
static uint32_t s_step_count;

#if APP_KWS_USE_SAMPLE_PCM
extern const int16_t kws_sample_pcm[];
extern const unsigned int kws_sample_pcm_len;
static uint32_t s_sample_offset;
#endif

static inline int8_t quantize_feature(uint16_t value)
{
    const float transformed = ((float)value * KWS_FRONTEND_OUTPUT_SCALE) /
                              s_model_input.scale;
    const int32_t rounded = transformed >= 0.0f
        ? (int32_t)(transformed + 0.5f)
        : (int32_t)(transformed - 0.5f);
    int32_t q = rounded + s_model_input.zero_point;
    if (q < -128) { q = -128; }
    if (q > 127) { q = 127; }
    return (int8_t)q;
}

static bool tensor_has_shape(const aimodel_tensor_t *tensor,
                             int32_t dim0, int32_t dim1, int32_t dim2)
{
    return tensor->rank == 3U && tensor->dims[0] == dim0 &&
           tensor->dims[1] == dim1 && tensor->dims[2] == dim2;
}

static int kws_engine_init(void)
{
    const size_t context_bytes = aimodel_context_size();
    const size_t arena_bytes = aimodel_required_arena_size();
    const size_t arena_alignment = aimodel_required_arena_alignment();

    if (context_bytes > sizeof(s_model_context) ||
        arena_bytes > sizeof(s_tensor_arena) ||
        arena_alignment > AIMODEL_ARENA_ALIGNMENT)
    {
        APP_PRINT_ERROR2("kws: ctx bytes %u/%u",
                         (unsigned)context_bytes, (unsigned)sizeof(s_model_context));
        APP_PRINT_ERROR2("kws: arena bytes %u/%u",
                         (unsigned)arena_bytes, (unsigned)sizeof(s_tensor_arena));
        APP_PRINT_ERROR1("kws: arena alignment %u", (unsigned)arena_alignment);
        return -1;
    }

    const aimodel_config_t config = {s_tensor_arena, sizeof(s_tensor_arena)};
    const aimodel_status_t status = aimodel_init(s_model_context,
                                                 sizeof(s_model_context),
                                                 &config, &s_aimodel);
    if (status != AIMODEL_OK)
    {
        APP_PRINT_ERROR2("kws: aimodel_init %s (%d)",
                         TRACE_STRING(aimodel_status_string(status)), (int)status);
        return -2;
    }

    if (aimodel_input_count(s_aimodel) != 1U || aimodel_output_count(s_aimodel) != 1U ||
        aimodel_get_input(s_aimodel, 0U, &s_model_input) != AIMODEL_OK ||
        aimodel_get_output(s_aimodel, 0U, &s_model_output) != AIMODEL_OK)
    {
        APP_PRINT_ERROR0("kws: model I/O discovery failed");
        return -3;
    }

    if (s_model_input.dtype != AIMODEL_DTYPE_INT8 ||
        s_model_input.bytes != KWS_INPUT_BYTES ||
        !tensor_has_shape(&s_model_input, 1, KWS_FRAMES_PER_STEP, KWS_NUM_CHANNELS) ||
        s_model_input.scale <= 0.0f ||
        s_model_output.dtype != AIMODEL_DTYPE_UINT8 ||
        s_model_output.bytes != 1U || s_model_output.scale <= 0.0f)
    {
        APP_PRINT_ERROR3("kws: tensor mismatch in=%d out=%d in_bytes=%u",
                         (int)s_model_input.dtype, (int)s_model_output.dtype,
                         (unsigned)s_model_input.bytes);
        return -4;
    }

    APP_PRINT_INFO3("kws: arena=%u used=%u vars=%d",
                    (unsigned)arena_bytes,
                    (unsigned)aimodel_arena_used_bytes(s_aimodel),
                    aimodel_variable_count());
    return 0;
}

static float kws_engine_invoke(void)
{
    memcpy(s_model_input.data, s_features, KWS_INPUT_BYTES);

    const aimodel_status_t status = aimodel_invoke(s_aimodel);
    if (status != AIMODEL_OK)
    {
        APP_PRINT_ERROR1("kws: invoke failed (%d)", (int)status);
        return -1.0f;
    }

    const uint8_t quantized = *(const uint8_t *)s_model_output.data;
    return ((float)((int32_t)quantized - s_model_output.zero_point)) *
           s_model_output.scale;
}

static void kws_report(uint8_t score, uint32_t inference_us)
{
    const uint32_t now = sys_timestamp_get();
    if (now - s_last_wake_ms < KWS_WAKE_COOLDOWN_MS)
    {
        return;
    }
    s_last_wake_ms = now;

    const uint8_t event = score;
    if (app_event_publish(EVT_KWS_WAKE, &event, sizeof(event)) != 0)
    {
        APP_PRINT_WARN0("kws: wake publish failed");
    }
    APP_PRINT_INFO2("kws: *** WAKE UP *** hi_realtek %d%% inf=%dus",
                    (int)score, (int)inference_us);
}

static void kws_process_frame(const int16_t *pcm)
{
    size_t n_read = 0;
    const KwsFrontendOutput out = KwsFrontendProcess(&s_fe, pcm,
                                                     KWS_SAMPLES_PER_TICK,
                                                     &n_read);
    (void)n_read;

    for (int ch = 0; ch < KWS_NUM_CHANNELS; ++ch)
    {
        s_features[s_frame_in_step * KWS_NUM_CHANNELS + ch] = out.size > 0U
            ? quantize_feature(out.values[ch])
            : (int8_t)s_model_input.zero_point;
    }

    if (++s_frame_in_step < KWS_FRAMES_PER_STEP)
    {
        return;
    }
    s_frame_in_step = 0U;

    const uint32_t start = sys_timestamp_get_us();
    const float prob = kws_engine_invoke();
    const uint32_t elapsed_us = sys_timestamp_get_us() - start;
    if (prob < 0.0f)
    {
        return;
    }

    const int score_pct = (int)(prob * 100.0f + 0.5f);
    if ((s_step_count++ % 5U) == 0U)
    {
        APP_PRINT_INFO3("kws: prob=%d%% step=%u inf=%dus",
                        score_pct, (unsigned)s_step_count, (int)elapsed_us);
    }

    if (prob >= KWS_THRESHOLD)
    {
        if (++s_consecutive_hits >= KWS_REQUIRED_HITS)
        {
            s_consecutive_hits = 0U;
            kws_report((uint8_t)score_pct, elapsed_us);
        }
    }
    else
    {
        s_consecutive_hits = 0U;
    }
}

static void kws_thread_entry(void *param)
{
    (void)param;

    int16_t frame[KWS_SAMPLES_PER_TICK];

    for (;;)
    {
        if (!os_msg_recv(s_pcm_q, frame, 0xFFFFFFFFu))
        {
            continue;
        }

        (void)os_mutex_take(s_lock, 0xFFFFFFFFu);
        if (s_active && s_engine_ready)
        {
            kws_process_frame(frame);
        }
        (void)os_mutex_give(s_lock);
    }
}

static bool kws_track_start(void)
{
    if (s_track == NULL)
    {
        T_AUDIO_FORMAT_INFO format = {0};
        format.type = AUDIO_FORMAT_TYPE_PCM;
        format.frame_num = 1;
        format.attr.pcm.sample_rate = KWS_SAMPLE_RATE;
        format.attr.pcm.frame_length = KWS_TRACK_FRAME_SAMPLES;
        format.attr.pcm.chann_num = 1;
        format.attr.pcm.bit_width = 16;
        format.attr.pcm.chann_location = AUDIO_CHANNEL_LOCATION_MONO;

        s_track = audio_track_create(AUDIO_STREAM_TYPE_RECORD, AUDIO_STREAM_MODE_NORMAL,
                                     AUDIO_STREAM_USAGE_LOCAL, format, 0, 10,
                                     AUDIO_DEVICE_IN_MIC, NULL, NULL);
        if (s_track == NULL)
        {
            APP_PRINT_ERROR0("kws: MIC track create failed");
            return false;
        }
    }

    if (!audio_track_start(s_track))
    {
        APP_PRINT_ERROR0("kws: MIC track start failed");
        audio_track_release(s_track);
        s_track = NULL;
        return false;
    }
    return true;
}

static void kws_queue_purge(void)
{
    int16_t frame[KWS_SAMPLES_PER_TICK];

    while (s_pcm_q != NULL && os_msg_recv(s_pcm_q, frame, 0))
    {
    }
}

void app_kws_suspend(void)
{
#if !APP_KWS_ENABLE
    return;
#endif
    if (s_lock == NULL)
    {
        return;
    }

    (void)os_mutex_take(s_lock, 0xFFFFFFFFu);
    s_active = false;
    s_stage_len = 0U;
    kws_queue_purge();
    T_AUDIO_TRACK_HANDLE handle = s_track;
    (void)os_mutex_give(s_lock);

    if (handle != NULL)
    {
        /* Stop, don't release: the handle is reused on resume and stopping
         * keeps the audio manager from freeing it under the event callback. */
        (void)audio_track_stop(handle);
    }
}

void app_kws_resume(void)
{
#if !APP_KWS_ENABLE
    return;
#endif
    if (s_lock == NULL)
    {
        return;
    }

    (void)os_mutex_take(s_lock, 0xFFFFFFFFu);

    if (!s_audio_ready || !s_engine_ready || s_active || s_phone_active ||
        s_record_active)
    {
        (void)os_mutex_give(s_lock);
        return;
    }

    /* A new audio stream: drop the old mel window and reset the model's
     * streaming state (aimodel_init re-copies the persistent variables). */
    KwsFrontendReset(&s_fe);
    if (kws_engine_init() != 0)
    {
        (void)os_mutex_give(s_lock);
        return;
    }

    s_frame_in_step = 0U;
    s_consecutive_hits = 0U;
    s_step_count = 0U;
    s_stage_len = 0U;
    kws_queue_purge();
#if APP_KWS_USE_SAMPLE_PCM
    s_sample_offset = 0U;
#endif

    s_active = kws_track_start();
    if (!s_active)
    {
        APP_PRINT_WARN0("kws: MIC unavailable; wake word paused");
    }
    (void)os_mutex_give(s_lock);
}

static void kws_audio_cback(T_AUDIO_EVENT event, void *param_ptr, uint16_t len)
{
    T_AUDIO_EVENT_PARAM *param = param_ptr;
    if (param == NULL || s_track == NULL)
    {
        return;
    }

    if (event == AUDIO_EVENT_TRACK_STATE_CHANGED &&
        len >= sizeof(T_AUDIO_EVENT_PARAM_TRACK_STATE_CHANGED) &&
        param->track_state_changed.handle == s_track)
    {
        const T_AUDIO_TRACK_STATE state = param->track_state_changed.state;
        if (s_active && state == AUDIO_TRACK_STATE_STOPPED)
        {
            /* Preempted (a call or another record stream took the MIC).
             * Stay idle until the owning module hands the MIC back. */
            APP_PRINT_WARN1("kws: track stopped (state=%d)", (int)state);
            s_active = false;
        }
    }
    else if (event == AUDIO_EVENT_TRACK_DATA_IND &&
             len >= sizeof(T_AUDIO_EVENT_PARAM_TRACK_DATA_IND) &&
             param->track_data_ind.handle == s_track && s_active)
    {
        uint16_t requested = param->track_data_ind.len;
        if (requested > sizeof(s_read_buf))
        {
            requested = sizeof(s_read_buf);
        }

        uint32_t timestamp = 0;
        uint16_t seq = 0;
        uint16_t received = 0;
        uint8_t frames = 0;
        T_AUDIO_STREAM_STATUS status;
#if APP_KWS_USE_SAMPLE_PCM
        /* Drain the MIC track to keep the audio path at its normal cadence,
         * then substitute the embedded "hi_realtek" test clip. */
        uint16_t drained = 0;
        (void)audio_track_read(s_track, &timestamp, &seq, &status, &frames,
                               s_read_buf, requested, &drained);
        if (requested < sizeof(int16_t))
        {
            return;
        }
        received = requested;

        uint8_t *dst = s_read_buf;
        uint32_t remaining = requested;
        const uint32_t clip_bytes = kws_sample_pcm_len * sizeof(int16_t);
        while (remaining > 0U)
        {
            const uint32_t off = s_sample_offset * sizeof(int16_t);
            const uint32_t avail = clip_bytes - off;
            const uint32_t n = remaining < avail ? remaining : avail;
            memcpy(dst, (const uint8_t *)kws_sample_pcm + off, n);
            dst += n;
            remaining -= n;
            s_sample_offset += n / sizeof(int16_t);
            if (s_sample_offset >= kws_sample_pcm_len)
            {
                s_sample_offset = 0U;
            }
        }
#else
        if (!audio_track_read(s_track, &timestamp, &seq, &status, &frames,
                              s_read_buf, requested, &received) ||
            received < sizeof(int16_t))
        {
            return;
        }
#endif

        const int16_t *pcm = (const int16_t *)s_read_buf;
        const size_t samples = received / sizeof(int16_t);
        for (size_t i = 0; i < samples; ++i)
        {
            s_stage[s_stage_len++] = pcm[i];
            if (s_stage_len == KWS_SAMPLES_PER_TICK)
            {
                s_stage_len = 0U;
                (void)os_msg_send(s_pcm_q, s_stage, 0);
            }
        }
    }
    else if (event == AUDIO_EVENT_TRACK_ERROR_REPORT &&
             len >= sizeof(T_AUDIO_EVENT_PARAM_TRACK_ERROR_REPORT) &&
             param->track_error_report.handle == s_track)
    {
        APP_PRINT_ERROR0("kws: MIC track error");
        s_active = false;
    }
}

static void on_phone_state(app_event_id_t id, const void *payload, size_t len,
                           void *user)
{
    (void)id;
    (void)user;
    if (payload == NULL || len != sizeof(uint8_t))
    {
        return;
    }

    /* Payload values are defined in app_event_defs.h; this module needs no
     * Bluetooth header to decode them. */
    switch (*(const uint8_t *)payload)
    {
    case EVT_PHONE_STATE_INCOMING:
    case EVT_PHONE_STATE_DIALING:
    case EVT_PHONE_STATE_ACTIVE:
        s_phone_active = true;
        app_kws_suspend();
        break;
    case EVT_PHONE_STATE_IDLE:
    case EVT_PHONE_STATE_DISCONNECTED:
        s_phone_active = false;
        app_kws_resume();
        break;
    default:
        break;
    }
}

/* The audio manager preempts this track when another stream takes the MIC;
 * the recording session publishes EVT_RECORD_STARTED/STOPPED around its own
 * lifetime, which is the real ordering to follow. */
static void on_record_state(app_event_id_t id, const void *payload,
                            size_t len, void *user)
{
    (void)payload;
    (void)len;
    (void)user;

    if (id == EVT_RECORD_STARTED)
    {
        s_record_active = true;
        app_kws_suspend();
    }
    else
    {
        s_record_active = false;
        app_kws_resume();
    }
}

static void on_audio_ready(app_event_id_t id, const void *payload,
                           size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;
    app_kws_audio_ready();
}

static int app_kws_init(void)
{
#if !APP_KWS_ENABLE
    APP_PRINT_INFO0("kws: disabled (temporary)");
    return 0;
#else
    if (s_inited)
    {
        return 0;
    }

    if (!os_mutex_create(&s_lock))
    {
        APP_PRINT_ERROR0("kws: mutex create failed");
        return -1;
    }
    if (!os_msg_queue_create(&s_pcm_q, "kws_pcm", KWS_QUEUE_DEPTH,
                             KWS_SAMPLES_PER_TICK * sizeof(int16_t)))
    {
        APP_PRINT_ERROR0("kws: PCM queue create failed");
        return -1;
    }
    if (app_event_subscribe(EVT_PHONE_STATE_CHANGED, on_phone_state, NULL) != 0)
    {
        APP_PRINT_ERROR0("kws: phone event subscription failed");
        return -1;
    }
    if (app_event_subscribe(EVT_AUDIO_READY, on_audio_ready, NULL) != 0)
    {
        APP_PRINT_ERROR0("kws: audio ready subscription failed");
        return -1;
    }
    if (app_event_subscribe(EVT_RECORD_STARTED, on_record_state, NULL) != 0 ||
        app_event_subscribe(EVT_RECORD_STOPPED, on_record_state, NULL) != 0)
    {
        APP_PRINT_ERROR0("kws: record state subscription failed");
        return -1;
    }

    s_inited = true;
    APP_PRINT_INFO0("kws: module ready");
    return 0;
#endif
}

void app_kws_audio_ready(void)
{
#if !APP_KWS_ENABLE
    return;
#else
    if (!s_inited || s_audio_ready)
    {
        return;
    }

    (void)os_mutex_take(s_lock, 0xFFFFFFFFu);
    if (KwsFrontendInit(&s_fe) != 1 || kws_engine_init() != 0)
    {
        (void)os_mutex_give(s_lock);
        APP_PRINT_ERROR0("kws: engine bring-up failed");
        return;
    }
    s_engine_ready = true;
    s_audio_ready = true;
    (void)os_mutex_give(s_lock);

    if (!audio_mgr_cback_register(kws_audio_cback))
    {
        s_engine_ready = false;
        s_audio_ready = false;
        APP_PRINT_ERROR0("kws: audio callback registration failed");
        return;
    }

#if APP_KWS_USE_SAMPLE_PCM
    APP_PRINT_INFO0("kws: TEST mode: feeding embedded hi_realtek PCM");
#endif

    if (!os_task_create(&s_task, "kws", kws_thread_entry, NULL,
                        KWS_TASK_STACK_SIZE, KWS_TASK_PRIORITY))
    {
        s_engine_ready = false;
        s_audio_ready = false;
        APP_PRINT_ERROR0("kws: task create failed");
        return;
    }

    app_kws_resume();
#endif
}

const app_module_t app_kws_module =
{
    .name = "kws",
    .init = app_kws_init,
};

APP_MODULE_REGISTER(app_kws_module, 70);
