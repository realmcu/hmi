/*
 * CMD 0x11 spot / real-time measurement, L2 version 0.
 *
 * Wire authority: HoneyProtocol docs/protocol/0x11-measurement.rst.
 *
 * Implemented here:
 *   - 0x01 query -> 0x02 7-byte session status
 *   - 0x03..0x07 heart-rate spot measurement (start, start response,
 *     stop, ~1 Hz realtime, result with the 5-byte HR record)
 *   - 0x0D..0x11 SpO2 spot measurement (start, start response, stop,
 *     ~1 Hz realtime, result with the 7-byte SpO2 record)
 *   - 0x26..0x2A continuous heart-rate monitoring (start, start response,
 *     stop, ~1 Hz realtime, result)
 *   - 0x60..0x6A workout control, forwarded to watch_l2_cmd_workout.c
 *
 * The underlying service is app_health's heart-rate / SpO2 spot acquisition.
 * A continuous HR session re-arms it every time the spot acquisition settles.
 */

#include "watch_l2_cmd_measure.h"
#include "watch_l2_cmd_workout.h"
#include "watch_l2.h"
#include "honey_protocol.h"
#include "honey_protocol_log.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_ble_ctrl.h"
#include "app_health.h"
#include "app_health_types.h"
#include "app_workout.h"

#include "posix.h"
#include "posix_port.h"
#include "ioctls/posix_ioctl_rtc.h"

#include <string.h>
#include <os_sched.h>
#include <os_sync.h>
#include <os_timer.h>

#define MEAS_VERSION            0x00u
#define MEAS_VALUE_MAX          8u
#define MEAS_FRAME_MAX          (2u + 3u + MEAS_VALUE_MAX)
#define MEAS_TICK_MS            1000u
#define MEAS_TICK_TIMER_ID      0x11u
/* The HR spot acquisition stops within 60 s; allow 75 s before forcing it. */
#define MEAS_SPOT_TIMEOUT_S     75u

typedef enum
{
    MEAS_KIND_NONE = 0,
    MEAS_KIND_HR_SPOT,
    MEAS_KIND_HR_REALTIME,
    MEAS_KIND_SPO2,
} measure_kind_t;

typedef struct
{
    bool active;
    uint8_t kind;
    uint8_t initiator;
    uint32_t start_ts;
    bool measuring_seen;
    uint16_t elapsed_s;
    void *tick_timer;
} measure_session_t;

static measure_session_t s_meas;
static posix_fd_t s_rtc_fd = POSIX_FD_NULL;

static uint32_t measure_wall_now(void)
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

static void put_u32(uint8_t *out, uint32_t value)
{
    out[0] = (uint8_t)(value >> 24);
    out[1] = (uint8_t)(value >> 16);
    out[2] = (uint8_t)(value >> 8);
    out[3] = (uint8_t)value;
}

static bool measure_send(uint8_t key, const uint8_t *value, uint8_t value_len)
{
    if (value == NULL || value_len > MEAS_VALUE_MAX)
    {
        return false;
    }
    if (!app_ble_ctrl_is_connected())
    {
        return false;
    }

    uint8_t frame[MEAS_FRAME_MAX];
    frame[0] = WATCH_L2_CMD_MEASURE;
    frame[1] = (uint8_t)(MEAS_VERSION << 4);
    frame[2] = key;
    frame[3] = 0x00u;
    frame[4] = value_len;
    memcpy(&frame[5], value, value_len);

    const bool ok = honey_protocol_send_with_ack(
        frame, (uint16_t)(5u + value_len));
    if (!ok)
    {
        HONEY_PROTOCOL_LOG("L2 MEAS key=0x%02x send failed",
                           (unsigned)key);
    }
    return ok;
}

/* -------------------------------------------------------------------------
 * Session state
 * ---------------------------------------------------------------------- */

static void meas_clear_locked(void)
{
    s_meas.active = false;
    s_meas.kind = MEAS_KIND_NONE;
    s_meas.initiator = WATCH_L2_MEAS_INITIATOR_PHONE;
    s_meas.start_ts = 0u;
    s_meas.measuring_seen = false;
    s_meas.elapsed_s = 0u;
}

static void meas_tick_stop(void)
{
    if (s_meas.tick_timer != NULL)
    {
        (void)os_timer_stop(&s_meas.tick_timer);
    }
}

static void meas_clear_all(void)
{
    const uint32_t lock = os_lock();
    meas_clear_locked();
    os_unlock(lock);
    meas_tick_stop();
}

static void on_meas_tick_timer(void *timer)
{
    (void)timer;
    (void)app_event_publish_isr(EVT_MEASURE_TICK, NULL, 0);
}

static void meas_tick_start(void)
{
    bool ok;
    if (s_meas.tick_timer == NULL)
    {
        ok = os_timer_create(&s_meas.tick_timer, "measTick",
                             MEAS_TICK_TIMER_ID, MEAS_TICK_MS, true,
                             on_meas_tick_timer);
        if (ok)
        {
            ok = os_timer_start(&s_meas.tick_timer);
        }
    }
    else
    {
        ok = os_timer_restart(&s_meas.tick_timer, MEAS_TICK_MS);
    }
    if (!ok)
    {
        HONEY_PROTOCOL_LOG("L2 MEAS tick timer start failed");
    }
}

static uint8_t result_from_status(app_health_reading_status_t status)
{
    switch (status)
    {
    case APP_HEALTH_READING_TIMEOUT:
        return WATCH_L2_MEAS_RESULT_TIMEOUT;
    case APP_HEALTH_READING_NOT_WORN:
        return WATCH_L2_MEAS_RESULT_NOT_WORN;
    case APP_HEALTH_READING_BAD_CONTACT:
        return WATCH_L2_MEAS_RESULT_BAD_CONTACT;
    case APP_HEALTH_READING_FAULT:
        return WATCH_L2_MEAS_RESULT_FAULT;
    case APP_HEALTH_READING_SUSPENDED:
        return WATCH_L2_MEAS_RESULT_SUSPENDED;
    case APP_HEALTH_READING_UNSUPPORTED:
        return WATCH_L2_MEAS_RESULT_UNSUPPORTED;
    default:
        return WATCH_L2_MEAS_RESULT_TIMEOUT;
    }
}

static uint8_t measure_type_for_kind(uint8_t kind)
{
    switch (kind)
    {
    case MEAS_KIND_HR_SPOT:
    case MEAS_KIND_HR_REALTIME:
        return WATCH_L2_MEAS_TYPE_HR;
    case MEAS_KIND_SPO2:
        return WATCH_L2_MEAS_TYPE_SPO2;
    default:
        return WATCH_L2_MEAS_TYPE_NONE;
    }
}

static void meas_finish_spot(void)
{
    uint8_t bpm = 0u;
    const bool valid = app_health_get_heart_rate(&bpm, NULL);
    const app_health_reading_status_t status =
        app_health_get_heart_rate_status();
    uint32_t age = 0u;
    const bool age_ok = app_health_get_heart_rate_age(&age);

    meas_clear_all();

    uint8_t value[6];
    if (valid)
    {
        const uint32_t now = measure_wall_now();
        uint32_t ts = 0u;
        if (age_ok && now >= age)
        {
            ts = now - age;
        }
        else if (now != 0u)
        {
            ts = now;
        }
        value[0] = WATCH_L2_MEAS_RESULT_OK;
        put_u32(&value[1], ts);
        value[5] = bpm;
        (void)measure_send(WATCH_L2_MEAS_HR_RESULT, value,
                           (uint8_t)sizeof(value));
    }
    else
    {
        value[0] = result_from_status(status);
        (void)measure_send(WATCH_L2_MEAS_HR_RESULT, value, 1u);
    }
}

static void meas_finish_realtime(uint8_t result)
{
    meas_clear_all();
    (void)measure_send(WATCH_L2_MEAS_RT_HR_RESULT, &result, 1u);
}

static void meas_finish_spo2(void)
{
    uint8_t current = 0u;
    uint8_t max_pct = 0u;
    uint8_t min_pct = 0u;
    bool measuring = false;
    const bool valid = app_health_get_spo2(&current, &max_pct, &min_pct,
                                           &measuring);
    const app_health_reading_status_t status =
        app_health_get_spo2_status();
    const app_health_sensor_state_t sensor = app_health_get_ppg_state();

    meas_clear_all();

    uint8_t value[8];
    if (valid && sensor != APP_HEALTH_SENSOR_SUSPENDED)
    {
        value[0] = WATCH_L2_MEAS_RESULT_OK;
        put_u32(&value[1], measure_wall_now());
        value[5] = current;
        value[6] = max_pct != 0u ? max_pct : WATCH_L2_MEAS_SPO2_INVALID;
        value[7] = min_pct != 0u ? min_pct : WATCH_L2_MEAS_SPO2_INVALID;
        (void)measure_send(WATCH_L2_MEAS_SPO2_RESULT, value,
                           (uint8_t)sizeof(value));
    }
    else
    {
        value[0] = sensor == APP_HEALTH_SENSOR_SUSPENDED
                 ? WATCH_L2_MEAS_RESULT_SUSPENDED
                 : result_from_status(status);
        (void)measure_send(WATCH_L2_MEAS_SPO2_RESULT, value, 1u);
    }
}

/* The protocol allows one measurement or workout at a time: a phone-started
 * measurement is refused while a session runs or counts down. */
static bool workout_blocks_phone(void)
{
    app_workout_snapshot_t snap;
    app_workout_get(&snap);
    return snap.state == APP_WORKOUT_COUNTDOWN ||
           snap.state == APP_WORKOUT_ACTIVE ||
           snap.state == APP_WORKOUT_PAUSED;
}

/* -------------------------------------------------------------------------
 * Public API
 * ---------------------------------------------------------------------- */

bool watch_l2_measure_get_status(watch_l2_measure_status_t *out)
{
    if (out == NULL)
    {
        return false;
    }
    memset(out, 0, sizeof(*out));

    const uint32_t lock = os_lock();
    if (s_meas.active)
    {
        out->state = WATCH_L2_MEAS_STATE_ACTIVE;
        out->type = measure_type_for_kind(s_meas.kind);
        out->initiator = s_meas.initiator;
        out->start_ts = s_meas.start_ts;
    }
    os_unlock(lock);
    return true;
}

bool watch_l2_measure_start_heart_rate(uint8_t initiator)
{
    if (initiator != WATCH_L2_MEAS_INITIATOR_WATCH && workout_blocks_phone())
    {
        return false;
    }

    bool measuring = false;
    (void)app_health_get_heart_rate(NULL, &measuring);
    const uint32_t now = measure_wall_now();

    const uint32_t lock = os_lock();
    if (s_meas.active)
    {
        os_unlock(lock);
        return false;
    }
    s_meas.active = true;
    s_meas.kind = MEAS_KIND_HR_SPOT;
    s_meas.initiator = (initiator == WATCH_L2_MEAS_INITIATOR_WATCH)
                     ? WATCH_L2_MEAS_INITIATOR_WATCH
                     : WATCH_L2_MEAS_INITIATOR_PHONE;
    s_meas.start_ts = now;
    s_meas.measuring_seen = measuring;
    s_meas.elapsed_s = 0u;
    os_unlock(lock);

    if (!measuring)
    {
        app_health_start_heart_rate();
    }
    meas_tick_start();
    HONEY_PROTOCOL_LOG("L2 MEAS HR spot start initiator=%u adopted=%d",
                       (unsigned)s_meas.initiator, (int)measuring);
    return true;
}

static bool meas_start_realtime(void)
{
    if (workout_blocks_phone())
    {
        return false;
    }

    bool measuring = false;
    (void)app_health_get_heart_rate(NULL, &measuring);
    const uint32_t now = measure_wall_now();

    const uint32_t lock = os_lock();
    if (s_meas.active)
    {
        os_unlock(lock);
        return false;
    }
    s_meas.active = true;
    s_meas.kind = MEAS_KIND_HR_REALTIME;
    s_meas.initiator = WATCH_L2_MEAS_INITIATOR_PHONE;
    s_meas.start_ts = now;
    s_meas.measuring_seen = measuring;
    s_meas.elapsed_s = 0u;
    os_unlock(lock);

    if (!measuring)
    {
        app_health_start_heart_rate();
    }
    meas_tick_start();
    return true;
}

static bool meas_start_spo2(void)
{
    if (workout_blocks_phone())
    {
        return false;
    }

    bool measuring = false;
    (void)app_health_get_spo2(NULL, NULL, NULL, &measuring);
    const uint32_t now = measure_wall_now();

    const uint32_t lock = os_lock();
    if (s_meas.active)
    {
        os_unlock(lock);
        return false;
    }
    s_meas.active = true;
    s_meas.kind = MEAS_KIND_SPO2;
    s_meas.initiator = WATCH_L2_MEAS_INITIATOR_PHONE;
    s_meas.start_ts = now;
    s_meas.measuring_seen = measuring;
    s_meas.elapsed_s = 0u;
    os_unlock(lock);

    if (!measuring)
    {
        app_health_start_spo2();
    }
    meas_tick_start();
    HONEY_PROTOCOL_LOG("L2 MEAS SpO2 start adopted=%d", (int)measuring);
    return true;
}

bool watch_l2_measure_stop_heart_rate(void)
{
    bool active = false;
    uint8_t kind = MEAS_KIND_NONE;
    const uint32_t lock = os_lock();
    active = s_meas.active;
    kind = s_meas.kind;
    if (active && (kind == MEAS_KIND_HR_SPOT ||
                   kind == MEAS_KIND_HR_REALTIME))
    {
        meas_clear_locked();
    }
    else
    {
        active = false;
    }
    os_unlock(lock);

    if (!active)
    {
        return false;
    }
    meas_tick_stop();
    app_health_stop_heart_rate();

    if (kind == MEAS_KIND_HR_REALTIME)
    {
        const uint8_t result = WATCH_L2_MEAS_RESULT_OK;
        (void)measure_send(WATCH_L2_MEAS_RT_HR_RESULT, &result, 1u);
    }
    else
    {
        const uint8_t result = WATCH_L2_MEAS_RESULT_BUSY;
        (void)measure_send(WATCH_L2_MEAS_HR_RESULT, &result, 1u);
    }
    return true;
}

static bool meas_stop_spo2(void)
{
    bool active = false;
    const uint32_t lock = os_lock();
    if (s_meas.active && s_meas.kind == MEAS_KIND_SPO2)
    {
        active = true;
        meas_clear_locked();
    }
    os_unlock(lock);

    if (!active)
    {
        return false;
    }
    meas_tick_stop();
    app_health_stop_spo2();
    const uint8_t result = WATCH_L2_MEAS_RESULT_BUSY;
    (void)measure_send(WATCH_L2_MEAS_SPO2_RESULT, &result, 1u);
    return true;
}

/* -------------------------------------------------------------------------
 * Health events
 * ---------------------------------------------------------------------- */

/* Fires on health start/finish and status changes. HR and SpO2 share this
 * event in health_hrm; dispatch by the active 0x11 session kind so SpO2
 * transitions can never finish an HR session (or vice versa). */
static void on_hr_updated(app_event_id_t id, const void *payload,
                          size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;

    bool active = false;
    uint8_t kind = MEAS_KIND_NONE;
    const uint32_t lock = os_lock();
    active = s_meas.active;
    kind = s_meas.kind;
    os_unlock(lock);

    if (!active)
    {
        return;
    }

    if (kind == MEAS_KIND_SPO2)
    {
        bool measuring = false;
        (void)app_health_get_spo2(NULL, NULL, NULL, &measuring);

        const uint32_t lock2 = os_lock();
        if (measuring && !s_meas.measuring_seen)
        {
            s_meas.measuring_seen = true;
        }
        const bool seen = s_meas.measuring_seen;
        os_unlock(lock2);

        if (measuring)
        {
            return;
        }

        const app_health_reading_status_t spo2_status =
            app_health_get_spo2_status();
        if (!seen && spo2_status == APP_HEALTH_READING_PENDING)
        {
            return;
        }
        meas_finish_spo2();
        return;
    }

    bool measuring = false;
    (void)app_health_get_heart_rate(NULL, &measuring);

    bool seen = false;
    const uint32_t lock2 = os_lock();
    if (measuring && !s_meas.measuring_seen)
    {
        s_meas.measuring_seen = true;
    }
    seen = s_meas.measuring_seen;
    os_unlock(lock2);

    if (measuring)
    {
        return;
    }

    const app_health_reading_status_t status =
        app_health_get_heart_rate_status();
    const bool failed = status == APP_HEALTH_READING_SUSPENDED ||
                        status == APP_HEALTH_READING_FAULT ||
                        status == APP_HEALTH_READING_UNSUPPORTED;

    if (!seen)
    {
        if (!failed)
        {
            return;
        }
        if (kind == MEAS_KIND_HR_REALTIME)
        {
            meas_finish_realtime(result_from_status(status));
        }
        else if (kind == MEAS_KIND_HR_SPOT)
        {
            meas_finish_spot();
        }
        return;
    }

    if (kind == MEAS_KIND_HR_REALTIME)
    {
        if (failed)
        {
            meas_finish_realtime(result_from_status(status));
            return;
        }
        /* Continuous monitoring: re-arm the next spot acquisition. */
        const uint32_t lock2 = os_lock();
        s_meas.measuring_seen = false;
        os_unlock(lock2);
        app_health_start_heart_rate();
        return;
    }

    meas_finish_spot();
}

static void on_measure_tick(app_event_id_t id, const void *payload,
                            size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;

    bool active = false;
    uint8_t kind = MEAS_KIND_NONE;
    uint16_t elapsed = 0u;
    const uint32_t lock = os_lock();
    active = s_meas.active;
    kind = s_meas.kind;
    if (active && s_meas.elapsed_s < UINT16_MAX)
    {
        s_meas.elapsed_s++;
    }
    elapsed = s_meas.elapsed_s;
    os_unlock(lock);

    if (!active)
    {
        meas_tick_stop();
        return;
    }

    uint8_t bpm = 0u;
    uint8_t spo2 = 0u;
    bool spo2_valid = false;
    const uint8_t reported = app_health_get_heart_rate(&bpm, NULL)
                           ? bpm : WATCH_L2_MEAS_HR_INVALID;
    if (kind == MEAS_KIND_HR_SPOT)
    {
        (void)measure_send(WATCH_L2_MEAS_HR_REALTIME, &reported, 1u);
    }
    else if (kind == MEAS_KIND_HR_REALTIME)
    {
        (void)measure_send(WATCH_L2_MEAS_RT_HR_REALTIME, &reported, 1u);
    }
    else if (kind == MEAS_KIND_SPO2)
    {
        bool measuring = false;
        spo2_valid = app_health_get_spo2(&spo2, NULL, NULL, &measuring);
        const uint8_t spo2_reported = spo2_valid ? spo2
                                                 : WATCH_L2_MEAS_SPO2_INVALID;
        (void)measure_send(WATCH_L2_MEAS_SPO2_REALTIME, &spo2_reported, 1u);

        if (!measuring)
        {
            bool seen = false;
            const uint32_t lock2 = os_lock();
            seen = s_meas.measuring_seen;
            os_unlock(lock2);
            if (seen || app_health_get_spo2_status() !=
                            APP_HEALTH_READING_PENDING)
            {
                meas_finish_spo2();
                return;
            }
        }
    }

    if (kind == MEAS_KIND_HR_SPOT && elapsed >= MEAS_SPOT_TIMEOUT_S)
    {
        HONEY_PROTOCOL_LOG("L2 MEAS HR spot timed out after %u s",
                           (unsigned)elapsed);
        meas_clear_all();
        app_health_stop_heart_rate();
        const uint8_t result = WATCH_L2_MEAS_RESULT_TIMEOUT;
        (void)measure_send(WATCH_L2_MEAS_HR_RESULT, &result, 1u);
    }
    else if (kind == MEAS_KIND_SPO2 && elapsed >= MEAS_SPOT_TIMEOUT_S)
    {
        HONEY_PROTOCOL_LOG("L2 MEAS SpO2 timed out after %u s",
                           (unsigned)elapsed);
        meas_clear_all();
        app_health_stop_spo2();
        const uint8_t result = WATCH_L2_MEAS_RESULT_TIMEOUT;
        (void)measure_send(WATCH_L2_MEAS_SPO2_RESULT, &result, 1u);
    }
}

static void on_ble_disconnected(app_event_id_t id, const void *payload,
                                size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;

    bool active = false;
    uint8_t initiator = WATCH_L2_MEAS_INITIATOR_PHONE;
    uint8_t kind = MEAS_KIND_NONE;
    const uint32_t lock = os_lock();
    active = s_meas.active;
    initiator = s_meas.initiator;
    kind = s_meas.kind;
    /* A watch-initiated measurement belongs to the user and keeps running;
     * a phone-initiated one cannot report anywhere and is stopped. */
    if (active && initiator != WATCH_L2_MEAS_INITIATOR_PHONE)
    {
        os_unlock(lock);
        return;
    }
    if (active)
    {
        meas_clear_locked();
    }
    os_unlock(lock);

    if (!active)
    {
        return;
    }
    meas_tick_stop();
    if (kind == MEAS_KIND_SPO2)
    {
        app_health_stop_spo2();
    }
    else
    {
        app_health_stop_heart_rate();
    }
    HONEY_PROTOCOL_LOG("L2 MEAS stopped on BLE disconnect");
}

/* -------------------------------------------------------------------------
 * 0x11 key dispatch
 * ---------------------------------------------------------------------- */

static void send_measure_status(void)
{
    watch_l2_measure_status_t st;
    (void)watch_l2_measure_get_status(&st);

    uint8_t value[7];
    value[0] = st.state;
    value[1] = st.type;
    value[2] = st.initiator;
    put_u32(&value[3], st.start_ts);
    (void)measure_send(WATCH_L2_MEAS_STATUS, value, (uint8_t)sizeof(value));
}

static void handle_hr_start(const watch_l2_kv_t *kv)
{
    if (kv->val_len != 0u)
    {
        HONEY_PROTOCOL_LOG("L2 MEAS HR start bad len=%u",
                           (unsigned)kv->val_len);
        return;
    }
    const bool ok = watch_l2_measure_start_heart_rate(
        WATCH_L2_MEAS_INITIATOR_PHONE);
    const uint8_t result = ok ? WATCH_L2_MEAS_RESULT_OK
                              : WATCH_L2_MEAS_RESULT_BUSY;
    (void)measure_send(WATCH_L2_MEAS_HR_START_RSP, &result, 1u);
}

static void handle_hr_stop(const watch_l2_kv_t *kv)
{
    if (kv->val_len != 0u)
    {
        HONEY_PROTOCOL_LOG("L2 MEAS HR stop bad len=%u",
                           (unsigned)kv->val_len);
        return;
    }
    bool active = false;
    uint8_t kind = MEAS_KIND_NONE;
    const uint32_t lock = os_lock();
    active = s_meas.active;
    kind = s_meas.kind;
    os_unlock(lock);

    if (active && kind == MEAS_KIND_HR_SPOT)
    {
        (void)watch_l2_measure_stop_heart_rate();
        return;
    }
    /* Nothing to abort: still answer with result 0x01 (phone stopped). */
    const uint8_t result = WATCH_L2_MEAS_RESULT_BUSY;
    (void)measure_send(WATCH_L2_MEAS_HR_RESULT, &result, 1u);
}

static void handle_rt_hr_start(const watch_l2_kv_t *kv)
{
    if (kv->val_len != 0u)
    {
        HONEY_PROTOCOL_LOG("L2 MEAS RT HR start bad len=%u",
                           (unsigned)kv->val_len);
        return;
    }
    const bool ok = meas_start_realtime();
    const uint8_t result = ok ? WATCH_L2_MEAS_RESULT_OK
                              : WATCH_L2_MEAS_RESULT_BUSY;
    (void)measure_send(WATCH_L2_MEAS_RT_HR_START_RSP, &result, 1u);
}

static void handle_rt_hr_stop(const watch_l2_kv_t *kv)
{
    if (kv->val_len != 0u)
    {
        HONEY_PROTOCOL_LOG("L2 MEAS RT HR stop bad len=%u",
                           (unsigned)kv->val_len);
        return;
    }
    bool active = false;
    uint8_t kind = MEAS_KIND_NONE;
    const uint32_t lock = os_lock();
    active = s_meas.active;
    kind = s_meas.kind;
    os_unlock(lock);

    if (active && kind == MEAS_KIND_HR_REALTIME)
    {
        (void)watch_l2_measure_stop_heart_rate();
        return;
    }
    const uint8_t result = WATCH_L2_MEAS_RESULT_OK;
    (void)measure_send(WATCH_L2_MEAS_RT_HR_RESULT, &result, 1u);
}

static void handle_spo2_start(const watch_l2_kv_t *kv)
{
    if (kv->val_len != 0u)
    {
        HONEY_PROTOCOL_LOG("L2 MEAS SpO2 start bad len=%u",
                           (unsigned)kv->val_len);
        return;
    }
    const bool ok = meas_start_spo2();
    const uint8_t result = ok ? WATCH_L2_MEAS_RESULT_OK
                              : WATCH_L2_MEAS_RESULT_BUSY;
    (void)measure_send(WATCH_L2_MEAS_SPO2_START_RSP, &result, 1u);
}

static void handle_spo2_stop(const watch_l2_kv_t *kv)
{
    if (kv->val_len != 0u)
    {
        HONEY_PROTOCOL_LOG("L2 MEAS SpO2 stop bad len=%u",
                           (unsigned)kv->val_len);
        return;
    }
    if (meas_stop_spo2())
    {
        return;
    }
    const uint8_t result = WATCH_L2_MEAS_RESULT_BUSY;
    (void)measure_send(WATCH_L2_MEAS_SPO2_RESULT, &result, 1u);
}

static void on_cmd_measure(uint8_t version, const watch_l2_kv_t *kvs, uint8_t n)
{
    if (version != MEAS_VERSION)
    {
        HONEY_PROTOCOL_LOG("L2 MEAS unsupported version=%u",
                           (unsigned)version);
        return;
    }

    for (uint8_t i = 0; i < n; i++)
    {
        const watch_l2_kv_t *kv = &kvs[i];
        HONEY_PROTOCOL_LOG("L2 MEAS key=0x%02x val_len=%u",
                           (unsigned)kv->key, (unsigned)kv->val_len);

        if (kv->key >= WATCH_L2_WORKOUT_KEY_FIRST &&
            kv->key <= WATCH_L2_WORKOUT_KEY_LAST)
        {
            watch_l2_workout_handle(kv);
            continue;
        }

        switch (kv->key)
        {
        case WATCH_L2_MEAS_STATUS_REQ:
            if (kv->val_len == 0u)
            {
                send_measure_status();
            }
            break;
        case WATCH_L2_MEAS_HR_START:
            handle_hr_start(kv);
            break;
        case WATCH_L2_MEAS_HR_STOP:
            handle_hr_stop(kv);
            break;
        case WATCH_L2_MEAS_SPO2_START:
            handle_spo2_start(kv);
            break;
        case WATCH_L2_MEAS_SPO2_STOP:
            handle_spo2_stop(kv);
            break;
        case WATCH_L2_MEAS_RT_HR_START:
            handle_rt_hr_start(kv);
            break;
        case WATCH_L2_MEAS_RT_HR_STOP:
            handle_rt_hr_stop(kv);
            break;
        default:
            break;
        }
    }
}

void watch_l2_measure_register(void)
{
    watch_l2_register(WATCH_L2_CMD_MEASURE, on_cmd_measure);
    (void)app_event_subscribe(EVT_HEALTH_HR_UPDATED, on_hr_updated, NULL);
    (void)app_event_subscribe(EVT_MEASURE_TICK, on_measure_tick, NULL);
    (void)app_event_subscribe(EVT_BLE_DISCONNECTED, on_ble_disconnected, NULL);
}
