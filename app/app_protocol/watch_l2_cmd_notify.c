/*
 * CMD 0x04 notification / interaction, L2 version 0.
 *
 * Wire authority: HoneyProtocol docs/protocol/0x04-notification.rst.
 *
 * Implemented here: battery query/report (0x50/0x51), music state and
 * control (0x20/0x21/0x22), find watch / find phone (0x30..0x33) and
 * camera state / photo (0x40/0x41). Call and message keys stay logged-only.
 */

#include "watch_l2_cmd_notify.h"
#include "watch_l2.h"
#include "honey_protocol.h"
#include "honey_protocol_log.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_haptic.h"
#include "app_power.h"

#include <string.h>
#include <os_sched.h>
#include <os_timer.h>

#define NOTIFY_VERSION              0x00u
#define NOTIFY_MAX_SEND_VALUE       8u
#define NOTIFY_FRAME_MAX            (2u + 3u + NOTIFY_MAX_SEND_VALUE)

#define FIND_WATCH_TIMEOUT_MS       30000u
#define FIND_WATCH_TIMER_ID         0x30u
#define FIND_WATCH_VIB_STRENGTH     60u

#define MUSIC_TITLE_MAX             64u
#define MUSIC_ARTIST_MAX            64u

#define BATTERY_REPORT_STEP         5u
#define BATTERY_REPORT_STEP_LOW     1u
#define BATTERY_LOW_THRESHOLD       20u
#define BATTERY_LEVEL_UNKNOWN       0xFFu

static bool s_bound;
static bool s_find_watch_active;
static void *s_find_watch_timer;
static bool s_find_phone_active;
static bool s_camera_active;
static bool s_music_valid;
static uint8_t s_music_state;
static uint8_t s_music_volume;
static char s_music_title[MUSIC_TITLE_MAX];
static char s_music_artist[MUSIC_ARTIST_MAX];
static uint8_t s_battery_last = BATTERY_LEVEL_UNKNOWN;
static bool s_battery_last_charging;

static bool notify_send(uint8_t key, const uint8_t *value, uint16_t value_len)
{
    uint8_t frame[NOTIFY_FRAME_MAX];
    if (value_len > NOTIFY_MAX_SEND_VALUE ||
        (value_len > 0u && value == NULL))
    {
        return false;
    }

    frame[0] = WATCH_L2_CMD_NOTIFY;
    frame[1] = (uint8_t)(NOTIFY_VERSION << 4);
    frame[2] = key;
    frame[3] = (uint8_t)(value_len >> 8);
    frame[4] = (uint8_t)value_len;
    if (value_len > 0u)
    {
        memcpy(&frame[5], value, value_len);
    }
    return honey_protocol_send_with_ack(frame,
                                        (uint16_t)(5u + value_len));
}

/* -------------------------------------------------------------------------
 * Battery (0x04-0x50 / 0x04-0x51)
 * ---------------------------------------------------------------------- */

static uint8_t battery_charge_state(uint8_t percent, bool charging)
{
    if (!charging)
    {
        return WATCH_L2_BATTERY_NOT_CHARGING;
    }
    return percent >= 100u ? WATCH_L2_BATTERY_FULL : WATCH_L2_BATTERY_CHARGING;
}

bool watch_l2_notify_battery_report(void)
{
    uint8_t percent = 0u;
    bool charging = false;
    if (!app_power_get_battery(&percent))
    {
        return false;
    }
    (void)app_power_get_charging(&charging);

    const uint8_t value[2] =
    {
        percent,
        battery_charge_state(percent, charging),
    };
    const bool ok = notify_send(WATCH_L2_NOTIFY_BATTERY, value,
                                (uint16_t)sizeof(value));
    if (ok)
    {
        s_battery_last = percent;
        s_battery_last_charging = charging;
    }
    return ok;
}

static void battery_report_if_needed(bool charging_changed)
{
    if (!s_bound)
    {
        return;
    }
    uint8_t percent = 0u;
    bool charging = false;
    if (!app_power_get_battery(&percent))
    {
        return;
    }
    (void)app_power_get_charging(&charging);

    if (!charging_changed && s_battery_last != BATTERY_LEVEL_UNKNOWN &&
        charging == s_battery_last_charging)
    {
        const uint8_t step = percent < BATTERY_LOW_THRESHOLD
                           ? BATTERY_REPORT_STEP_LOW : BATTERY_REPORT_STEP;
        const uint8_t diff = percent > s_battery_last
                           ? (uint8_t)(percent - s_battery_last)
                           : (uint8_t)(s_battery_last - percent);
        if (diff < step)
        {
            return;
        }
    }
    (void)watch_l2_notify_battery_report();
}

/* -------------------------------------------------------------------------
 * Find watch (0x04-0x30 / 0x04-0x31)
 * ---------------------------------------------------------------------- */

static void find_watch_stop_output(void)
{
    s_find_watch_active = false;
    (void)app_haptic_stop();
    if (s_find_watch_timer != NULL)
    {
        (void)os_timer_stop(&s_find_watch_timer);
    }
}

/* Timer expiry runs in ISR context; defer the work to app_task. */
static void on_find_watch_timer(void *timer)
{
    (void)timer;
    (void)app_event_publish_isr(EVT_NOTIFY_FIND_WATCH_TIMEOUT, NULL, 0);
}

static void on_find_watch_timeout(app_event_id_t id, const void *payload,
                                  size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;

    if (!s_find_watch_active)
    {
        return;
    }
    find_watch_stop_output();
    if (s_bound)
    {
        const uint8_t reason = WATCH_L2_NOTIFY_END_TIMEOUT;
        (void)notify_send(WATCH_L2_NOTIFY_FIND_WATCH_END, &reason, 1u);
    }
}

static void find_watch_start(void)
{
    s_find_watch_active = true;
    (void)app_haptic_start(FIND_WATCH_VIB_STRENGTH);

    bool ok;
    if (s_find_watch_timer == NULL)
    {
        ok = os_timer_create(&s_find_watch_timer, "findW",
                             FIND_WATCH_TIMER_ID, FIND_WATCH_TIMEOUT_MS,
                             false, on_find_watch_timer);
        if (ok)
        {
            ok = os_timer_start(&s_find_watch_timer);
        }
    }
    else
    {
        ok = os_timer_restart(&s_find_watch_timer, FIND_WATCH_TIMEOUT_MS);
    }
    if (!ok)
    {
        HONEY_PROTOCOL_LOG("L2 NOTIFY find-watch timer start failed");
    }
}

bool watch_l2_notify_find_watch_stop(void)
{
    if (!s_find_watch_active)
    {
        return false;
    }
    find_watch_stop_output();
    if (s_bound)
    {
        const uint8_t reason = WATCH_L2_NOTIFY_END_USER;
        (void)notify_send(WATCH_L2_NOTIFY_FIND_WATCH_END, &reason, 1u);
    }
    return true;
}

/* -------------------------------------------------------------------------
 * Music (0x04-0x20 / 0x04-0x21 / 0x04-0x22)
 * ---------------------------------------------------------------------- */

static size_t utf8_prefix_len(const char *text, size_t len)
{
    size_t i = 0u;
    while (i < len)
    {
        const uint8_t lead = (uint8_t)text[i];
        size_t seq;
        if (lead < 0x80u)
        {
            seq = 1u;
        }
        else if ((lead & 0xE0u) == 0xC0u)
        {
            seq = 2u;
        }
        else if ((lead & 0xF0u) == 0xE0u)
        {
            seq = 3u;
        }
        else if ((lead & 0xF8u) == 0xF0u)
        {
            seq = 4u;
        }
        else
        {
            break;
        }
        if (i + seq > len)
        {
            break;
        }
        i += seq;
    }
    return i;
}

static void copy_utf8_trunc(char *dst, size_t dst_size,
                            const char *src, size_t src_len)
{
    if (dst == NULL || dst_size == 0u)
    {
        return;
    }
    size_t n = src_len < (dst_size - 1u) ? src_len : (dst_size - 1u);
    if (src_len > n)
    {
        n = utf8_prefix_len(src, n);
    }
    if (n > 0u && src != NULL)
    {
        memcpy(dst, src, n);
    }
    dst[n] = '\0';
}

static void handle_music_state(const watch_l2_kv_t *kv)
{
    const uint8_t *v = kv->val;
    const uint16_t len = kv->val_len;
    if (v == NULL || len < 4u)
    {
        HONEY_PROTOCOL_LOG("L2 NOTIFY music state too short len=%u",
                           (unsigned)len);
        return;
    }

    const uint8_t state = v[0];
    const uint8_t volume = v[1];
    if (state > WATCH_L2_MUSIC_STATE_PAUSED || volume > 100u)
    {
        HONEY_PROTOCOL_LOG("L2 NOTIFY music state invalid state=%u vol=%u",
                           (unsigned)state, (unsigned)volume);
        return;
    }

    const uint8_t title_len = v[2];
    uint16_t pos = 3u;
    if ((uint32_t)pos + title_len + 1u > len)
    {
        HONEY_PROTOCOL_LOG("L2 NOTIFY music title overflows len=%u",
                           (unsigned)len);
        return;
    }
    const char *title = (const char *)&v[pos];
    pos = (uint16_t)(pos + title_len);
    const uint8_t artist_len = v[pos++];
    if ((uint32_t)pos + artist_len > len)
    {
        HONEY_PROTOCOL_LOG("L2 NOTIFY music artist overflows len=%u",
                           (unsigned)len);
        return;
    }
    const char *artist = (const char *)&v[pos];

    copy_utf8_trunc(s_music_title, sizeof(s_music_title), title, title_len);
    copy_utf8_trunc(s_music_artist, sizeof(s_music_artist), artist, artist_len);
    s_music_state = state;
    s_music_volume = volume;
    s_music_valid = true;
    HONEY_PROTOCOL_LOG("L2 NOTIFY music state=%u vol=%u title_len=%u artist_len=%u",
                       (unsigned)state, (unsigned)volume,
                       (unsigned)title_len, (unsigned)artist_len);
}

bool watch_l2_notify_get_music_state(uint8_t *state, uint8_t *volume,
                                     char *title, size_t title_size,
                                     char *artist, size_t artist_size)
{
    if (!s_music_valid)
    {
        return false;
    }
    if (state != NULL)
    {
        *state = s_music_state;
    }
    if (volume != NULL)
    {
        *volume = s_music_volume;
    }
    if (title != NULL && title_size > 0u)
    {
        copy_utf8_trunc(title, title_size, s_music_title,
                        strlen(s_music_title));
    }
    if (artist != NULL && artist_size > 0u)
    {
        copy_utf8_trunc(artist, artist_size, s_music_artist,
                        strlen(s_music_artist));
    }
    return true;
}

bool watch_l2_notify_music_control(uint8_t action)
{
    if (!s_bound || action > WATCH_L2_MUSIC_CTRL_VOL_DOWN)
    {
        return false;
    }
    return notify_send(WATCH_L2_NOTIFY_MUSIC_CONTROL, &action, 1u);
}

bool watch_l2_notify_request_music_state(void)
{
    if (!s_bound)
    {
        return false;
    }
    return notify_send(WATCH_L2_NOTIFY_MUSIC_REQUEST, NULL, 0u);
}

/* -------------------------------------------------------------------------
 * Find phone (0x04-0x32 / 0x04-0x33)
 * ---------------------------------------------------------------------- */

bool watch_l2_notify_find_phone(uint8_t action)
{
    if (!s_bound || action > WATCH_L2_NOTIFY_ACTION_START)
    {
        return false;
    }
    if (!notify_send(WATCH_L2_NOTIFY_FIND_PHONE, &action, 1u))
    {
        return false;
    }
    s_find_phone_active = (action == WATCH_L2_NOTIFY_ACTION_START);
    return true;
}

/* -------------------------------------------------------------------------
 * Camera (0x04-0x40 / 0x04-0x41)
 * ---------------------------------------------------------------------- */

bool watch_l2_notify_photo(void)
{
    if (!s_bound || !s_camera_active)
    {
        return false;
    }
    return notify_send(WATCH_L2_NOTIFY_PHOTO, NULL, 0u);
}

/* -------------------------------------------------------------------------
 * Incoming keys and state helpers
 * ---------------------------------------------------------------------- */

static void handle_find_watch(const watch_l2_kv_t *kv)
{
    if (kv->val == NULL || kv->val_len != 1u)
    {
        HONEY_PROTOCOL_LOG("L2 NOTIFY invalid find-watch value");
        return;
    }
    switch (kv->val[0])
    {
    case WATCH_L2_NOTIFY_ACTION_START:
        find_watch_start();
        break;
    case WATCH_L2_NOTIFY_ACTION_STOP:
        find_watch_stop_output();
        break;
    default:
        HONEY_PROTOCOL_LOG("L2 NOTIFY find-watch bad action=0x%02x",
                           (unsigned)kv->val[0]);
        break;
    }
}

static void handle_find_phone_end(const watch_l2_kv_t *kv)
{
    if (kv->val == NULL || kv->val_len != 1u)
    {
        HONEY_PROTOCOL_LOG("L2 NOTIFY invalid find-phone-end value");
        return;
    }
    s_find_phone_active = false;
    HONEY_PROTOCOL_LOG("L2 NOTIFY find-phone end reason=%u",
                       (unsigned)kv->val[0]);
}

static void handle_camera_state(const watch_l2_kv_t *kv)
{
    if (kv->val == NULL || kv->val_len != 1u ||
        kv->val[0] > WATCH_L2_CAMERA_STATE_ON)
    {
        HONEY_PROTOCOL_LOG("L2 NOTIFY invalid camera-state value");
        return;
    }
    s_camera_active = (kv->val[0] == WATCH_L2_CAMERA_STATE_ON);
    HONEY_PROTOCOL_LOG("L2 NOTIFY camera state=%u",
                       (unsigned)kv->val[0]);
}

bool watch_l2_notify_camera_active(void)
{
    return s_camera_active;
}

bool watch_l2_notify_find_watch_active(void)
{
    return s_find_watch_active;
}

bool watch_l2_notify_find_phone_active(void)
{
    return s_find_phone_active;
}

static void on_user_bound(app_event_id_t id, const void *payload,
                          size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;
    s_bound = true;
}

static void on_user_unbound(app_event_id_t id, const void *payload,
                            size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;
    s_bound = false;
    s_find_phone_active = false;
    s_camera_active = false;
    if (s_find_watch_active)
    {
        find_watch_stop_output();
    }
}

static void on_ble_disconnected(app_event_id_t id, const void *payload,
                                size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;
    s_bound = false;
    s_find_phone_active = false;
    s_camera_active = false;
    if (s_find_watch_active)
    {
        find_watch_stop_output();
    }
}

static void on_power_level(app_event_id_t id, const void *payload,
                           size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;
    battery_report_if_needed(false);
}

static void on_power_charging(app_event_id_t id, const void *payload,
                              size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;
    battery_report_if_needed(true);
}

static void on_cmd_notify(uint8_t version, const watch_l2_kv_t *kvs, uint8_t n)
{
    if (version != NOTIFY_VERSION)
    {
        HONEY_PROTOCOL_LOG("L2 NOTIFY unsupported version=%u",
                           (unsigned)version);
        return;
    }

    for (uint8_t i = 0; i < n; i++)
    {
        const watch_l2_kv_t *kv = &kvs[i];
        HONEY_PROTOCOL_LOG("L2 NOTIFY key=0x%02x val_len=%u",
                           (unsigned)kv->key, (unsigned)kv->val_len);

        switch (kv->key)
        {
        case WATCH_L2_NOTIFY_MUSIC_STATE:
            handle_music_state(kv);
            break;
        case WATCH_L2_NOTIFY_FIND_WATCH:
            handle_find_watch(kv);
            break;
        case WATCH_L2_NOTIFY_FIND_PHONE_END:
            handle_find_phone_end(kv);
            break;
        case WATCH_L2_NOTIFY_CAMERA_STATE:
            handle_camera_state(kv);
            break;
        case WATCH_L2_NOTIFY_BATTERY_REQ:
            if (kv->val_len == 0u)
            {
                (void)watch_l2_notify_battery_report();
            }
            break;
        default:
            break;
        }
    }
}

void watch_l2_notify_register(void)
{
    watch_l2_register(WATCH_L2_CMD_NOTIFY, on_cmd_notify);
    (void)app_event_subscribe(EVT_USER_BOUND, on_user_bound, NULL);
    (void)app_event_subscribe(EVT_USER_UNBOUND, on_user_unbound, NULL);
    (void)app_event_subscribe(EVT_BLE_DISCONNECTED, on_ble_disconnected, NULL);
    (void)app_event_subscribe(EVT_POWER_LEVEL, on_power_level, NULL);
    (void)app_event_subscribe(EVT_POWER_CHARGING, on_power_charging, NULL);
    (void)app_event_subscribe(EVT_NOTIFY_FIND_WATCH_TIMEOUT,
                              on_find_watch_timeout, NULL);
}
