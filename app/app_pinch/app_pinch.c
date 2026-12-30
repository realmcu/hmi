/* Double-pinch detection worker (IMU + PPG).
 *
 * Model: apple_cnn_lite in USER_DATA2, input int8 [1, 100, 7] with channels
 *   [0] PPG_mean, [1..3] AccX/Y/Z, [4..6] GyroX/Y/Z
 * trained on OpenWatch at 100 Hz / 1 s windows, per-channel z-score with the
 * training mean/std (pinch-double-pinch-v2-apple-lite run_manifest), clipped
 * to +-10, quantized int8 (scale 0.076588, zero point -2).
 *
 * Pipeline (same as pinch-train stream_eval):
 *   - 100 Hz sample grid derived from the 104 Hz LSM6DSO FIFO pairs (ZOH);
 *   - PPG from VC930x (25 Hz, zero-order held on the 100 Hz grid);
 *   - 100-sample window evaluated every 25 new samples (0.25 s);
 *   - event FSM: a single window with prob >= 0.95 fires, 1 s refractory.
 *     There is no debounce, so false triggers are limited only by the
 *     threshold; raise PINCH_MIN_CONSEC to trade recall for precision.
 *
 * Unit conversion (device -> OpenWatch raw units):
 *   accel 512 LSB/g -> ~4096 LSB/g : x8
 *   gyro  8.75 mdps/LSB -> 0.01 dps/LSB : x0.875
 *   PPG: the sensor scale is not comparable with OpenWatch raw counts; the
 *   training z-score of the PPG channel is ~0 +- 0.05 inside a window, so the
 *   window is normalised to that distribution (window mean/std) instead of
 *   relying on the absolute scale.
 */
#include "app_pinch.h"
#include "pinch_predictor.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"
#include "health_hrm.h"
#include "honey_log_stream.h"

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <os_sched.h>
#include <os_mem.h>
#include <os_sync.h>
#include <os_task.h>

#include <trace.h>
#include <rtl876x_wdg.h>
#include "otp.h"

APP_LOG_MODULE_REGISTER(app_pinch);

volatile unsigned int g_pinch_probe_rc;
volatile unsigned int g_pinch_arena_used;

#define PINCH_CHANNELS      7u
#define PINCH_WIN           100u
#define PINCH_STRIDE        25u
#define PINCH_TICK_MS       10u     /* 100 Hz grid */

#define PINCH_THRESHOLD     0.95f
#define PINCH_MIN_CONSEC    1u
#define PINCH_REFRACTORY_MS 1000u

#define PINCH_CLIP_Z        10.0f
#define PINCH_IN_SCALE      0.07658794522285461f
#define PINCH_IN_ZP         (-2)
#define PINCH_OUT_SCALE     0.00390625f
#define PINCH_OUT_ZP        (-128)

/* device -> OpenWatch training units.
 * The LSM6DSO axes on this band point opposite to the OpenWatch watch axes
 * (resting gravity reads about -1 g on Z here, +0.8 g on Z in OpenWatch), so
 * all three axes are negated as well: -8.0 = -1 * (4096/512),
 * -0.875 = -1 * (0.01 dps / 8.75 mdps). */
#define PINCH_ACCEL_SCALE   (-8.0f)
#define PINCH_GYRO_SCALE    (-0.875f)
/* training z-score of the PPG channel: mean 0.01, std 0.05 within a window */
#define PINCH_PPG_Z_MEAN    0.01f
#define PINCH_PPG_Z_STD     0.05f

#define PINCH_TASK_STACK    4096u
#define PINCH_TASK_PRIO     2u
#define PINCH_INPUT_BYTES   (PINCH_WIN * PINCH_CHANNELS)

/* run_manifest.json data.normalization.mean / std */
static const float k_pinch_mean[PINCH_CHANNELS] =
{
    1627001.0f, -665.3031616210938f, -791.609375f, 3236.376708984375f,
    10.50957202911377f, 1.8554470539093018f, 1.069624423980713f,
};
static const float k_pinch_std[PINCH_CHANNELS] =
{
    3428161.5f, 1913.76220703125f, 1572.01318359375f, 1745.08251953125f,
    1422.52197265625f, 539.10791015625f, 492.3731384277344f,
};

/* 100 Hz window ring: IMU raw (accel 512 LSB/g, gyro 8.75 mdps/LSB) and the
 * latest sample of the PPG stream (VC930x sigppg raw count). */
static int16_t  s_imu_ring[PINCH_WIN][6];
static uint32_t s_ppg_ring[PINCH_WIN];
static uint8_t  s_head;
static uint16_t s_filled;
static uint8_t  s_new;
static bool     s_clock_on;
static uint32_t s_next_ms;
static uint32_t s_ppg_last;
static bool     s_ppg_seen;

static void  *s_task;
static void  *s_sem;
static bool   s_ready;

static bool     s_active;
static uint8_t  s_hits;
static uint32_t s_cooldown_until_ms;
static uint8_t  s_last_percent;
static uint32_t s_event_count;

uint8_t app_pinch_last_percent(void)
{
    return s_last_percent;
}

uint32_t app_pinch_event_count(void)
{
    return s_event_count;
}

void app_pinch_feed_ppg(uint32_t ppg_raw, uint32_t sample_ms)
{
    (void)sample_ms;
    const uint32_t key = os_lock();
    s_ppg_last = ppg_raw;
    s_ppg_seen = true;
    os_unlock(key);
}

void app_pinch_feed_imu(const int16_t accel[3], const int16_t gyro[3],
                        uint32_t sample_ms)
{
    if (accel == NULL || gyro == NULL)
    {
        return;
    }

    bool wake = false;
    const uint32_t key = os_lock();

    if (!s_clock_on)
    {
        s_next_ms = sample_ms;
        s_clock_on = true;
    }
    /* resync after a stall (suspend, FIFO overrun, ...) */
    if ((int32_t)(sample_ms - s_next_ms) > (int32_t)(20u * PINCH_TICK_MS))
    {
        s_next_ms = sample_ms;
    }

    while ((int32_t)(sample_ms - s_next_ms) >= 0)
    {
        s_imu_ring[s_head][0] = accel[0];
        s_imu_ring[s_head][1] = accel[1];
        s_imu_ring[s_head][2] = accel[2];
        s_imu_ring[s_head][3] = gyro[0];
        s_imu_ring[s_head][4] = gyro[1];
        s_imu_ring[s_head][5] = gyro[2];
        s_ppg_ring[s_head] = s_ppg_seen ? s_ppg_last : 0u;
        s_head = (uint8_t)((s_head + 1u) % PINCH_WIN);
        if (s_filled < PINCH_WIN)
        {
            s_filled++;
        }
        if (s_new < 255u)
        {
            s_new++;
        }
        s_next_ms += PINCH_TICK_MS;
    }

    if (!s_ready && s_filled == PINCH_WIN && s_new >= PINCH_STRIDE)
    {
        s_ready = true;
        wake = true;
    }
    os_unlock(key);

    if (wake && s_sem != NULL)
    {
        (void)os_sem_give(s_sem);
    }
}

static float pinch_clip(float value)
{
    if (value > PINCH_CLIP_Z) { return PINCH_CLIP_Z; }
    if (value < -PINCH_CLIP_Z) { return -PINCH_CLIP_Z; }
    return value;
}

static int8_t pinch_quantize(float z)
{
    float q = roundf(pinch_clip(z) / PINCH_IN_SCALE) + (float)PINCH_IN_ZP;
    if (q > 127.0f) { q = 127.0f; }
    if (q < -128.0f) { q = -128.0f; }
    return (int8_t)q;
}

/* Copy the current ring window into the model input (channel order
 * PPG, AccX/Y/Z, GyroX/Y/Z). Caller must hold os_lock(). */
static void pinch_build_input_locked(int8_t *input)
{
    float ppg_sum = 0.0f;
    float ppg_sq = 0.0f;
    const uint8_t head = s_head;

    for (uint16_t i = 0u; i < PINCH_WIN; i++)
    {
        const uint32_t v = s_ppg_ring[(head + i) % PINCH_WIN];
        ppg_sum += (float)v;
    }
    const float ppg_mean = ppg_sum / (float)PINCH_WIN;
    for (uint16_t i = 0u; i < PINCH_WIN; i++)
    {
        const uint32_t v = s_ppg_ring[(head + i) % PINCH_WIN];
        const float d = (float)v - ppg_mean;
        ppg_sq += d * d;
    }
    const float ppg_std = sqrtf(ppg_sq / (float)PINCH_WIN);

    for (uint16_t i = 0u; i < PINCH_WIN; i++)
    {
        const uint16_t idx = (uint16_t)((head + i) % PINCH_WIN);
        const int16_t *im = s_imu_ring[idx];
        float z[PINCH_CHANNELS];

        z[0] = (ppg_std > 1.0f)
                   ? PINCH_PPG_Z_MEAN +
                         PINCH_PPG_Z_STD *
                             ((float)s_ppg_ring[idx] - ppg_mean) / ppg_std
                   : 0.0f;
        z[1] = ((float)im[0] * PINCH_ACCEL_SCALE - k_pinch_mean[1]) /
               k_pinch_std[1];
        z[2] = ((float)im[1] * PINCH_ACCEL_SCALE - k_pinch_mean[2]) /
               k_pinch_std[2];
        z[3] = ((float)im[2] * PINCH_ACCEL_SCALE - k_pinch_mean[3]) /
               k_pinch_std[3];
        z[4] = ((float)im[3] * PINCH_GYRO_SCALE - k_pinch_mean[4]) /
               k_pinch_std[4];
        z[5] = ((float)im[4] * PINCH_GYRO_SCALE - k_pinch_mean[5]) /
               k_pinch_std[5];
        z[6] = ((float)im[5] * PINCH_GYRO_SCALE - k_pinch_mean[6]) /
               k_pinch_std[6];

        for (uint8_t c = 0u; c < PINCH_CHANNELS; c++)
        {
            input[i * PINCH_CHANNELS + c] = pinch_quantize(z[c]);
        }
    }
}

static bool pinch_fsm(float prob, uint32_t now_ms)
{
    if ((int32_t)(now_ms - s_cooldown_until_ms) < 0)
    {
        return false;
    }
    if (!s_active)
    {
        if (prob >= PINCH_THRESHOLD)
        {
            s_active = true;
            s_hits = 1u;
        }
        else
        {
            return false;
        }
    }
    else if (prob >= PINCH_THRESHOLD)
    {
        s_hits++;
    }
    else
    {
        s_active = false;
        s_hits = 0u;
        return false;
    }

    if (s_active && s_hits >= PINCH_MIN_CONSEC)
    {
        s_active = false;
        s_hits = 0u;
        s_cooldown_until_ms = now_ms + PINCH_REFRACTORY_MS;
        s_event_count++;
        s_last_percent = (uint8_t)(prob * 100.0f + 0.5f);
        const uint8_t pct = s_last_percent;
        (void)app_event_publish(EVT_PINCH, &pct, sizeof(pct));
        DBG_DIRECT("PINCH: detected p=%u%% n=%u",
                   (unsigned)pct, (unsigned)s_event_count);
        return true;
    }
    return false;
}

/* Stream the 25 100 Hz samples that completed this window over the
 * HoneyProtocol log stream (CMD 0x0A/0x03) as text lines, 10 samples each:
 *   [D] pinch.raw: ax,ay,az,gx,gy,gz,ppg; ...
 * head_end is s_head captured when the window was snapshotted; the samples
 * are [head_end-25, head_end) and stay in the ring for ~1 s. */
static void pinch_log_raw_window(uint8_t head_end)
{
    if (!honey_log_stream_is_open())
    {
        return;
    }
    char buf[HONEY_LOG_STREAM_MAX_VALUE_LEN + 1];
    for (uint16_t base = 0u; base < PINCH_STRIDE; base += 10u)
    {
        const uint16_t count = (PINCH_STRIDE - base < 10u)
                                   ? (uint16_t)(PINCH_STRIDE - base)
                                   : 10u;
        int len = snprintf(buf, sizeof(buf), "[D] pinch.raw:");
        if (len <= 0)
        {
            return;
        }
        for (uint16_t i = 0u; i < count; i++)
        {
            const uint16_t idx = (uint16_t)(
                (head_end + PINCH_WIN - PINCH_STRIDE + base + i) % PINCH_WIN);
            const int16_t *im = s_imu_ring[idx];
            const int w = snprintf(buf + len, sizeof(buf) - (size_t)len,
                                   " %d,%d,%d,%d,%d,%d,%u;",
                                   (int)im[0], (int)im[1], (int)im[2],
                                   (int)im[3], (int)im[4], (int)im[5],
                                   (unsigned)s_ppg_ring[idx]);
            if (w > 0 && (size_t)(len + w) < sizeof(buf))
            {
                len += w;
            }
        }
        if ((size_t)len < sizeof(buf) - 1u)
        {
            buf[len++] = '\n';
        }
        if (!honey_log_stream_write((const uint8_t *)buf, (size_t)len))
        {
            return;
        }
    }
}

static void pinch_task(void *context)
{
    (void)context;
    int8_t input[PINCH_INPUT_BYTES];

    for (;;)
    {
        (void)os_sem_take(s_sem, 0xFFFFFFFFu);

        const uint32_t key = os_lock();
        s_ready = false;
        s_new = (s_new >= PINCH_STRIDE) ? (uint8_t)(s_new - PINCH_STRIDE) : 0u;
        pinch_build_input_locked(input);
        const uint8_t head_at_eval = s_head;
        os_unlock(key);

        const uint32_t t0 = (uint32_t)os_sys_time_get();
        const int rc = pinch_predictor_run(input);
        const uint32_t run_ms = (uint32_t)os_sys_time_get() - t0;
        if (rc != 0)
        {
            DBG_DIRECT("PINCH: invoke rc=%d", rc);
            continue;
        }

        const int8_t raw = pinch_predictor_output();
        const float prob =
            ((float)raw - (float)PINCH_OUT_ZP) * PINCH_OUT_SCALE;
        const uint8_t pct = (uint8_t)(prob * 100.0f + 0.5f);
        DBG_DIRECT("PINCH: score=%u%% ppg=%u t=%ums",
                   (unsigned)pct, (unsigned)s_ppg_last,
                   (unsigned)run_ms);
        const bool fired = pinch_fsm(prob, (uint32_t)os_sys_time_get());
        if (honey_log_stream_is_open())
        {
            char line[64];
            const int n = snprintf(line, sizeof(line),
                                   "[I] pinch: score=%u%% ev=%u t=%ums\n",
                                   (unsigned)pct,
                                   (unsigned)(fired ? 1u : 0u),
                                   (unsigned)run_ms);
            if (n > 0)
            {
                (void)honey_log_stream_write(
                    (const uint8_t *)line,
                    (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1u);
            }
        }
        pinch_log_raw_window(head_at_eval);

        static uint8_t heap_tick;
        if ((++heap_tick % 4u) == 0u)
        {
            DBG_DIRECT("HEAP free=%u", (unsigned)os_mem_peek(RAM_TYPE_DATA_ON));
        }
    }
}

static int app_pinch_init(void)
{
    DBG_DIRECT("BOOT rst=%d wdg_en=%d wdg_rst=%d div=%d cnt=%d mode=%d hf=%d",
               (int)reset_reason_get(),
               (int)OTP->wdgEnableInRom, (int)OTP->wdgResetInRom,
               (int)OTP->wdgConfigDivfactor, (int)OTP->wdgConfigCntLimit,
               (int)OTP->wdgMode, (int)OTP->resetWhenHardFault);
    DBG_DIRECT("PINCH: model probe start");
    g_pinch_probe_rc = (unsigned int)pinch_predictor_probe();
    g_pinch_arena_used = (unsigned int)pinch_predictor_arena_used();
    DBG_DIRECT("PINCH: probe rc=%d arena=%d",
               (int)g_pinch_probe_rc, (int)g_pinch_arena_used);
    if (g_pinch_probe_rc != 0u)
    {
        return 0;
    }

    if (!os_sem_create(&s_sem, 0, 1))
    {
        APP_LOGE("pinch semaphore create failed");
        return 0;
    }
    if (!os_task_create(&s_task, "pinch", pinch_task, NULL,
                        PINCH_TASK_STACK, PINCH_TASK_PRIO))
    {
        APP_LOGE("pinch task create failed");
        return 0;
    }

    /* Debug data goes out as HoneyProtocol log stream frames (0x0A/0x03). */
    (void)honey_log_stream_open();

    /* Pinch inference needs a continuous PPG stream; keep the VC930x
     * running instead of the 60 s / 5 min HR spot schedule. */
    health_hrm_set_continuous(true);

    return 0;
}

const app_module_t app_pinch_module =
{
    .name = "pinch",
    .init = app_pinch_init,
};

APP_MODULE_REGISTER(app_pinch_module, 140);
