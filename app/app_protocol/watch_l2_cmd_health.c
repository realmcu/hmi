/*
 * CMD 0x05 health data, L2 version 1.
 *
 * Wire authority: HoneyProtocol docs/protocol/0x05-data.rst.
 *
 * Implemented here:
 *   - 0x00/0x01 history request -> 0x40 snapshot counts, 0x21 activity pages,
 *     0x41 completion, 0x42 phone acknowledgement.
 *   - 0x60 today request -> 0x61 23-byte aggregate; 0x61 is also pushed
 *     every wall-clock minute while connected (default policy).
 *
 * Sleep and other health types are not stored by this firmware yet, so they do
 * not appear in the 0x40 snapshot. The response format is the golden protocol,
 * not the deprecated single-type dialect.
 */

#include "watch_l2_cmd_health.h"
#include "watch_l2.h"
#include "honey_protocol.h"
#include "honey_protocol_log.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"
#include "posix.h"
#include "posix_port.h"
#include "ioctls/posix_ioctl_rtc.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <os_sched.h>

/* 18-byte pedometer record carried in EVT_HEALTH_DATA_RSP bytes [8:25].
 * This is the L2 wire layout; it intentionally mirrors the health store
 * layout instead of including the health module's types. */
typedef struct
{
    uint32_t ts;
    uint16_t steps;
    uint16_t distance_m;
    uint16_t calories_dkcal;
    uint8_t  hr_avg;
    uint8_t  bucket_min;
    uint8_t  mode;
    uint8_t  flags;
    uint32_t reserved;
} __attribute__((packed)) l2_health_record_t;

_Static_assert(sizeof(l2_health_record_t) == 18u,
               "L2 health record must stay 18 bytes");

#define L2_HEALTH_FLAG_HAS_HR (1u << 0)

static posix_fd_t s_rtc_fd = POSIX_FD_NULL;

/* Wall clock seconds from the POSIX RTC device; 0 when unreadable. */
static uint32_t rtc_now(void)
{
    if (s_rtc_fd == POSIX_FD_NULL)
    {
        (void)posix_port_init_all();
        s_rtc_fd = posix_open("/dev/rtc0");
    }

    uint32_t sec = 0u;
    if (s_rtc_fd == POSIX_FD_NULL ||
        posix_ioctl(s_rtc_fd, POSIX_RTC_IOCTL_GET_EPOCH, &sec) != POSIX_OK)
    {
        return 0u;
    }
    return sec;
}

typedef enum
{
    HEALTH_SYNC_IDLE = 0,
    HEALTH_SYNC_COUNTING,
    HEALTH_SYNC_READING,
} health_sync_state_t;

static health_sync_state_t s_sync_state;
static bool s_history_commit_ready;
static uint32_t s_sync_pending;
static uint32_t s_sync_read;
static uint32_t s_sync_sent;
static bool s_sync_failed;
static uint16_t s_page_pos;
static uint8_t s_page_count;
static uint8_t s_page[3u + WATCH_L2_HEALTH_RECS_MAX * WATCH_L2_HEALTH_REC_SIZE];
static bool s_ble_connected;

/* Requests waiting for EVT_HEALTH_DATA_RSP, in publish order. The response
 * carries no request tag, so a small FIFO keeps a timer push and a phone
 * query from overwriting each other when they land in the same window. */
#define TODAY_PENDING_MAX 4u
static uint32_t s_today_pending_ts[TODAY_PENDING_MAX];
static uint8_t  s_today_pending_head;
static uint8_t  s_today_pending_count;

bool watch_l2_health_sync_is_active(void)
{
    return s_sync_state != HEALTH_SYNC_IDLE;
}

static bool health_send(uint8_t key, const uint8_t *val, uint16_t val_len)
{
    uint8_t buf[2u + 3u + 3u +
                WATCH_L2_HEALTH_RECS_MAX * WATCH_L2_HEALTH_REC_SIZE];
    uint16_t pos = 0;

    buf[pos++] = WATCH_L2_CMD_HEALTH;
    buf[pos++] = WATCH_L2_HEALTH_VER;
    buf[pos++] = key;
    buf[pos++] = (uint8_t)(val_len >> 8);
    buf[pos++] = (uint8_t)(val_len & 0xFFu);

    for (uint16_t i = 0; i < val_len; i++)
    {
        buf[pos++] = val[i];
    }
    return honey_protocol_send_with_ack(buf, pos);
}

static void put_u16(uint8_t *out, uint16_t value)
{
    out[0] = (uint8_t)(value >> 8);
    out[1] = (uint8_t)value;
}

static void put_u32(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value >> 24);
    out[1] = (uint8_t)(value >> 16);
    out[2] = (uint8_t)(value >> 8);
    out[3] = (uint8_t)value;
}

static uint16_t health_encode_record(uint8_t *out,
                                    const l2_health_record_t *record)
{
    uint16_t pos = 0;
    put_u32(&out[pos], record->ts);
    pos += 4u;
    put_u16(&out[pos], record->steps);
    pos += 2u;
    put_u16(&out[pos], record->distance_m);
    pos += 2u;
    put_u16(&out[pos], record->calories_dkcal);
    pos += 2u;
    out[pos++] = (record->flags & L2_HEALTH_FLAG_HAS_HR)
                     ? record->hr_avg
                     : 0u;
    out[pos++] = record->bucket_min;
    out[pos++] = record->mode;
    out[pos++] = record->flags;
    put_u32(&out[pos], record->reserved);
    pos += 4u;
    return pos;
}

static bool send_sync_end(uint8_t result, uint32_t actual_count)
{
    uint8_t value[5];
    value[0] = result;
    put_u32(&value[1], actual_count);
    return health_send(WATCH_L2_HEALTH_KEY_SYNC_END, value, sizeof(value));
}

static bool health_req(uint8_t op)
{
    return app_event_publish(EVT_HEALTH_DATA_REQ, &op, sizeof(op)) == 0;
}

static bool health_flush_page(void)
{
    if (s_page_count == 0u)
    {
        return true;
    }
    s_page[0] = WATCH_L2_HEALTH_REC_SIZE;
    put_u16(&s_page[1], s_page_count);
    const bool ok = health_send(WATCH_L2_HEALTH_KEY_ACTIVITY, s_page, s_page_pos);
    if (!ok)
    {
        APP_LOGE("HEALTH page send failed sent=%u read=%u pending=%u",
                 (unsigned)s_sync_sent, (unsigned)s_sync_read,
                 (unsigned)s_sync_pending);
        return false;
    }
    s_sync_sent += s_page_count;
    s_page_pos = 3u;
    s_page_count = 0u;
    return true;
}

static void health_sync_finish(uint8_t result, uint32_t actual)
{
    const bool end_sent = send_sync_end(result, actual);
    APP_LOGI("HEALTH sync finish result=%u sent=%u read=%u pending=%u end_sent=%d",
             (unsigned)result, (unsigned)actual, (unsigned)s_sync_read,
             (unsigned)s_sync_pending, (int)end_sent);
    if (result == 0x00u && end_sent)
    {
        s_history_commit_ready = true;
    }
    else
    {
        (void)health_req(EVT_HEALTH_OP_RESET);
    }
    HONEY_PROTOCOL_LOG("L2 HEALTH sync complete sent=%u pending=%u result=0x%02x",
              (unsigned)actual, (unsigned)s_sync_pending, (unsigned)result);
    s_sync_state = HEALTH_SYNC_IDLE;
}

/* Advance the history read by flushing a full page or requesting the next
 * record. The protocol send queue provides backpressure when it is full. */
static void health_sync_step(void)
{
    if (s_sync_state != HEALTH_SYNC_READING)
    {
        return;
    }

    if (s_page_count >= WATCH_L2_HEALTH_RECS_MAX)
    {
        if (!health_flush_page())
        {
            health_sync_finish(0x03u, s_sync_sent);
            return;
        }
        if (s_sync_read >= s_sync_pending)
        {
            health_sync_finish(s_sync_failed ? 0x03u : 0x00u, s_sync_sent);
            return;
        }
        if (!health_req(EVT_HEALTH_OP_NEXT))
        {
            APP_LOGE("HEALTH next request failed read=%u pending=%u",
                     (unsigned)s_sync_read, (unsigned)s_sync_pending);
            health_sync_finish(0x03u, s_sync_sent);
        }
        return;
    }

    if (s_sync_read >= s_sync_pending)
    {
        if (s_page_count > 0u && !health_flush_page())
        {
            health_sync_finish(0x03u, s_sync_sent);
            return;
        }
        health_sync_finish(s_sync_failed ? 0x03u : 0x00u, s_sync_sent);
        return;
    }

    if (!health_req(EVT_HEALTH_OP_NEXT))
    {
        APP_LOGE("HEALTH next request failed read=%u pending=%u",
                 (unsigned)s_sync_read, (unsigned)s_sync_pending);
        health_sync_finish(0x03u, s_sync_sent);
    }
}

static void send_history_sync(void)
{
    if (s_sync_state != HEALTH_SYNC_IDLE)
    {
        HONEY_PROTOCOL_LOG("L2 HEALTH sync already active, discard request");
        return;
    }
    s_sync_state = HEALTH_SYNC_COUNTING;
    s_history_commit_ready = false;
    s_sync_pending = 0u;
    s_sync_read = 0u;
    s_sync_sent = 0u;
    s_sync_failed = false;
    s_page_pos = 3u;
    s_page_count = 0u;
    if (!health_req(EVT_HEALTH_OP_RESET) || !health_req(EVT_HEALTH_OP_COUNT))
    {
        HONEY_PROTOCOL_LOG("L2 HEALTH request publish failed");
        s_sync_state = HEALTH_SYNC_IDLE;
    }
}

/* minute_ts == 0: phone-initiated query (timestamp = current wall clock).
 * minute_ts != 0: periodic push (timestamp = the whole-minute boundary). */
static void send_today_data(uint32_t minute_ts)
{
    uint32_t key = os_lock();
    if (s_today_pending_count >= TODAY_PENDING_MAX)
    {
        os_unlock(key);
        HONEY_PROTOCOL_LOG("L2 HEALTH today pending full, drop");
        return;
    }
    const uint8_t tail = (uint8_t)((s_today_pending_head +
                                    s_today_pending_count) % TODAY_PENDING_MAX);
    s_today_pending_ts[tail] = minute_ts;
    s_today_pending_count++;
    os_unlock(key);

    if (!health_req(EVT_HEALTH_OP_TODAY))
    {
        key = os_lock();
        if (s_today_pending_count > 0u)
        {
            s_today_pending_count--;
        }
        os_unlock(key);
        HONEY_PROTOCOL_LOG("L2 HEALTH today request publish failed");
    }
}

static void on_health_data_rsp(app_event_id_t id, const void *payload,
                               size_t len, void *user)
{
    (void)id;
    (void)user;

    /* EVT_HEALTH_DATA_RSP layout (see app_event_defs.h). */
    if (payload == NULL || len < 28u)
    {
        return;
    }
    const uint8_t *rsp = payload;
    const uint8_t op = rsp[0];
    int16_t status;
    uint32_t count;
    const uint8_t data_len = rsp[7];
    memcpy(&status, &rsp[1], sizeof(status));
    memcpy(&count, &rsp[3], sizeof(count));

    switch (op)
    {
    case EVT_HEALTH_OP_COUNT:
        if (s_sync_state != HEALTH_SYNC_COUNTING)
        {
            return;
        }
        if (status != 0)
        {
            HONEY_PROTOCOL_LOG("L2 HEALTH pending count failed rc=%d", (int)status);
            health_sync_finish(0x03u, 0u);
            return;
        }

        s_sync_pending = count;
        {
            uint8_t start[3];
            start[0] = WATCH_L2_HEALTH_KEY_ACTIVITY_REQ;
            put_u16(&start[1], (uint16_t)((s_sync_pending > UINT16_MAX) ?
                                          UINT16_MAX : s_sync_pending));
            if (!health_send(WATCH_L2_HEALTH_KEY_SYNC_START,
                            s_sync_pending == 0u ? NULL : start,
                            s_sync_pending == 0u ? 0u : sizeof(start)))
            {
                HONEY_PROTOCOL_LOG("L2 HEALTH sync-start send failed");
                s_sync_state = HEALTH_SYNC_IDLE;
                return;
            }
        }
        if (s_sync_pending == 0u)
        {
            health_sync_finish(0x00u, 0u);
            return;
        }
        s_sync_state = HEALTH_SYNC_READING;
        if (!health_req(EVT_HEALTH_OP_NEXT))
        {
            APP_LOGE("HEALTH next request failed read=%u pending=%u",
                     (unsigned)s_sync_read, (unsigned)s_sync_pending);
            health_sync_finish(0x03u, s_sync_sent);
        }
        break;

    case EVT_HEALTH_OP_NEXT:
        if (s_sync_state != HEALTH_SYNC_READING)
        {
            return;
        }
        if (status < 0)
        {
            HONEY_PROTOCOL_LOG("L2 HEALTH history read failed rc=%d", (int)status);
            s_sync_failed = true;
            s_sync_read = s_sync_pending;
        }
        else if (status == 0 || data_len != sizeof(l2_health_record_t))
        {
            /* Nothing unread left: stop at the snapshot count so the tail
             * page and SYNC_END still go out through health_sync_step(). */
            s_sync_read = s_sync_pending;
        }
        else
        {
            l2_health_record_t record;
            memcpy(&record, &rsp[8], sizeof(record));
            s_page_pos += health_encode_record(&s_page[s_page_pos], &record);
            s_page_count++;
            s_sync_read++;
        }
        health_sync_step();
        break;

    case EVT_HEALTH_OP_TODAY:
        {
            uint32_t key = os_lock();
            const bool pending = s_today_pending_count > 0u;
            uint32_t minute_ts = 0u;
            if (pending)
            {
                minute_ts = s_today_pending_ts[s_today_pending_head];
                s_today_pending_head = (uint8_t)((s_today_pending_head + 1u) %
                                                 TODAY_PENDING_MAX);
                s_today_pending_count--;
            }
            os_unlock(key);
            if (!pending)
            {
                return;
            }

            uint32_t steps;
            uint32_t distance_m;
            uint32_t calories_dkcal;
            uint16_t active_minutes;
            uint32_t hr_ts;
            memcpy(&steps, &rsp[8], sizeof(steps));
            memcpy(&distance_m, &rsp[12], sizeof(distance_m));
            memcpy(&calories_dkcal, &rsp[16], sizeof(calories_dkcal));
            memcpy(&active_minutes, &rsp[20], sizeof(active_minutes));
            memcpy(&hr_ts, &rsp[23], sizeof(hr_ts));
            const uint8_t hr_bpm = (rsp[22] != 0u) ? rsp[22] : 0xFFu;

            const uint32_t ts = (minute_ts != 0u) ? minute_ts : rtc_now();
            if (ts == 0u)
            {
                HONEY_PROTOCOL_LOG("L2 HEALTH today-data skipped: RTC invalid");
                return;
            }

            uint8_t value[23];
            put_u32(&value[0], ts);
            put_u32(&value[4], steps);
            put_u32(&value[8], distance_m);
            put_u32(&value[12], calories_dkcal);
            put_u16(&value[16], active_minutes);
            value[18] = hr_bpm;
            put_u32(&value[19], hr_ts);
            if (!health_send(WATCH_L2_HEALTH_KEY_TODAY_DATA, value, sizeof(value)))
            {
                HONEY_PROTOCOL_LOG("L2 HEALTH today-data send failed");
            }
            else
            {
                HONEY_PROTOCOL_LOG(
                    "L2 HEALTH 0x61 %s ts=%u steps=%u dist=%u cal=%u active=%u hr=%u@%u",
                    (minute_ts != 0u) ? "push" : "query",
                    (unsigned)ts, (unsigned)steps, (unsigned)distance_m,
                    (unsigned)calories_dkcal, (unsigned)active_minutes,
                    (unsigned)hr_bpm, (unsigned)hr_ts);
            }
        }
        break;

    case EVT_HEALTH_OP_COMMIT:
        HONEY_PROTOCOL_LOG("L2 HEALTH history commit rc=%d", (int)status);
        break;

    default:
        break;
    }
}

static void on_cmd_health(uint8_t version, const watch_l2_kv_t *kvs, uint8_t n)
{
    if (version != 0x01u)
    {
        HONEY_PROTOCOL_LOG("L2 HEALTH unsupported version=%u", (unsigned)version);
        return;
    }

    for (uint8_t i = 0; i < n; i++)
    {
        const watch_l2_kv_t *kv = &kvs[i];
        HONEY_PROTOCOL_LOG("L2 HEALTH key=0x%02x val_len=%u",
                  kv->key, (unsigned)kv->val_len);

        switch (kv->key)
        {
        case WATCH_L2_HEALTH_KEY_REQUEST_ALL:
        case WATCH_L2_HEALTH_KEY_ACTIVITY_REQ:
            if (kv->val_len != 0u)
            {
                HONEY_PROTOCOL_LOG("L2 HEALTH bad request len=%u",
                                   (unsigned)kv->val_len);
                (void)send_sync_end(0x04u, 0u);
                break;
            }
            if (s_sync_state != HEALTH_SYNC_IDLE)
            {
                HONEY_PROTOCOL_LOG("L2 HEALTH busy, reject request");
                (void)send_sync_end(0x02u, 0u);
                break;
            }
            send_history_sync();
            break;
        case WATCH_L2_HEALTH_KEY_SYNC_ACK:
            if (s_history_commit_ready)
            {
                HONEY_PROTOCOL_LOG("L2 HEALTH phone acknowledged history sync");
                (void)health_req(EVT_HEALTH_OP_COMMIT);
                s_history_commit_ready = false;
            }
            break;
        case WATCH_L2_HEALTH_KEY_TODAY_REQ:
            if (kv->val_len == 0u)
            {
                send_today_data(0u);
            }
            else
            {
                HONEY_PROTOCOL_LOG("L2 HEALTH today request bad len=%u",
                                   (unsigned)kv->val_len);
            }
            break;
        default:
            break;
        }
    }
}

static void on_ble_disconnected(app_event_id_t id, const void *payload,
                                size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;
    s_sync_state = HEALTH_SYNC_IDLE;
    s_history_commit_ready = false;
    s_ble_connected = false;
    const uint32_t key = os_lock();
    s_today_pending_head = 0u;
    s_today_pending_count = 0u;
    os_unlock(key);
    (void)health_req(EVT_HEALTH_OP_RESET);
}

static void on_ble_connected(app_event_id_t id, const void *payload,
                             size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;
    s_ble_connected = true;
}

/* HoneyProtocol 0x05 rule 4: default push policy is enabled, all day,
 * every 1 minute. Only while connected; missed pushes are not backfilled.
 * 0x62/0x63 will make the policy configurable in its own task. */
static void on_time_tick_1min(app_event_id_t id, const void *payload,
                              size_t len, void *user)
{
    (void)id;
    (void)user;

    if (!s_ble_connected || payload == NULL || len < sizeof(uint32_t))
    {
        return;
    }

    uint32_t boundary;
    memcpy(&boundary, payload, sizeof(boundary));
    if (boundary == 0u)
    {
        return;
    }
    send_today_data(boundary);
}

void watch_l2_health_register(void)
{
    watch_l2_register(WATCH_L2_CMD_HEALTH, on_cmd_health);
    (void)app_event_subscribe(EVT_BLE_CONNECTED, on_ble_connected, NULL);
    (void)app_event_subscribe(EVT_BLE_DISCONNECTED, on_ble_disconnected, NULL);
    (void)app_event_subscribe(EVT_TIME_TICK_1MIN, on_time_tick_1min, NULL);
    if (app_event_subscribe(EVT_HEALTH_DATA_RSP, on_health_data_rsp, NULL) != 0)
    {
        HONEY_PROTOCOL_LOG("L2 HEALTH EVT_HEALTH_DATA_RSP subscribe failed");
    }
}
