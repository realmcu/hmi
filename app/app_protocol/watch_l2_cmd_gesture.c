/*
 * CMD 0x18 gesture command: double-pinch event reporting.
 *
 * Wire authority: HoneyProtocol docs/protocol/0x18-gesture.rst.
 *
 * The pinch worker (app_pinch) publishes EVT_PINCH with the window
 * probability (percent) when the de-bounced event fires; this handler
 * forwards it to the phone as PINCH_EVENT and answers GET_STATE with the
 * same payload layout (score + event count since boot).
 *
 * Debug raw data / per-window score are streamed separately over the
 * HoneyProtocol log stream (CMD 0x0A/0x03, honey_log_stream).
 */
#include "watch_l2_cmd_gesture.h"
#include "watch_l2.h"
#include "honey_protocol.h"
#include "honey_protocol_log.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_pinch.h"

#include <stdbool.h>
#include <stdint.h>

static uint8_t s_last_score;

static uint16_t gesture_count16(void)
{
    const uint32_t count = app_pinch_event_count();
    return (uint16_t)(count > 0xFFFFu ? 0xFFFFu : count);
}

static bool send_gesture(uint8_t key)
{
    uint8_t frame[5u + WATCH_L2_GESTURE_VALUE_LEN];
    const uint16_t count = gesture_count16();

    frame[0] = WATCH_L2_CMD_GESTURE;
    frame[1] = 0x00u;
    frame[2] = key;
    frame[3] = 0x00u;
    frame[4] = WATCH_L2_GESTURE_VALUE_LEN;
    frame[5] = s_last_score;
    frame[6] = (uint8_t)(count >> 8);
    frame[7] = (uint8_t)(count & 0xFFu);

    if (!honey_protocol_send_with_ack(frame, sizeof(frame)))
    {
        HONEY_PROTOCOL_LOG("L2 GESTURE key=0x%02x send failed", key);
        return false;
    }
    return true;
}

static void on_pinch(app_event_id_t id, const void *payload, size_t len,
                     void *user)
{
    (void)id;
    (void)user;
    if (payload == NULL || len != sizeof(uint8_t))
    {
        return;
    }
    s_last_score = *(const uint8_t *)payload;
    HONEY_PROTOCOL_LOG("L2 GESTURE pinch score=%u%% count=%u",
                       (unsigned)s_last_score, (unsigned)gesture_count16());
    (void)send_gesture(WATCH_L2_GESTURE_PINCH_EVENT);
}

static void on_cmd_gesture(uint8_t version, const watch_l2_kv_t *kvs, uint8_t n)
{
    if (version != 0u)
    {
        HONEY_PROTOCOL_LOG("L2 GESTURE unsupported version=%u",
                           (unsigned)version);
        return;
    }
    for (uint8_t i = 0u; i < n; i++)
    {
        HONEY_PROTOCOL_LOG("L2 GESTURE key=0x%02x val_len=%d",
                           kvs[i].key, kvs[i].val_len);
        if (kvs[i].key == WATCH_L2_GESTURE_GET_STATE)
        {
            (void)send_gesture(WATCH_L2_GESTURE_STATE);
        }
    }
}

void watch_l2_gesture_register(void)
{
    watch_l2_register(WATCH_L2_CMD_GESTURE, on_cmd_gesture);
    if (app_event_subscribe(EVT_PINCH, on_pinch, NULL) != 0)
    {
        HONEY_PROTOCOL_LOG("L2 GESTURE: EVT_PINCH subscribe failed");
    }
}
