/*
 * CMD 0x17 debug command: 6-axis samples.
 *
 * Wire authority: HoneyProtocol docs/protocol/0x17-debug.rst.
 *
 * The ring buffer is fed by EVT_IMU_SAMPLE (6 x int16: accel x/y/z in
 * 512 LSB/g, gyro x/y/z in 8.75 mdps/LSB). The watch board's SC7A20-A is a
 * 3-axis accelerometer, so health_worker fills the gyro axes with zero. A GET
 * returns the latest 20 samples oldest first, encoded big-endian. STREAM start
 * keeps pushing 20 new samples per frame until STREAM stop or BLE disconnect.
 */

#include "watch_l2_cmd_debug.h"
#include "watch_l2.h"
#include "honey_protocol.h"
#include "honey_protocol_log.h"

#include "app_event.h"
#include "app_event_defs.h"

#include <os_sync.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define DEBUG_AXIS_COUNT 6u

static int16_t s_samples[WATCH_L2_DEBUG_SAMPLES][DEBUG_AXIS_COUNT];
static uint8_t s_head;
static uint8_t s_count;

/* Streaming state. EVT_IMU_SAMPLE runs on app_task and fills s_batch; the
 * frame goes out once 20 new samples are accumulated, so consecutive
 * frames stay contiguous and no sample is dropped. */
static int16_t s_batch[WATCH_L2_DEBUG_SAMPLES][DEBUG_AXIS_COUNT];
static uint8_t s_batch_count;
static bool s_streaming;

static void put_be16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static bool send_samples(
    const int16_t samples[WATCH_L2_DEBUG_SAMPLES][DEBUG_AXIS_COUNT])
{
    uint8_t buf[2u + 3u + WATCH_L2_DEBUG_VALUE_LEN];
    uint16_t pos = 0u;

    buf[pos++] = WATCH_L2_CMD_DEBUG;
    buf[pos++] = 0x00u;
    buf[pos++] = WATCH_L2_DEBUG_RETURN_6AXIS;
    put_be16(&buf[pos], WATCH_L2_DEBUG_VALUE_LEN);
    pos += 2u;

    for (uint8_t i = 0u; i < WATCH_L2_DEBUG_SAMPLES; i++)
    {
        for (uint8_t axis = 0u; axis < DEBUG_AXIS_COUNT; axis++)
        {
            put_be16(&buf[pos], (uint16_t)samples[i][axis]);
            pos += 2u;
        }
    }

    if (!honey_protocol_send_with_ack(buf, pos))
    {
        HONEY_PROTOCOL_LOG("L2 DEBUG: 6-axis response send failed");
        return false;
    }
    return true;
}

/* Caller must hold os_lock(); copies the 20-sample ring window oldest first. */
static bool copy_window_locked(
    int16_t window[WATCH_L2_DEBUG_SAMPLES][DEBUG_AXIS_COUNT])
{
    if (s_count != WATCH_L2_DEBUG_SAMPLES)
    {
        return false;
    }
    for (uint8_t i = 0u; i < WATCH_L2_DEBUG_SAMPLES; i++)
    {
        const uint8_t idx =
            (uint8_t)((s_head + i) % WATCH_L2_DEBUG_SAMPLES);
        memcpy(window[i], s_samples[idx], sizeof(window[i]));
    }
    return true;
}

static void send_window(void)
{
    int16_t window[WATCH_L2_DEBUG_SAMPLES][DEBUG_AXIS_COUNT];

    const uint32_t lock = os_lock();
    const bool full = copy_window_locked(window);
    const uint8_t count = s_count;
    os_unlock(lock);

    if (!full)
    {
        HONEY_PROTOCOL_LOG("L2 DEBUG: window not full (%u/%u)",
                           (unsigned)count,
                           (unsigned)WATCH_L2_DEBUG_SAMPLES);
        return;
    }

    (void)send_samples(window);
}

static void send_stream_state(bool streaming)
{
    uint8_t buf[6u];

    buf[0] = WATCH_L2_CMD_DEBUG;
    buf[1] = 0x00u;
    buf[2] = WATCH_L2_DEBUG_STREAM;
    buf[3] = 0x00u;
    buf[4] = 0x01u;
    buf[5] = streaming ? WATCH_L2_DEBUG_STREAM_START
                       : WATCH_L2_DEBUG_STREAM_STOP;

    if (!honey_protocol_send_with_ack(buf, sizeof(buf)))
    {
        HONEY_PROTOCOL_LOG("L2 DEBUG: stream state send failed");
    }
}

static void on_stream_cmd(const uint8_t *val, uint16_t val_len)
{
    if (val == NULL || val_len != 1u)
    {
        HONEY_PROTOCOL_LOG("L2 DEBUG: stream bad value len=%u",
                           (unsigned)val_len);
        return;
    }

    if (val[0] == WATCH_L2_DEBUG_STREAM_START)
    {
        int16_t window[WATCH_L2_DEBUG_SAMPLES][DEBUG_AXIS_COUNT];
        bool start_window = false;
        bool window_full = false;
        const uint32_t lock = os_lock();
        if (!s_streaming)
        {
            s_streaming = true;
            s_batch_count = 0u;
            start_window = true;
            /* Snapshot in the same critical section as the flag, so the
             * immediate window and the first batch neither overlap nor gap. */
            window_full = copy_window_locked(window);
        }
        os_unlock(lock);

        send_stream_state(true);
        if (start_window && window_full)
        {
            (void)send_samples(window);
        }
        return;
    }

    if (val[0] == WATCH_L2_DEBUG_STREAM_STOP)
    {
        const uint32_t lock = os_lock();
        s_streaming = false;
        s_batch_count = 0u;
        os_unlock(lock);

        send_stream_state(false);
        return;
    }

    HONEY_PROTOCOL_LOG("L2 DEBUG: stream invalid action=0x%02x",
                       (unsigned)val[0]);
}

static void on_imu_sample(app_event_id_t id, const void *payload,
                          size_t len, void *user)
{
    (void)id;
    (void)user;
    if (payload == NULL || len != sizeof(s_samples[0]))
    {
        return;
    }

    int16_t batch[WATCH_L2_DEBUG_SAMPLES][DEBUG_AXIS_COUNT];
    bool batch_ready = false;

    const uint32_t lock = os_lock();
    memcpy(s_samples[s_head], payload, sizeof(s_samples[0]));
    s_head = (uint8_t)((s_head + 1u) % WATCH_L2_DEBUG_SAMPLES);
    if (s_count < WATCH_L2_DEBUG_SAMPLES)
    {
        s_count++;
    }

    if (s_streaming)
    {
        memcpy(s_batch[s_batch_count], payload, sizeof(s_batch[0]));
        s_batch_count++;
        if (s_batch_count == WATCH_L2_DEBUG_SAMPLES)
        {
            memcpy(batch, s_batch, sizeof(batch));
            s_batch_count = 0u;
            batch_ready = true;
        }
    }
    os_unlock(lock);

    if (batch_ready)
    {
        (void)send_samples(batch);
    }
}

static void on_ble_disconnected(app_event_id_t id, const void *payload,
                                size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;

    const uint32_t lock = os_lock();
    s_streaming = false;
    s_batch_count = 0u;
    os_unlock(lock);
}

static void on_cmd_debug(uint8_t version, const watch_l2_kv_t *kvs, uint8_t n)
{
    if (version != 0u)
    {
        HONEY_PROTOCOL_LOG("L2 DEBUG unsupported version=%u",
                           (unsigned)version);
        return;
    }

    for (uint8_t i = 0u; i < n; i++)
    {
        HONEY_PROTOCOL_LOG("L2 DEBUG key=0x%02x val_len=%d",
                           kvs[i].key, kvs[i].val_len);
        if (kvs[i].key == WATCH_L2_DEBUG_GET_6AXIS)
        {
            send_window();
        }
        else if (kvs[i].key == WATCH_L2_DEBUG_STREAM)
        {
            on_stream_cmd(kvs[i].val, kvs[i].val_len);
        }
    }
}

void watch_l2_debug_register(void)
{
    watch_l2_register(WATCH_L2_CMD_DEBUG, on_cmd_debug);
    if (app_event_subscribe(EVT_IMU_SAMPLE, on_imu_sample, NULL) != 0)
    {
        HONEY_PROTOCOL_LOG("L2 DEBUG: IMU sample subscribe failed");
    }
    if (app_event_subscribe(EVT_BLE_DISCONNECTED, on_ble_disconnected, NULL) != 0)
    {
        HONEY_PROTOCOL_LOG("L2 DEBUG: disconnect subscribe failed");
    }
}
