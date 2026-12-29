/*
 * CMD 0x05 health data, L2 version 1.
 *
 * Wire authority: HoneyProtocol docs/protocol/0x05-data.rst.
 *
 * Implemented here:
 *   - 0x00/0x01/0x02/0x03/0x05/0x0A history request -> 0x40 snapshot counts,
 *     data pages 0x21 activity / 0x22 sleep / 0x23 heart rate / 0x25 SpO2 /
 *     0x2A workout summary, 0x41 completion, 0x42 acknowledgement and commit.
 *   - Multi-domain sync session state (count / transfer / wait-ACK / commit)
 *     exposed through watch_l2_health_get_sync_overview().
 *   - 0x0B device capability request -> 0x2B TLV capability list.
 *   - 0x60 today request -> 0x61 23-byte aggregate; 0x62/0x63 configures
 *     the connected-only periodic push policy (RAM only, default every
 *     minute all day).
 *
 * Unsupported history domains (blood pressure, HRV, stress, temperature,
 * glucose) are not stored by this firmware and return an empty 0x40 followed
 * by 0x41 result 0x00 count 0.
 */

#include "watch_l2_cmd_health.h"
#include "watch_l2.h"
#include "honey_protocol.h"
#include "honey_protocol_log.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_health.h"
#include "app_health_types.h"
#include "app_log.h"
#include "posix.h"
#include "posix_port.h"
#include "ioctls/posix_ioctl_rtc.h"

#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <time.h>
#include <os_sched.h>
#include <os_sync.h>
#include <os_timer.h>

#define HEALTH_SYNC_DOMAIN_COUNT  WATCH_L2_HEALTH_DOMAIN_COUNT
#define HEALTH_SYNC_REC_MAX_SIZE  18u
/* Workout summaries are wider on the wire than in the 18-byte store. */
#define HEALTH_SYNC_WORKOUT_WIRE  31u
#define HEALTH_SYNC_PAGE_MAX      \
    (3u + WATCH_L2_HEALTH_RECS_MAX * HEALTH_SYNC_REC_MAX_SIZE)
#define HEALTH_SYNC_ACK_TIMEOUT_MS 10000u
#define HEALTH_SYNC_ACK_TIMER_ID   0x04u
#define HEALTH_SYNC_NONE_DOMAIN    0xFFu

#define L2_HEALTH_FLAG_HAS_HR      (1u << 0)

#define HEALTH_TODAY_POLICY_DEFAULT_INTERVAL_MIN 1u
#define HEALTH_TODAY_POLICY_MAX_INTERVAL_MIN     1440u
#define HEALTH_DEVICE_INFO_WIDTH                 360u
#define HEALTH_DEVICE_INFO_HEIGHT                360u
#define HEALTH_DEVICE_INFO_JPEG_MAX_BYTES        40960u
#define HEALTH_DEVICE_INFO_JPEG_QUALITY          60u
/* bit0 projection only: this firmware has no QR pairing or CRC32 verifier. */
#define HEALTH_DEVICE_INFO_FEATURES              0x01u
#define HEALTH_DEVICE_INFO_CHUNK_MAX             2048u
#define HEALTH_DEVICE_INFO_FPS                   1u

typedef struct
{
    uint8_t enabled;       /* 0 disabled; 1 enabled */
    uint8_t start_hour;
    uint8_t start_minute;
    uint8_t end_hour;
    uint8_t end_minute;
    uint16_t interval_min;
} health_today_policy_t;

typedef struct
{
    uint8_t req_key;                /* 0x05 request key */
    uint8_t data_key;               /* 0x05 data key */
    app_health_domain_t domain;
    uint8_t record_size;            /* as read from app_health */
    uint8_t wire_size;
} health_domain_desc_t;

static const health_domain_desc_t s_domain_desc[HEALTH_SYNC_DOMAIN_COUNT] =
{
    {
        WATCH_L2_HEALTH_KEY_ACTIVITY_REQ,
        WATCH_L2_HEALTH_KEY_ACTIVITY,
        APP_HEALTH_DOMAIN_PEDO,
        sizeof(health_pedo_record_t),
        sizeof(health_pedo_record_t),
    },
    {
        WATCH_L2_HEALTH_KEY_SLEEP_REQ,
        WATCH_L2_HEALTH_KEY_SLEEP,
        APP_HEALTH_DOMAIN_SLEEP,
        sizeof(health_sleep_record_t),
        sizeof(health_sleep_record_t),
    },
    {
        WATCH_L2_HEALTH_KEY_HR_REQ,
        WATCH_L2_HEALTH_KEY_HR,
        APP_HEALTH_DOMAIN_HR,
        sizeof(health_hr_record_t),
        sizeof(health_hr_record_t),
    },
    {
        WATCH_L2_HEALTH_KEY_SPO2_REQ,
        WATCH_L2_HEALTH_KEY_SPO2,
        APP_HEALTH_DOMAIN_SPO2,
        sizeof(health_spo2_record_t),
        sizeof(health_spo2_record_t),
    },
    {
        WATCH_L2_HEALTH_KEY_WORKOUT_REQ,
        WATCH_L2_HEALTH_KEY_WORKOUT,
        APP_HEALTH_DOMAIN_WORKOUT,
        sizeof(app_workout_record_t),
        HEALTH_SYNC_WORKOUT_WIRE,
    },
};

static posix_fd_t s_rtc_fd = POSIX_FD_NULL;
static health_today_policy_t s_today_policy =
{
    .enabled = 1u,
    .start_hour = 0u,
    .start_minute = 0u,
    .end_hour = 0u,
    .end_minute = 0u,
    .interval_min = HEALTH_TODAY_POLICY_DEFAULT_INTERVAL_MIN,
};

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

/* Multi-domain sync session state. */
static watch_l2_health_sync_state_t  s_sync_state;
static watch_l2_health_sync_reason_t s_sync_reason;
static bool     s_sync_retryable;
static uint8_t  s_sync_mask;
static uint32_t s_domain_pending[HEALTH_SYNC_DOMAIN_COUNT];
static uint32_t s_domain_read[HEALTH_SYNC_DOMAIN_COUNT];
static uint32_t s_domain_sent[HEALTH_SYNC_DOMAIN_COUNT];
static uint32_t s_domain_transfer_first[HEALTH_SYNC_DOMAIN_COUNT];
static uint32_t s_domain_transfer_last[HEALTH_SYNC_DOMAIN_COUNT];
static uint32_t s_sync_pending_total;
static uint32_t s_sync_sent_total;
static uint8_t  s_count_index;
static uint8_t  s_read_index;
static uint8_t  s_commit_index;
static uint8_t  s_page_domain;
static uint16_t s_page_pos;
static uint8_t  s_page_count;
static uint8_t  s_page[HEALTH_SYNC_PAGE_MAX];
static bool     s_sync_failed;
static bool     s_commit_ready;
static bool     s_commit_failed;
static uint32_t s_wait_ack_ms;
static uint8_t  s_ack_generation;
static void    *s_ack_timer;
static bool     s_ble_connected;

/* Requests waiting for EVT_HEALTH_DATA_RSP, in publish order. The response
 * carries no request tag, so a small FIFO keeps a timer push and a phone
 * query from overwriting each other when they land in the same window. */
#define TODAY_PENDING_MAX 4u
static uint32_t s_today_pending_ts[TODAY_PENDING_MAX];
static uint8_t  s_today_pending_head;
static uint8_t  s_today_pending_count;

bool watch_l2_health_sync_is_active(void)
{
    return s_sync_state != WATCH_L2_HEALTH_SYNC_IDLE;
}

static bool health_send(uint8_t key, const uint8_t *val, uint16_t val_len)
{
    uint8_t buf[2u + 3u + HEALTH_SYNC_PAGE_MAX];
    uint16_t pos = 0;

    if ((uint32_t)val_len > HEALTH_SYNC_PAGE_MAX)
    {
        return false;
    }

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

static void today_policy_copy(health_today_policy_t *out)
{
    const uint32_t lock = os_lock();
    *out = s_today_policy;
    os_unlock(lock);
}

static void today_policy_pack(uint8_t out[WATCH_L2_HEALTH_TODAY_POLICY_LEN],
                              const health_today_policy_t *policy)
{
    out[0] = policy->enabled;
    out[1] = policy->start_hour;
    out[2] = policy->start_minute;
    out[3] = policy->end_hour;
    out[4] = policy->end_minute;
    put_u16(&out[5], policy->interval_min);
}

static bool today_policy_from_raw(const uint8_t raw[WATCH_L2_HEALTH_TODAY_POLICY_LEN],
                                  health_today_policy_t *out)
{
    if (raw[0] > 1u || raw[1] > 23u || raw[2] > 59u ||
        raw[3] > 23u || raw[4] > 59u)
    {
        return false;
    }
    const uint16_t interval = ((uint16_t)raw[5] << 8) | raw[6];
    if (interval < 1u || interval > HEALTH_TODAY_POLICY_MAX_INTERVAL_MIN)
    {
        return false;
    }

    out->enabled = raw[0];
    out->start_hour = raw[1];
    out->start_minute = raw[2];
    out->end_hour = raw[3];
    out->end_minute = raw[4];
    out->interval_min = interval;
    return true;
}

static bool send_today_policy_response(uint8_t result)
{
    enum { POLICY_RSP_VALUE_LEN = 1u + WATCH_L2_HEALTH_TODAY_POLICY_LEN };
    health_today_policy_t policy;
    uint8_t value[POLICY_RSP_VALUE_LEN];

    today_policy_copy(&policy);
    value[0] = result;
    today_policy_pack(&value[1], &policy);
    return health_send(WATCH_L2_HEALTH_KEY_TODAY_POLICY_RSP,
                       value, (uint16_t)sizeof(value));
}

static void handle_today_policy(const watch_l2_kv_t *kv)
{
    if (kv->val_len == 0u)
    {
        (void)send_today_policy_response(0u);
        return;
    }

    health_today_policy_t policy;
    if (kv->val_len != WATCH_L2_HEALTH_TODAY_POLICY_LEN ||
        !today_policy_from_raw(kv->val, &policy))
    {
        HONEY_PROTOCOL_LOG("L2 HEALTH invalid today policy len=%u",
                           (unsigned)kv->val_len);
        (void)send_today_policy_response(1u);
        return;
    }

    const uint32_t lock = os_lock();
    s_today_policy = policy;
    os_unlock(lock);
    (void)send_today_policy_response(0u);
}

static bool today_policy_allows_push(uint32_t boundary)
{
    health_today_policy_t policy;
    today_policy_copy(&policy);
    if (!policy.enabled || boundary == 0u)
    {
        return false;
    }

    const time_t when = (time_t)boundary;
    struct tm calendar;
    if (gmtime_r(&when, &calendar) == NULL)
    {
        return false;
    }

    const uint16_t now_min = (uint16_t)calendar.tm_hour * 60u +
                             (uint16_t)calendar.tm_min;
    const uint16_t start_min = (uint16_t)policy.start_hour * 60u +
                               policy.start_minute;
    const uint16_t end_min = (uint16_t)policy.end_hour * 60u +
                             policy.end_minute;
    uint16_t elapsed;

    if (start_min == end_min)
    {
        /* Equal start/end means all day, anchored at midnight. */
        elapsed = now_min;
    }
    else if (start_min < end_min)
    {
        if (now_min < start_min || now_min >= end_min)
        {
            return false;
        }
        elapsed = (uint16_t)(now_min - start_min);
    }
    else
    {
        /* The window crosses midnight. */
        if (now_min < end_min)
        {
            elapsed = (uint16_t)(1440u - start_min + now_min);
        }
        else if (now_min >= start_min)
        {
            elapsed = (uint16_t)(now_min - start_min);
        }
        else
        {
            return false;
        }
    }
    return (elapsed % policy.interval_min) == 0u;
}

static bool send_device_capabilities(void)
{
    uint8_t value[34];
    uint16_t pos = 0u;

    value[pos++] = 0x01u;
    put_u16(&value[pos], 4u);
    pos += 2u;
    put_u16(&value[pos], HEALTH_DEVICE_INFO_WIDTH);
    pos += 2u;
    put_u16(&value[pos], HEALTH_DEVICE_INFO_HEIGHT);
    pos += 2u;

    value[pos++] = 0x02u;
    put_u16(&value[pos], 4u);
    pos += 2u;
    put_u32(&value[pos], HEALTH_DEVICE_INFO_JPEG_MAX_BYTES);
    pos += 4u;

    value[pos++] = 0x03u;
    put_u16(&value[pos], 1u);
    pos += 2u;
    value[pos++] = HEALTH_DEVICE_INFO_JPEG_QUALITY;

    value[pos++] = 0x04u;
    put_u16(&value[pos], 4u);
    pos += 2u;
    put_u32(&value[pos], HEALTH_DEVICE_INFO_FEATURES);
    pos += 4u;

    value[pos++] = 0x05u;
    put_u16(&value[pos], 2u);
    pos += 2u;
    put_u16(&value[pos], HEALTH_DEVICE_INFO_CHUNK_MAX);
    pos += 2u;

    value[pos++] = 0x06u;
    put_u16(&value[pos], 1u);
    pos += 2u;
    value[pos++] = HEALTH_DEVICE_INFO_FPS;

    return health_send(WATCH_L2_HEALTH_KEY_DEVICE_INFO, value, pos);
}

static bool send_sync_end(uint8_t result, uint32_t actual_count)
{
    uint8_t value[5];
    value[0] = result;
    put_u32(&value[1], actual_count);
    return health_send(WATCH_L2_HEALTH_KEY_SYNC_END, value, sizeof(value));
}

static bool health_req(uint8_t op, app_health_domain_t domain)
{
    const uint8_t req[2] = { op, (uint8_t)domain };
    return app_event_publish(EVT_HEALTH_DATA_REQ, req, sizeof(req)) == 0;
}

static void publish_sync_status(void)
{
    const uint8_t state = (uint8_t)s_sync_state;
    (void)app_event_publish(EVT_HEALTH_SYNC_STATUS, &state, sizeof(state));
}

static void sync_reset_uncommitted(void)
{
    (void)health_req(EVT_HEALTH_OP_RESET, APP_HEALTH_DOMAIN_PEDO);
}

static void on_ack_timer_cb(void *timer)
{
    (void)timer;
    const uint8_t generation = s_ack_generation;
    (void)app_event_publish_isr(EVT_HEALTH_SYNC_TIMEOUT,
                                &generation, sizeof(generation));
}

static bool ack_timer_start(void)
{
    bool ok;
    if (s_ack_timer == NULL)
    {
        ok = os_timer_create(&s_ack_timer, "hlthAck",
                             HEALTH_SYNC_ACK_TIMER_ID,
                             HEALTH_SYNC_ACK_TIMEOUT_MS, false,
                             on_ack_timer_cb);
        if (ok)
        {
            ok = os_timer_start(&s_ack_timer);
        }
    }
    else
    {
        ok = os_timer_restart(&s_ack_timer, HEALTH_SYNC_ACK_TIMEOUT_MS);
    }
    return ok;
}

static void ack_timer_stop(void)
{
    if (s_ack_timer != NULL)
    {
        (void)os_timer_stop(&s_ack_timer);
    }
}

static void sync_set_idle(watch_l2_health_sync_reason_t reason, bool retryable,
                          bool reset_uncommitted)
{
    ack_timer_stop();
    if (reset_uncommitted)
    {
        sync_reset_uncommitted();
    }
    s_sync_state = WATCH_L2_HEALTH_SYNC_IDLE;
    s_commit_ready = false;
    s_sync_reason = reason;
    s_sync_retryable = retryable;
    publish_sync_status();
}

static void sync_finish_with_error(watch_l2_health_sync_reason_t reason)
{
    (void)send_sync_end(0x03u, s_sync_sent_total);
    HONEY_PROTOCOL_LOG("L2 HEALTH sync failed reason=%u sent=%u total=%u",
                       (unsigned)reason, (unsigned)s_sync_sent_total,
                       (unsigned)s_sync_pending_total);
    sync_set_idle(reason, true, true);
}

static void sync_wait_ack_success(void)
{
    if (!send_sync_end(0x00u, s_sync_sent_total))
    {
        HONEY_PROTOCOL_LOG("L2 HEALTH sync-end send failed");
        sync_set_idle(WATCH_L2_HEALTH_SYNC_REASON_SEND_FAILED, true, true);
        return;
    }

    s_commit_ready = true;
    s_wait_ack_ms = (uint32_t)os_sys_time_get();
    s_ack_generation++;
    if (s_ack_generation == 0u)
    {
        s_ack_generation = 1u;
    }
    s_sync_state = WATCH_L2_HEALTH_SYNC_WAIT_ACK;
    if (!ack_timer_start())
    {
        HONEY_PROTOCOL_LOG("L2 HEALTH ack timer start failed");
    }
    HONEY_PROTOCOL_LOG("L2 HEALTH sync 0x41 sent total=%u, waiting 0x42",
                       (unsigned)s_sync_sent_total);
    publish_sync_status();
}

static int next_selected_domain(int from)
{
    for (int i = from; i < HEALTH_SYNC_DOMAIN_COUNT; i++)
    {
        if ((s_sync_mask & (1u << i)) != 0u)
        {
            return i;
        }
    }
    return -1;
}

static int next_unread_domain(int from)
{
    for (int i = from; i < HEALTH_SYNC_DOMAIN_COUNT; i++)
    {
        if ((s_sync_mask & (1u << i)) != 0u &&
            s_domain_read[i] < s_domain_pending[i])
        {
            return i;
        }
    }
    return -1;
}

static bool health_flush_page(void)
{
    if (s_page_count == 0u)
    {
        return true;
    }
    if (s_page_domain >= HEALTH_SYNC_DOMAIN_COUNT)
    {
        return false;
    }

    const health_domain_desc_t *desc = &s_domain_desc[s_page_domain];
    s_page[0] = desc->wire_size;
    put_u16(&s_page[1], s_page_count);
    const bool ok = health_send(desc->data_key, s_page, s_page_pos);
    if (!ok)
    {
        APP_LOGE("HEALTH page send failed domain=%u sent=%u total=%u",
                 (unsigned)desc->data_key, (unsigned)s_sync_sent_total,
                 (unsigned)s_sync_pending_total);
        return false;
    }
    s_domain_sent[s_page_domain] += s_page_count;
    s_sync_sent_total += s_page_count;
    s_page_pos = 3u;
    s_page_count = 0u;
    s_page_domain = HEALTH_SYNC_NONE_DOMAIN;
    return true;
}

static uint32_t get_le24(const uint8_t in[3])
{
    return (uint32_t)in[0] | ((uint32_t)in[1] << 8) | ((uint32_t)in[2] << 16);
}

/* 0x05 0x2A and 0x11 0x64 share this layout; missing values are all ones. */
uint16_t watch_l2_health_encode_workout(const app_workout_record_t *record,
                                        uint8_t *out)
{
    const uint32_t steps = get_le24(record->steps);
    const uint32_t distance = get_le24(record->distance_m);

    put_u32(&out[0], record->start_ts);
    put_u32(&out[4], record->start_ts);
    put_u32(&out[8], record->start_ts + record->total_s);
    out[12] = record->mode;
    put_u16(&out[13], record->active_s);
    put_u16(&out[15], record->total_s);
    put_u32(&out[17], steps == APP_WORKOUT_MISSING_U24 ? UINT32_MAX : steps);
    put_u32(&out[21],
            distance == APP_WORKOUT_MISSING_U24 ? UINT32_MAX : distance);
    put_u32(&out[25], record->calories_dkcal == APP_WORKOUT_MISSING_U16
            ? UINT32_MAX : record->calories_dkcal);
    out[29] = record->hr_avg == 0u ? 0xFFu : record->hr_avg;
    out[30] = 0u; /* detail_flags: no sample track */
    return HEALTH_SYNC_WORKOUT_WIRE;
}

static uint16_t health_encode_record(uint8_t domain_idx, uint8_t *out,
                                     const uint8_t *raw)
{
    switch (domain_idx)
    {
    case WATCH_L2_HEALTH_DOMAIN_ACTIVITY:
        {
            health_pedo_record_t record;
            memcpy(&record, raw, sizeof(record));
            uint16_t pos = 0;
            put_u32(&out[pos], record.ts);
            pos += 4u;
            put_u16(&out[pos], record.steps);
            pos += 2u;
            put_u16(&out[pos], record.distance_m);
            pos += 2u;
            put_u16(&out[pos], record.calories_dkcal);
            pos += 2u;
            out[pos++] = (record.flags & L2_HEALTH_FLAG_HAS_HR)
                             ? record.hr_avg
                             : 0u;
            out[pos++] = record.bucket_min;
            out[pos++] = record.mode;
            out[pos++] = record.flags;
            put_u32(&out[pos], record.reserved);
            pos += 4u;
            return pos;
        }
    case WATCH_L2_HEALTH_DOMAIN_SLEEP:
        {
            health_sleep_record_t record;
            memcpy(&record, raw, sizeof(record));
            put_u32(&out[0], record.ts);
            out[4] = record.state;
            out[5] = record.flags;
            out[6] = 0u;
            out[7] = 0u;
            return 8u;
        }
    case WATCH_L2_HEALTH_DOMAIN_HR:
        {
            health_hr_record_t record;
            memcpy(&record, raw, sizeof(record));
            put_u32(&out[0], record.ts);
            out[4] = record.bpm;
            return 5u;
        }
    case WATCH_L2_HEALTH_DOMAIN_SPO2:
        {
            health_spo2_record_t record;
            memcpy(&record, raw, sizeof(record));
            put_u32(&out[0], record.ts);
            out[4] = record.current_pct;
            out[5] = record.max_pct;
            out[6] = record.min_pct;
            return 7u;
        }
    case WATCH_L2_HEALTH_DOMAIN_WORKOUT:
        {
            app_workout_record_t record;
            memcpy(&record, raw, sizeof(record));
            return watch_l2_health_encode_workout(&record, out);
        }
    default:
        return 0u;
    }
}

static void sync_read_advance(void)
{
    if (s_sync_state != WATCH_L2_HEALTH_SYNC_TRANSFERRING)
    {
        return;
    }

    const int idx = next_unread_domain(s_read_index);
    if (idx < 0)
    {
        if (!health_flush_page())
        {
            sync_set_idle(WATCH_L2_HEALTH_SYNC_REASON_SEND_FAILED, true, true);
            return;
        }
        if (s_sync_failed)
        {
            sync_finish_with_error(WATCH_L2_HEALTH_SYNC_REASON_READ_FAILED);
        }
        else
        {
            sync_wait_ack_success();
        }
        return;
    }

    if (s_page_count > 0u &&
        (s_page_domain != (uint8_t)idx ||
         s_page_count >= WATCH_L2_HEALTH_RECS_MAX ||
         s_page_pos + s_domain_desc[idx].wire_size > HEALTH_SYNC_PAGE_MAX))
    {
        if (!health_flush_page())
        {
            sync_set_idle(WATCH_L2_HEALTH_SYNC_REASON_SEND_FAILED, true, true);
            return;
        }
    }

    s_read_index = (uint8_t)idx;
    if (!health_req(EVT_HEALTH_OP_NEXT, s_domain_desc[idx].domain))
    {
        sync_set_idle(WATCH_L2_HEALTH_SYNC_REASON_SEND_FAILED, true, true);
    }
}

static void send_sync_start(void)
{
    uint8_t value[HEALTH_SYNC_DOMAIN_COUNT * 3u];
    uint16_t len = 0u;

    for (uint8_t i = 0u; i < HEALTH_SYNC_DOMAIN_COUNT; i++)
    {
        if ((s_sync_mask & (1u << i)) == 0u || s_domain_pending[i] == 0u)
        {
            continue;
        }
        value[len++] = s_domain_desc[i].req_key;
        put_u16(&value[len], (uint16_t)s_domain_pending[i]);
        len += 2u;
    }

    if (!health_send(WATCH_L2_HEALTH_KEY_SYNC_START,
                     len == 0u ? NULL : value, len))
    {
        HONEY_PROTOCOL_LOG("L2 HEALTH sync-start send failed");
        sync_set_idle(WATCH_L2_HEALTH_SYNC_REASON_SEND_FAILED, true, true);
        return;
    }

    if (s_sync_pending_total == 0u)
    {
        sync_wait_ack_success();
        return;
    }

    s_sync_state = WATCH_L2_HEALTH_SYNC_TRANSFERRING;
    s_page_domain = HEALTH_SYNC_NONE_DOMAIN;
    const int first = next_unread_domain(0);
    s_read_index = (first < 0) ? 0u : (uint8_t)first;
    publish_sync_status();
    sync_read_advance();
}

static void request_next_count(void)
{
    const int idx = next_selected_domain(s_count_index);
    if (idx < 0)
    {
        send_sync_start();
        return;
    }
    s_count_index = (uint8_t)idx;
    if (!health_req(EVT_HEALTH_OP_COUNT, s_domain_desc[idx].domain))
    {
        HONEY_PROTOCOL_LOG("L2 HEALTH count request publish failed");
        sync_set_idle(WATCH_L2_HEALTH_SYNC_REASON_SEND_FAILED, true, true);
    }
}

static void start_history_sync(uint8_t mask)
{
    if (s_sync_state != WATCH_L2_HEALTH_SYNC_IDLE)
    {
        HONEY_PROTOCOL_LOG("L2 HEALTH sync already active, discard request");
        return;
    }

    s_sync_mask = mask;
    s_sync_reason = WATCH_L2_HEALTH_SYNC_REASON_NONE;
    s_sync_retryable = false;
    s_sync_failed = false;
    s_commit_ready = false;
    s_commit_failed = false;
    s_sync_pending_total = 0u;
    s_sync_sent_total = 0u;
    s_count_index = 0u;
    s_read_index = 0u;
    s_commit_index = 0u;
    s_page_domain = HEALTH_SYNC_NONE_DOMAIN;
    s_page_pos = 3u;
    s_page_count = 0u;
    for (uint8_t i = 0u; i < HEALTH_SYNC_DOMAIN_COUNT; i++)
    {
        s_domain_pending[i] = 0u;
        s_domain_read[i] = 0u;
        s_domain_sent[i] = 0u;
        s_domain_transfer_first[i] = 0u;
        s_domain_transfer_last[i] = 0u;
    }

    s_sync_state = WATCH_L2_HEALTH_SYNC_COUNTING;
    publish_sync_status();
    if (!health_req(EVT_HEALTH_OP_RESET, APP_HEALTH_DOMAIN_PEDO))
    {
        HONEY_PROTOCOL_LOG("L2 HEALTH reset request publish failed");
        sync_set_idle(WATCH_L2_HEALTH_SYNC_REASON_SEND_FAILED, true, false);
        return;
    }
    request_next_count();
}

static void commit_next(void)
{
    int idx = -1;
    for (int i = s_commit_index; i < HEALTH_SYNC_DOMAIN_COUNT; i++)
    {
        if ((s_sync_mask & (1u << i)) != 0u && s_domain_sent[i] > 0u)
        {
            idx = i;
            break;
        }
    }

    if (idx < 0)
    {
        const bool failed = s_commit_failed;
        s_sync_state = WATCH_L2_HEALTH_SYNC_IDLE;
        s_sync_reason = failed
                            ? WATCH_L2_HEALTH_SYNC_REASON_COMMIT_FAILED
                            : WATCH_L2_HEALTH_SYNC_REASON_NONE;
        s_sync_retryable = failed;
        HONEY_PROTOCOL_LOG("L2 HEALTH sync commit %s",
                           failed ? "failed" : "done");
        if (!failed)
        {
            watch_l2_health_sync_overview_t ov;
            if (watch_l2_health_get_sync_overview(&ov))
            {
                HONEY_PROTOCOL_LOG(
                    "L2 HEALTH overview: pedo[%u/%u/%u] sleep[%u/%u/%u] hr[%u/%u/%u] spo2[%u/%u/%u] (pending/confirmed/last)",
                    (unsigned)ov.domain[0].pending_count,
                    (unsigned)ov.domain[0].confirmed_ts,
                    (unsigned)ov.domain[0].last_success_ts,
                    (unsigned)ov.domain[1].pending_count,
                    (unsigned)ov.domain[1].confirmed_ts,
                    (unsigned)ov.domain[1].last_success_ts,
                    (unsigned)ov.domain[2].pending_count,
                    (unsigned)ov.domain[2].confirmed_ts,
                    (unsigned)ov.domain[2].last_success_ts,
                    (unsigned)ov.domain[3].pending_count,
                    (unsigned)ov.domain[3].confirmed_ts,
                    (unsigned)ov.domain[3].last_success_ts);
            }
        }
        publish_sync_status();
        return;
    }

    s_commit_index = (uint8_t)idx;
    if (!health_req(EVT_HEALTH_OP_COMMIT, s_domain_desc[idx].domain))
    {
        HONEY_PROTOCOL_LOG("L2 HEALTH commit request publish failed");
        s_commit_failed = true;
        s_commit_index++;
        commit_next();
    }
}

static void handle_sync_ack(void)
{
    if (s_sync_state != WATCH_L2_HEALTH_SYNC_WAIT_ACK || !s_commit_ready)
    {
        HONEY_PROTOCOL_LOG("L2 HEALTH unexpected 0x42 ignored");
        return;
    }

    ack_timer_stop();
    s_commit_ready = false;
    s_commit_failed = false;
    s_commit_index = 0u;
    s_sync_state = WATCH_L2_HEALTH_SYNC_COMMITTING;
    HONEY_PROTOCOL_LOG("L2 HEALTH phone acknowledged, committing domains");
    publish_sync_status();
    commit_next();
}

static void force_ack_timeout(void)
{
    HONEY_PROTOCOL_LOG("L2 HEALTH await 0x42 timed out, resume from watermark");
    sync_set_idle(WATCH_L2_HEALTH_SYNC_REASON_ACK_TIMEOUT, true, true);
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

    if (!health_req(EVT_HEALTH_OP_TODAY, APP_HEALTH_DOMAIN_PEDO))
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
    case EVT_HEALTH_OP_RESET:
        break;

    case EVT_HEALTH_OP_COUNT:
        if (s_sync_state != WATCH_L2_HEALTH_SYNC_COUNTING ||
            s_count_index >= HEALTH_SYNC_DOMAIN_COUNT)
        {
            return;
        }
        if (status != 0)
        {
            HONEY_PROTOCOL_LOG("L2 HEALTH pending count failed rc=%d",
                               (int)status);
            sync_finish_with_error(WATCH_L2_HEALTH_SYNC_REASON_READ_FAILED);
            return;
        }
        {
            const uint32_t clamped = (count > UINT16_MAX) ? UINT16_MAX : count;
            s_domain_pending[s_count_index] = clamped;
            s_sync_pending_total += clamped;
            s_count_index++;
            request_next_count();
        }
        break;

    case EVT_HEALTH_OP_NEXT:
        if (s_sync_state != WATCH_L2_HEALTH_SYNC_TRANSFERRING ||
            s_read_index >= HEALTH_SYNC_DOMAIN_COUNT)
        {
            return;
        }
        {
            const uint8_t idx = s_read_index;
            const uint8_t expected = s_domain_desc[idx].record_size;
            if (status < 0)
            {
                HONEY_PROTOCOL_LOG("L2 HEALTH history read failed rc=%d domain=%u",
                                   (int)status, (unsigned)idx);
                s_sync_failed = true;
                s_domain_read[idx] = s_domain_pending[idx];
            }
            else if (status == 0)
            {
                /* Snapshot ended early; finish the session at the current page. */
                s_domain_read[idx] = s_domain_pending[idx];
            }
            else if (data_len != expected)
            {
                HONEY_PROTOCOL_LOG("L2 HEALTH record size mismatch domain=%u got=%u want=%u",
                                   (unsigned)idx, (unsigned)data_len,
                                   (unsigned)expected);
                s_sync_failed = true;
                s_domain_read[idx] = s_domain_pending[idx];
            }
            else
            {
                if (s_page_count == 0u)
                {
                    s_page_domain = idx;
                    s_page_pos = 3u;
                }
                else if (s_page_domain != idx)
                {
                    if (!health_flush_page())
                    {
                        sync_set_idle(WATCH_L2_HEALTH_SYNC_REASON_SEND_FAILED,
                                      true, true);
                        return;
                    }
                    s_page_domain = idx;
                    s_page_pos = 3u;
                }

                uint32_t ts = 0u;
                memcpy(&ts, &rsp[8], sizeof(ts));
                if (s_domain_transfer_first[idx] == 0u && ts != 0u)
                {
                    s_domain_transfer_first[idx] = ts;
                }
                if (ts != 0u)
                {
                    s_domain_transfer_last[idx] = ts;
                }

                const uint16_t encoded =
                    health_encode_record(idx, &s_page[s_page_pos], &rsp[8]);
                if (encoded != s_domain_desc[idx].wire_size)
                {
                    s_sync_failed = true;
                    s_domain_read[idx] = s_domain_pending[idx];
                }
                else
                {
                    s_page_pos += encoded;
                    s_page_count++;
                    s_domain_read[idx]++;
                }
            }
            sync_read_advance();
        }
        break;

    case EVT_HEALTH_OP_COMMIT:
        if (s_sync_state != WATCH_L2_HEALTH_SYNC_COMMITTING)
        {
            HONEY_PROTOCOL_LOG("L2 HEALTH stale commit response ignored rc=%d",
                               (int)status);
            return;
        }
        if (status != 0)
        {
            s_commit_failed = true;
            HONEY_PROTOCOL_LOG("L2 HEALTH commit failed domain=%u rc=%d",
                               (unsigned)s_commit_index, (int)status);
        }
        s_commit_index++;
        commit_next();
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
            if (!health_send(WATCH_L2_HEALTH_KEY_TODAY_DATA, value,
                             sizeof(value)))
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

    default:
        break;
    }
}

static uint8_t mask_for_request(uint8_t key)
{
    if (key == WATCH_L2_HEALTH_KEY_REQUEST_ALL)
    {
        return (uint8_t)((1u << HEALTH_SYNC_DOMAIN_COUNT) - 1u);
    }
    for (uint8_t i = 0u; i < HEALTH_SYNC_DOMAIN_COUNT; i++)
    {
        if (s_domain_desc[i].req_key == key)
        {
            return (uint8_t)(1u << i);
        }
    }
    return 0u;
}

static void handle_history_request(const watch_l2_kv_t *kv)
{
    if (kv->val_len != 0u)
    {
        HONEY_PROTOCOL_LOG("L2 HEALTH bad request len=%u",
                           (unsigned)kv->val_len);
        (void)send_sync_end(0x04u, 0u);
        return;
    }

    if (s_sync_state != WATCH_L2_HEALTH_SYNC_IDLE)
    {
        if (s_sync_state == WATCH_L2_HEALTH_SYNC_WAIT_ACK &&
            (uint32_t)((uint32_t)os_sys_time_get() - s_wait_ack_ms) >=
                HEALTH_SYNC_ACK_TIMEOUT_MS)
        {
            force_ack_timeout();
        }
        else
        {
            HONEY_PROTOCOL_LOG("L2 HEALTH busy, reject request");
            (void)send_sync_end(0x02u, 0u);
            return;
        }
    }

    start_history_sync(mask_for_request(kv->key));
}

/* HoneyProtocol 0x05 rule 4: only while connected; missed pushes are not
 * backfilled. 0x62/0x63 changes the in-RAM schedule for later ticks. */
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
    if (!today_policy_allows_push(boundary))
    {
        return;
    }
    send_today_data(boundary);
}

static void on_sync_timeout_event(app_event_id_t id, const void *payload,
                                  size_t len, void *user)
{
    (void)id;
    (void)user;
    if (payload == NULL || len < sizeof(uint8_t))
    {
        return;
    }
    const uint8_t generation = *(const uint8_t *)payload;
    if (s_sync_state != WATCH_L2_HEALTH_SYNC_WAIT_ACK ||
        generation != s_ack_generation ||
        (uint32_t)((uint32_t)os_sys_time_get() - s_wait_ack_ms) <
            HEALTH_SYNC_ACK_TIMEOUT_MS)
    {
        return;
    }
    force_ack_timeout();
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

        if (kv->key <= 0x0Au)
        {
            handle_history_request(kv);
            continue;
        }

        if (kv->key == WATCH_L2_HEALTH_KEY_DEVICE_INFO_REQ)
        {
            if (kv->val_len == 0u)
            {
                (void)send_device_capabilities();
            }
            else
            {
                HONEY_PROTOCOL_LOG("L2 HEALTH device-info bad len=%u",
                                   (unsigned)kv->val_len);
            }
            continue;
        }

        switch (kv->key)
        {
        case WATCH_L2_HEALTH_KEY_SYNC_ACK:
            if (kv->val_len == 0u)
            {
                handle_sync_ack();
            }
            else
            {
                HONEY_PROTOCOL_LOG("L2 HEALTH ack bad len=%u",
                                   (unsigned)kv->val_len);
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
        case WATCH_L2_HEALTH_KEY_TODAY_POLICY_REQ:
            handle_today_policy(kv);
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
    s_ble_connected = false;

    /* A local commit after 0x42 is not cancelled by link loss; every other
     * active state is interrupted and must resume from the confirmed
     * watermark on the next connection. */
    if (s_sync_state != WATCH_L2_HEALTH_SYNC_IDLE &&
        s_sync_state != WATCH_L2_HEALTH_SYNC_COMMITTING)
    {
        HONEY_PROTOCOL_LOG("L2 HEALTH sync interrupted by disconnect state=%u",
                           (unsigned)s_sync_state);
        sync_set_idle(WATCH_L2_HEALTH_SYNC_REASON_DISCONNECTED, true, true);
    }

    const uint32_t key = os_lock();
    s_today_pending_head = 0u;
    s_today_pending_count = 0u;
    os_unlock(key);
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

bool watch_l2_health_get_sync_overview(watch_l2_health_sync_overview_t *out)
{
    if (out == NULL)
    {
        return false;
    }
    memset(out, 0, sizeof(*out));

    uint32_t key = os_lock();
    const watch_l2_health_sync_state_t state = s_sync_state;
    const watch_l2_health_sync_reason_t reason = s_sync_reason;
    const bool retryable = s_sync_retryable;
    const uint32_t total = s_sync_pending_total;
    const uint32_t sent = s_sync_sent_total;
    const uint8_t mask = s_sync_mask;
    uint32_t transfer_first[HEALTH_SYNC_DOMAIN_COUNT];
    uint32_t transfer_last[HEALTH_SYNC_DOMAIN_COUNT];
    uint32_t domain_sent[HEALTH_SYNC_DOMAIN_COUNT];
    for (uint8_t i = 0u; i < HEALTH_SYNC_DOMAIN_COUNT; i++)
    {
        transfer_first[i] = s_domain_transfer_first[i];
        transfer_last[i] = s_domain_transfer_last[i];
        domain_sent[i] = s_domain_sent[i];
    }
    os_unlock(key);

    out->state = state;
    out->reason = reason;
    out->retryable = retryable;
    out->session_total = total;
    out->session_sent = sent;

    for (uint8_t i = 0u; i < HEALTH_SYNC_DOMAIN_COUNT; i++)
    {
        health_domain_overview_t db_ov;
        if (app_health_history_get_domain_overview(s_domain_desc[i].domain,
                                                   &db_ov) == 0)
        {
            out->domain[i].retained_first_ts = db_ov.retained_first_ts;
            out->domain[i].retained_last_ts = db_ov.retained_last_ts;
            out->domain[i].confirmed_ts = db_ov.confirmed_ts;
            out->domain[i].resume_ts = db_ov.first_pending_ts;
            out->domain[i].pending_count = db_ov.pending_count;
            out->domain[i].last_success_ts = db_ov.last_success_ts;
            const bool waiting =
                (state == WATCH_L2_HEALTH_SYNC_WAIT_ACK ||
                 state == WATCH_L2_HEALTH_SYNC_COMMITTING) &&
                (mask & (1u << i)) != 0u && domain_sent[i] > 0u;
            out->domain[i].waiting_ack = waiting;
            const bool sleep_ok =
                (i == WATCH_L2_HEALTH_DOMAIN_SLEEP)
                    ? db_ov.whole_night_complete
                    : true;
            out->domain[i].complete =
                db_ov.pending_count == 0u && !waiting && sleep_ok;
        }
        out->domain[i].transfer_first_ts = transfer_first[i];
        out->domain[i].transfer_last_ts = transfer_last[i];
    }
    return true;
}

bool watch_l2_health_retry_sync(void)
{
    const uint32_t key = os_lock();
    if (s_sync_state != WATCH_L2_HEALTH_SYNC_IDLE || !s_sync_retryable)
    {
        os_unlock(key);
        return false;
    }
    s_sync_reason = WATCH_L2_HEALTH_SYNC_REASON_NONE;
    s_sync_retryable = false;
    os_unlock(key);
    HONEY_PROTOCOL_LOG("L2 HEALTH retry armed; next phone pull resumes");
    publish_sync_status();
    return true;
}

void watch_l2_health_register(void)
{
    watch_l2_register(WATCH_L2_CMD_HEALTH, on_cmd_health);
    (void)app_event_subscribe(EVT_BLE_CONNECTED, on_ble_connected, NULL);
    (void)app_event_subscribe(EVT_BLE_DISCONNECTED, on_ble_disconnected, NULL);
    (void)app_event_subscribe(EVT_TIME_TICK_1MIN, on_time_tick_1min, NULL);
    (void)app_event_subscribe(EVT_HEALTH_SYNC_TIMEOUT,
                              on_sync_timeout_event, NULL);
    if (app_event_subscribe(EVT_HEALTH_DATA_RSP, on_health_data_rsp, NULL) != 0)
    {
        HONEY_PROTOCOL_LOG("L2 HEALTH EVT_HEALTH_DATA_RSP subscribe failed");
    }
}
