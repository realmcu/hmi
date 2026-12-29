/*
 * CMD 0x11 workout control and live data, L2 version 0.
 *
 * Commands are applied straight to the workout engine; the watch UI follows
 * through sysval. 0x63 goes out at 1 Hz while the phone started the session
 * or subscribed, and once when the watch starts one.
 */

#include "watch_l2_cmd_workout.h"
#include "watch_l2_cmd_health.h"
#include "watch_l2_cmd_ids.h"
#include "watch_l2_cmd_measure.h"
#include "honey_protocol.h"
#include "honey_protocol_log.h"

#include "app_ble_ctrl.h"
#include "app_event.h"
#include "app_event_defs.h"
#include "app_workout.h"

#include <string.h>

#define WORKOUT_VERSION          0x00u
#define WORKOUT_LIVE_LEN         23u
#define WORKOUT_SUMMARY_LEN      31u
#define WORKOUT_VALUE_MAX        (2u + WORKOUT_SUMMARY_LEN)

#define KEY_START                0x60u
#define KEY_START_RSP            0x61u
#define KEY_CONTROL              0x62u
#define KEY_LIVE                 0x63u
#define KEY_END                  0x64u
#define KEY_MODES_REQ            0x65u
#define KEY_MODES_RSP            0x66u
#define KEY_QUERY                0x67u
#define KEY_QUERY_RSP            0x68u
#define KEY_SUBSCRIBE            0x69u
#define KEY_UNSUBSCRIBE          0x6Au

#define CONTROL_END              0x00u
#define CONTROL_PAUSE            0x01u
#define CONTROL_RESUME           0x02u

#define LIVE_STATE_ACTIVE        0x01u
#define LIVE_STATE_PAUSED        0x02u

/* Result bytes, numbered as the measurement results of this command. */
#define RESULT_OK                0x00u
#define RESULT_BUSY              0x01u
#define RESULT_NOT_READY         0x02u /* also: ended but not saved */
#define RESULT_FAULT             0x05u
#define RESULT_SUSPENDED         0x06u
#define RESULT_UNSUPPORTED       0x07u

static volatile bool s_subscribed;

static void put_u32(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value >> 24);
    out[1] = (uint8_t)(value >> 16);
    out[2] = (uint8_t)(value >> 8);
    out[3] = (uint8_t)value;
}

static void workout_send(uint8_t key, const uint8_t *value, uint8_t len)
{
    if (len > WORKOUT_VALUE_MAX || !app_ble_ctrl_is_connected())
    {
        return;
    }

    uint8_t frame[5u + WORKOUT_VALUE_MAX];
    frame[0] = WATCH_L2_CMD_MEASURE;
    frame[1] = (uint8_t)(WORKOUT_VERSION << 4);
    frame[2] = key;
    frame[3] = 0x00u;
    frame[4] = len;
    memcpy(&frame[5], value, len);
    if (!honey_protocol_send_with_ack(frame, (uint16_t)(5u + len)))
    {
        HONEY_PROTOCOL_LOG("L2 WORKOUT key=0x%02x send failed", (unsigned)key);
    }
}

static bool session_running(const app_workout_snapshot_t *snap)
{
    return snap->state == APP_WORKOUT_ACTIVE ||
           snap->state == APP_WORKOUT_PAUSED;
}

static void build_live(const app_workout_snapshot_t *snap,
                       uint8_t out[WORKOUT_LIVE_LEN])
{
    out[0] = snap->mode;
    out[1] = snap->state == APP_WORKOUT_PAUSED ? LIVE_STATE_PAUSED
             : LIVE_STATE_ACTIVE;
    put_u32(&out[2], snap->start_ts);
    put_u32(&out[6], snap->active_s);
    out[10] = snap->hr_now;
    put_u32(&out[11], snap->motion_valid ? snap->steps : UINT32_MAX);
    put_u32(&out[15], snap->motion_valid ? snap->distance_m : UINT32_MAX);
    put_u32(&out[19], snap->motion_valid ? snap->calories_dkcal : UINT32_MAX);
}

static void push_live(const app_workout_snapshot_t *snap)
{
    uint8_t value[WORKOUT_LIVE_LEN];
    build_live(snap, value);
    workout_send(KEY_LIVE, value, sizeof(value));
}

static uint8_t start_result(app_workout_result_t result)
{
    switch (result)
    {
    case APP_WORKOUT_OK:
        return RESULT_OK;
    case APP_WORKOUT_BUSY:
        return RESULT_BUSY;
    case APP_WORKOUT_SENSOR_FAULT:
        return RESULT_FAULT;
    case APP_WORKOUT_SUSPENDED:
        return RESULT_SUSPENDED;
    case APP_WORKOUT_NOT_READY:
        return RESULT_NOT_READY;
    default:
        return RESULT_UNSUPPORTED;
    }
}

static void handle_start(const watch_l2_kv_t *kv)
{
    if (kv->val == NULL || kv->val_len != 1u)
    {
        return;
    }

    const uint8_t mode = kv->val[0];
    watch_l2_measure_status_t measure;
    app_workout_result_t result = APP_WORKOUT_BUSY;
    /* One measurement or workout at a time, whoever started the measurement. */
    if (!watch_l2_measure_get_status(&measure) ||
        measure.state != WATCH_L2_MEAS_STATE_ACTIVE)
    {
        result = app_workout_start((app_workout_mode_t)mode,
                                   APP_WORKOUT_BY_PHONE);
    }
    if (result == APP_WORKOUT_OK)
    {
        s_subscribed = true;
    }

    const uint8_t value[2] = { mode, start_result(result) };
    workout_send(KEY_START_RSP, value, sizeof(value));
}

static void handle_control(const watch_l2_kv_t *kv)
{
    if (kv->val == NULL || kv->val_len != 1u)
    {
        return;
    }

    switch (kv->val[0])
    {
    case CONTROL_END:
        {
            app_workout_snapshot_t snap;
            app_workout_get(&snap);
            /* Already ended: its one 0x64 is sent or on the way. */
            if (snap.state == APP_WORKOUT_FINISHED)
            {
                break;
            }
            if (!session_running(&snap) ||
                app_workout_finish(APP_WORKOUT_BY_PHONE) != APP_WORKOUT_OK)
            {
                const uint8_t value[2] = { RESULT_BUSY, APP_WORKOUT_BY_PHONE };
                workout_send(KEY_END, value, sizeof(value));
            }
            break;
        }
    case CONTROL_PAUSE:
        (void)app_workout_pause();
        break;
    case CONTROL_RESUME:
        (void)app_workout_resume();
        break;
    default:
        break;
    }
}

static void send_query_response(void)
{
    app_workout_snapshot_t snap;
    app_workout_get(&snap);

    uint8_t value[1u + WORKOUT_LIVE_LEN];
    if (!session_running(&snap))
    {
        value[0] = 0x00u;
        workout_send(KEY_QUERY_RSP, value, 1u);
        return;
    }
    value[0] = 0x01u;
    build_live(&snap, &value[1]);
    workout_send(KEY_QUERY_RSP, value, sizeof(value));
}

void watch_l2_workout_handle(const watch_l2_kv_t *kv)
{
    switch (kv->key)
    {
    case KEY_START:
        handle_start(kv);
        break;
    case KEY_CONTROL:
        handle_control(kv);
        break;
    case KEY_MODES_REQ:
        {
            static const uint8_t modes[] =
            {
                3u,
                APP_WORKOUT_MODE_RUNNING,
                APP_WORKOUT_MODE_WALKING,
                APP_WORKOUT_MODE_CYCLING,
            };
            workout_send(KEY_MODES_RSP, modes, sizeof(modes));
            break;
        }
    case KEY_QUERY:
        send_query_response();
        break;
    case KEY_SUBSCRIBE:
        s_subscribed = true;
        break;
    case KEY_UNSUBSCRIBE:
        s_subscribed = false;
        break;
    default:
        break;
    }
}

static void on_workout_updated(app_event_id_t id, const void *payload,
                               size_t len, void *user)
{
    (void)id;
    (void)user;
    if (payload == NULL || len != sizeof(uint8_t))
    {
        return;
    }

    const uint8_t changes = *(const uint8_t *)payload;
    const bool watch_start = (changes & APP_WORKOUT_CHANGE_WATCH_START) != 0u;
    const bool live = s_subscribed &&
                      (changes & (APP_WORKOUT_CHANGE_STATE |
                                  APP_WORKOUT_CHANGE_METRICS)) != 0u;
    if (!watch_start && !live)
    {
        return;
    }

    app_workout_snapshot_t snap;
    app_workout_get(&snap);
    if (session_running(&snap))
    {
        push_live(&snap);
    }
}

/* Sent whether or not the phone subscribed. */
static void on_workout_saved(app_event_id_t id, const void *payload,
                             size_t len, void *user)
{
    (void)id;
    (void)user;
    if (payload == NULL || len != sizeof(app_workout_end_t))
    {
        return;
    }

    const app_workout_end_t *end = (const app_workout_end_t *)payload;
    uint8_t value[WORKOUT_VALUE_MAX];
    value[0] = RESULT_NOT_READY;
    value[1] = end->origin;
    uint8_t size = 2u;

    if (end->saved != 0u)
    {
        value[0] = RESULT_OK;
        size = (uint8_t)(size +
                         watch_l2_health_encode_workout(&end->record,
                                                        &value[2]));
    }
    workout_send(KEY_END, value, size);
}

static void on_ble_disconnected(app_event_id_t id, const void *payload,
                                size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;
    /* The session goes on; the phone asks with 0x67 after reconnecting. */
    s_subscribed = false;
}

void watch_l2_workout_register(void)
{
    (void)app_event_subscribe(EVT_WORKOUT_UPDATED, on_workout_updated, NULL);
    (void)app_event_subscribe(EVT_WORKOUT_SAVED, on_workout_saved, NULL);
    (void)app_event_subscribe(EVT_BLE_DISCONNECTED, on_ble_disconnected, NULL);
}
