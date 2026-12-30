/*
 * VC30x heart-rate / SpO2 acquisition service.
 *
 * The POSIX port owns the register-level sensor protocol. This file owns the
 * product policy: battery-conscious spot measurements, the Vcare PPG->BPM
 * algorithm, pulse/off-skin gating, and the app-layer state exposed to UI.
 *
 * SpO2 runs the Vcare VC30FS percentage algorithm over the 25 Hz red/IR
 * stream; the raw pair is still kept for diagnostics.
 */

#include "health_hrm.h"
#include "app_health_internal.h"
#include "app_setting.h"

#include <errno.h>
#include <string.h>

#include <os_sched.h>
#include <os_sync.h>
#include <os_task.h>

#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"
#include "posix.h"
#include "posix_port.h"
#include "ioctls/posix_ioctl_hrm.h"
#include "vc_hr_algo.h"
#include "vc_spo2_algo.h"

APP_LOG_MODULE_REGISTER(health_hrm);

#define HRM_DEVICE_PATH          "/dev/hrm0"
#define HRM_TASK_STACK           2048u
#define HRM_TASK_PRIO            2u

#define HRM_FIRST_SPOT_MS        5000u
#define HRM_DEFAULT_SPOT_PERIOD_MIN 5u
#define HRM_SPOT_WINDOW_MS       60000u
#define HRM_SPOT_SETTLE_MS       15000u
#define HRM_FIRST_SPO2_MS        10000u

#define HRM_GAP_MS               (1000u / 25u)
#define HRM_SURFACE_RECOG        1
#define HRM_OPTICAL_AID          1

/* The driver reports "worn" until 3 polls disagree; trust it only after that. */
#define HRM_WEAR_SETTLE_POLLS    3u

#define HRM_P2P_MIN              30u
#define HRM_P2P_WINDOW           5u
#define HRM_P2P_VOTES            3u

/* SpO2 wear gate: polls in HR mode, ~800 ms apart, before switching mode. */
#define HRM_SPO2_GATE_POLLS      4u

/* The VC30FS SpO2 algorithm fills a 250-sample window (10 s at 25 Hz) before
 * its first output and refreshes every 50 samples; 20 s gives a stable value. */
#define HRM_SPO2_SAMPLE_HZ       25u
#define HRM_SPO2_SAMPLE_MS       (1000u / HRM_SPO2_SAMPLE_HZ)
#define HRM_SPO2_WINDOW_MS       20000u
#define HRM_SPO2_MAX_BAD_READS   25u

/* The driver calls it not worn below ps=128. Watched: off-wrist ps<=12,
 * strong light drops ps to ~86, so a mid PS means partial contact. */
#define HRM_CONTACT_PS_MIN       40u
/* Worn but no pulse this long after one was seen: contact lost. */
#define HRM_CONTACT_LOST_MS      8000u

#define HRM_ALERT_COOLDOWN_MS    (5u * 60u * 1000u)

typedef struct
{
    uint32_t started_ms;
    uint32_t first_hr_ms;
    uint32_t last_pulse_ms;
    uint16_t last_p2p;
    uint8_t pulse_hist;
    uint8_t pulse_frames;
    bool pulse;
    bool worn;
    uint8_t polls;
} hrm_session_t;

static posix_fd_t s_fd = POSIX_FD_NULL;
static void *s_task;
static volatile bool s_suspended;
static volatile bool s_hr_requested;
static volatile bool s_stop_hr;
static volatile bool s_hr_active;
static volatile bool s_spo2_requested;
static volatile bool s_stop_spo2;
static volatile bool s_spo2_active;
static app_health_hrm_state_t s_state;
static uint8_t s_unread_bpm;
static bool s_wear_hint_known;
static bool s_wear_hint_worn;
static uint32_t s_wear_hint_ms;
static uint32_t s_next_hr_ms;
static uint32_t s_next_spo2_ms;
static volatile uint16_t s_wall_minute;
static volatile bool s_wall_valid;
static uint32_t s_hr_alert_ms;
static uint32_t s_spo2_alert_ms;

static bool time_reached(uint32_t now, uint32_t due)
{
    return (int32_t)(now - due) >= 0;
}

void health_hrm_set_wall_sec(uint32_t sec)
{
    if (sec == 0u)
    {
        return;
    }
    const uint32_t key = os_lock();
    s_wall_minute = (uint16_t)((sec % 86400u) / 60u);
    s_wall_valid = true;
    os_unlock(key);
}

static bool wall_time_in_window(uint8_t start_hour, uint8_t start_minute,
                                uint8_t end_hour, uint8_t end_minute)
{
    const uint16_t start = (uint16_t)start_hour * 60u + start_minute;
    const uint16_t end = (uint16_t)end_hour * 60u + end_minute;
    if (start == end)
    {
        return true; /* start == end means all day */
    }

    const uint32_t key = os_lock();
    const uint16_t now = s_wall_valid ? s_wall_minute : 0xFFFFu;
    os_unlock(key);
    if (now == 0xFFFFu)
    {
        return false; /* wall clock not available yet */
    }
    if (start < end)
    {
        return now >= start && now < end;
    }
    return now >= start || now < end;
}

static bool auto_monitor_active(uint8_t setting_key)
{
    app_setting_health_monitor_t cfg;
    app_setting_get_health_monitor(setting_key, &cfg);
    return cfg.enabled == 1u &&
           wall_time_in_window(cfg.start_hour, cfg.start_minute,
                               cfg.end_hour, cfg.end_minute);
}

static uint32_t auto_monitor_period_ms(uint8_t setting_key)
{
    app_setting_health_monitor_t cfg;
    app_setting_get_health_monitor(setting_key, &cfg);
    uint32_t minutes = cfg.interval_minutes;
    if (minutes == 0u || minutes > APP_SETTING_HEALTH_INTERVAL_MAX_MIN)
    {
        minutes = HRM_DEFAULT_SPOT_PERIOD_MIN;
    }
    return minutes * 60u * 1000u;
}

static void health_alert_check(uint8_t setting_key, uint8_t value,
                               uint32_t *last_alert_ms)
{
    app_setting_health_alert_t cfg;
    app_setting_get_health_alert(setting_key, &cfg);
    if ((cfg.high_enabled == 0u && cfg.low_enabled == 0u) ||
        !wall_time_in_window(cfg.start_hour, cfg.start_minute,
                             cfg.end_hour, cfg.end_minute))
    {
        return;
    }

    bool high = false;
    bool triggered = false;
    if (cfg.high_enabled == 1u && cfg.high_threshold > 0u &&
        value >= (uint8_t)cfg.high_threshold)
    {
        high = true;
        triggered = true;
    }
    else if (cfg.low_enabled == 1u && cfg.low_threshold > 0u &&
             value <= (uint8_t)cfg.low_threshold)
    {
        triggered = true;
    }
    if (!triggered)
    {
        return;
    }

    const uint32_t now_ms = (uint32_t)os_sys_time_get();
    if (*last_alert_ms != 0u &&
        (now_ms - *last_alert_ms) < HRM_ALERT_COOLDOWN_MS)
    {
        return;
    }
    *last_alert_ms = now_ms;

    const uint16_t threshold = high ? cfg.high_threshold : cfg.low_threshold;
    const uint8_t payload[3] =
    {
        setting_key,
        (uint8_t)(high ? 1u : 0u),
        value,
    };
    APP_LOGW("health alert key=0x%02x %s value=%u threshold=%u",
             (unsigned)setting_key, high ? "high" : "low",
             (unsigned)value, (unsigned)threshold);
    (void)app_event_publish(EVT_HEALTH_ALERT, payload, sizeof(payload));
}

static void notify_health_changed(void)
{
    uint8_t bpm = 0u;
    uint32_t key = os_lock();
    if (s_state.hr_valid)
    {
        bpm = s_state.bpm;
    }
    os_unlock(key);
    (void)app_event_publish(EVT_HEALTH_HR_UPDATED, &bpm, sizeof(bpm));
}

static void state_set_error(int error)
{
    uint32_t key = os_lock();
    bool changed = s_state.last_error != error;
    s_state.last_error = error;
    if (error != 0)
    {
        changed = changed || s_state.hr_valid || s_state.spo2_raw_valid;
        if (s_state.hr_valid)
        {
            s_state.hr_status = (uint8_t)APP_HEALTH_READING_FAULT;
        }
        if (s_state.spo2_raw_valid)
        {
            s_state.spo2_status = (uint8_t)APP_HEALTH_READING_FAULT;
        }
        s_state.hr_valid = false;
        s_state.spo2_raw_valid = false;
    }
    os_unlock(key);
    if (changed)
    {
        notify_health_changed();
    }
}

static void state_set_present(bool present)
{
    uint32_t key = os_lock();
    bool changed = !s_state.probed || s_state.sensor_present != present;
    s_state.probed = true;
    s_state.sensor_present = present;
    os_unlock(key);
    if (changed)
    {
        notify_health_changed();
    }
}

static void state_set_hr_measuring(bool measuring)
{
    uint32_t key = os_lock();
    bool changed = s_state.hr_measuring != measuring;
    s_state.hr_measuring = measuring;
    os_unlock(key);
    if (changed)
    {
        notify_health_changed();
    }
}

static void state_set_spo2_measuring(bool measuring)
{
    uint32_t key = os_lock();
    bool changed = s_state.spo2_measuring != measuring;
    s_state.spo2_measuring = measuring;
    os_unlock(key);
    if (changed)
    {
        notify_health_changed();
    }
}

static void state_set_wear(bool known, bool worn)
{
    uint32_t key = os_lock();
    bool changed = s_state.wear_known != known ||
                   (known && s_state.worn != worn);
    s_state.wear_known = known;
    s_state.worn = worn;
    os_unlock(key);
    if (changed)
    {
        notify_health_changed();
    }
}

static void note_wear_hint(const posix_hrm_frame_t *frame, bool worn)
{
    const uint32_t now = (uint32_t)os_sys_time_get();
    const uint32_t key = os_lock();
    s_wear_hint_known = true;
    s_wear_hint_worn = worn || frame->ps >= HRM_CONTACT_PS_MIN;
    s_wear_hint_ms = now;
    os_unlock(key);
}

static void state_set_hr_status(app_health_reading_status_t status)
{
    uint32_t key = os_lock();
    bool changed = s_state.hr_status != (uint8_t)status;
    s_state.hr_status = (uint8_t)status;
    os_unlock(key);
    if (changed)
    {
        notify_health_changed();
    }
}

static void state_set_spo2_status(app_health_reading_status_t status)
{
    uint32_t key = os_lock();
    bool changed = s_state.spo2_status != (uint8_t)status;
    s_state.spo2_status = (uint8_t)status;
    os_unlock(key);
    if (changed)
    {
        notify_health_changed();
    }
}

static bool state_hr_status_is(app_health_reading_status_t status)
{
    uint32_t key = os_lock();
    bool match = s_state.hr_status == (uint8_t)status;
    os_unlock(key);
    return match;
}

static bool state_spo2_status_is(app_health_reading_status_t status)
{
    uint32_t key = os_lock();
    bool match = s_state.spo2_status == (uint8_t)status;
    os_unlock(key);
    return match;
}

static bool hr_has_result(void)
{
    uint32_t key = os_lock();
    bool valid = s_state.hr_valid;
    os_unlock(key);
    return valid;
}

static bool spo2_has_pct(void)
{
    uint32_t key = os_lock();
    bool valid = s_state.spo2_valid;
    os_unlock(key);
    return valid;
}

static void publish_hr(uint8_t bpm, bool valid)
{
    const uint32_t now = (uint32_t)os_sys_time_get();
    uint32_t key = os_lock();
    bool changed = s_state.hr_valid != valid || (valid && s_state.bpm != bpm);
    s_state.hr_valid = valid;
    s_state.bpm = valid ? bpm : 0u;
    s_state.hr_sample_ms = valid ? now : 0u;
    if (valid)
    {
        s_unread_bpm = bpm;
    }
    os_unlock(key);

    if (valid)
    {
        health_worker_note_hr(bpm);
    }

    if (changed)
    {
        notify_health_changed();
        if (valid)
        {
            health_alert_check(APP_SETTING_ID_HEALTH_HR_ALERT, bpm,
                               &s_hr_alert_ms);
        }
    }
}

static void publish_spo2_raw(uint16_t red, uint16_t ir)
{
    uint32_t key = os_lock();
    s_state.spo2_red = red;
    s_state.spo2_ir = ir;
    s_state.spo2_raw_valid = (red != 0u || ir != 0u);
    s_state.last_error = 0;
    os_unlock(key);
    notify_health_changed();
}

static void clear_spo2_pct(void)
{
    uint32_t key = os_lock();
    s_state.spo2_valid = false;
    s_state.spo2_pct = 0u;
    s_state.spo2_max_pct = 0u;
    s_state.spo2_min_pct = 0u;
    os_unlock(key);
}

static void publish_spo2_pct(uint8_t pct, uint8_t max_pct, uint8_t min_pct)
{
    uint32_t key = os_lock();
    const bool changed = !s_state.spo2_valid || s_state.spo2_pct != pct;
    s_state.spo2_valid = true;
    s_state.spo2_pct = pct;
    s_state.spo2_max_pct = max_pct;
    s_state.spo2_min_pct = min_pct;
    s_state.last_error = 0;
    os_unlock(key);

    if (changed)
    {
        (void)app_event_publish(EVT_HEALTH_SPO2_UPDATED, &pct, sizeof(pct));
        health_alert_check(APP_SETTING_ID_HEALTH_SPO2_ALERT, pct,
                           &s_spo2_alert_ms);
    }
}

static bool get_ioctl_state(posix_hrm_status_t *status)
{
    if (s_fd == POSIX_FD_NULL || status == NULL)
    {
        return false;
    }
    return posix_ioctl(s_fd, POSIX_HRM_IOCTL_GET_STATUS, status) == POSIX_OK;
}

static bool probe_sensor(void)
{
    posix_hrm_status_t status;
    if (get_ioctl_state(&status) && status.link_ok)
    {
        state_set_error(0);
        state_set_present(true);
        return true;
    }

    (void)posix_ioctl(s_fd, POSIX_HRM_IOCTL_SELF_TEST, NULL);
    if (!get_ioctl_state(&status) || !status.link_ok)
    {
        state_set_present(false);
        state_set_error(POSIX_ERR_IO);
        return false;
    }

    state_set_error(0);
    state_set_present(true);
    APP_LOGI("VC30x present: chip=0x%02x version=0x%02x hr=%d spo2=%d",
             status.chip_id, status.version, (int)status.hr_ok, (int)status.spo2_ok);
    return true;
}

static uint16_t frame_p2p(const posix_hrm_frame_t *frame)
{
    uint8_t first = 0;
    for (uint8_t i = 0; i < frame->count; i++)
    {
        if (frame->samples[i] & 0x1000u)
        {
            first = (uint8_t)(i + 1u);
        }
    }
    if ((uint8_t)(frame->count - first) < 10u)
    {
        return 0;
    }

    uint16_t lo = 0x0FFFu;
    uint16_t hi = 0u;
    for (uint8_t i = first; i < frame->count; i++)
    {
        const uint16_t value = frame->samples[i] & 0x0FFFu;
        lo = value < lo ? value : lo;
        hi = value > hi ? value : hi;
    }
    return (uint16_t)(hi - lo);
}

static bool pulse_vote(hrm_session_t *session, uint16_t p2p)
{
    const uint8_t mask = (uint8_t)((1u << HRM_P2P_WINDOW) - 1u);
    session->pulse_hist = (uint8_t)(((session->pulse_hist << 1) |
                                     (p2p >= HRM_P2P_MIN ? 1u : 0u)) & mask);
    if (session->pulse_frames < HRM_P2P_WINDOW)
    {
        session->pulse_frames++;
    }
    return session->pulse_frames >= HRM_P2P_WINDOW &&
           (uint8_t)__builtin_popcount(session->pulse_hist) >= HRM_P2P_VOTES;
}

static void run_algorithm(const posix_hrm_frame_t *frame, AlgoOutputData_t *out)
{
    AlgoInputData_t input = {0};
    input.envSample = frame->env;
    for (uint8_t i = 0; i < frame->count; i++)
    {
        input.ppgSample = (int32_t)(frame->samples[i] & 0x0FFFu);
        Algo_Input(&input, HRM_GAP_MS, SPORT_TYPE_PERIODIC_MONITORING,
                   HRM_SURFACE_RECOG, HRM_OPTICAL_AID);
    }
    memset(out, 0, sizeof(*out));
    Algo_Output(out);
}

static int open_mode(posix_hrm_mode_t mode)
{
    return posix_ioctl(s_fd, POSIX_HRM_IOCTL_OPEN, &mode) == POSIX_OK ? 0 : -EIO;
}

static void close_sensor(void)
{
    if (s_fd != POSIX_FD_NULL)
    {
        (void)posix_ioctl(s_fd, POSIX_HRM_IOCTL_STOP, NULL);
    }
}

static void hr_spot(void)
{
    s_hr_active = true;
    if (open_mode(POSIX_HRM_MODE_HR) != 0)
    {
        state_set_error(-EIO);
        state_set_hr_status(APP_HEALTH_READING_FAULT);
        s_stop_hr = false;
        s_hr_active = false;
        APP_LOGW("HR open failed");
        return;
    }

    hrm_session_t session = {0};
    session.started_ms = (uint32_t)os_sys_time_get();
    session.worn = true;
    Algo_Init();
    state_set_error(0);
    state_set_hr_measuring(true);
    state_set_hr_status(hr_has_result() ? APP_HEALTH_READING_VALID
                                        : APP_HEALTH_READING_PENDING);
    APP_LOGI("HR spot started");

    bool first_publish = true;
    while (!s_suspended && !s_stop_hr && s_state.sensor_present)
    {
        const uint32_t now = (uint32_t)os_sys_time_get();
        if (now - session.started_ms >= HRM_SPOT_WINDOW_MS ||
            (session.first_hr_ms != 0u && now - session.first_hr_ms >= HRM_SPOT_SETTLE_MS))
        {
            break;
        }

        posix_hrm_frame_t frame;
        if (posix_ioctl(s_fd, POSIX_HRM_IOCTL_READ_FRAME, &frame) != POSIX_OK)
        {
            state_set_error(-EIO);
            state_set_hr_status(APP_HEALTH_READING_FAULT);
            APP_LOGW("HR frame read failed");
            break;
        }

        if (frame.wear_changed)
        {
            session.worn = frame.worn;
            Algo_Init();
            if (!session.worn)
            {
                publish_hr(0u, false);
                APP_LOGI("HR sensor not worn (ps=%u env=%u)", frame.ps, frame.env);
            }
            else
            {
                /* Re-worn: give the pulse vote a fresh window before contact fails. */
                session.last_pulse_ms = now;
                state_set_hr_status(hr_has_result() ? APP_HEALTH_READING_VALID
                                                    : APP_HEALTH_READING_PENDING);
            }
        }
        if (frame.wear_changed || session.polls >= HRM_WEAR_SETTLE_POLLS)
        {
            state_set_wear(true, session.worn);
            note_wear_hint(&frame, session.worn);
        }
        if (!session.worn &&
            (frame.wear_changed || session.polls >= HRM_WEAR_SETTLE_POLLS))
        {
            state_set_hr_status(frame.ps >= HRM_CONTACT_PS_MIN
                                    ? APP_HEALTH_READING_BAD_CONTACT
                                    : APP_HEALTH_READING_NOT_WORN);
            /* A settled off-wrist result will not produce a pulse. Stop now
             * instead of holding the shared PPG service for the full 60 s,
             * which would delay queued SpO2 acquisitions. */
            break;
        }

        if (session.worn && frame.count > 0u)
        {
            AlgoOutputData_t out;
            run_algorithm(&frame, &out);
            const int32_t hr = out.hrData;
            session.last_p2p = frame_p2p(&frame);
            session.pulse = pulse_vote(&session, session.last_p2p);
            if (session.pulse)
            {
                session.last_pulse_ms = now;
            }

            if (session.pulse && hr > 0 && hr < 256)
            {
                publish_hr((uint8_t)hr, true);
                state_set_hr_status(APP_HEALTH_READING_VALID);
                if (session.first_hr_ms == 0u)
                {
                    session.first_hr_ms = now;
                    APP_LOGI("HR first value %ld bpm, rel=%ld p2p=%u",
                             (long)hr, (long)out.reliability,
                             (unsigned)session.last_p2p);
                }
                first_publish = false;
            }
            else if (!first_publish)
            {
                publish_hr(0u, false);
                state_set_hr_status(
                    (now - session.last_pulse_ms >= HRM_CONTACT_LOST_MS)
                        ? APP_HEALTH_READING_BAD_CONTACT
                        : APP_HEALTH_READING_PENDING);
            }
        }

        session.polls++;
        if ((session.polls % 10u) == 0u)
        {
            APP_LOGI("HR worn=%d n=%u ppg=%u p2p=%u ps=%u pulse=%d",
                     (int)session.worn, frame.count,
                     frame.count ? (unsigned)(frame.samples[frame.count - 1u] & 0x0FFFu) : 0u,
                     (unsigned)session.last_p2p, frame.ps, (int)session.pulse);
        }
        os_delay(800u);
    }

    close_sensor();
    if (session.first_hr_ms == 0u)
    {
        publish_hr(0u, false);
    }
    const bool has_result = hr_has_result();
    if (s_suspended)
    {
        state_set_hr_status(has_result ? APP_HEALTH_READING_VALID
                                       : APP_HEALTH_READING_SUSPENDED);
    }
    else if (s_stop_hr)
    {
        state_set_hr_status(has_result ? APP_HEALTH_READING_VALID
                                       : APP_HEALTH_READING_NONE);
    }
    else if (!has_result && !state_hr_status_is(APP_HEALTH_READING_NOT_WORN) &&
             !state_hr_status_is(APP_HEALTH_READING_BAD_CONTACT) &&
             !state_hr_status_is(APP_HEALTH_READING_FAULT))
    {
        state_set_hr_status(APP_HEALTH_READING_TIMEOUT);
    }
    state_set_wear(false, false);
    state_set_hr_measuring(false);
    s_hr_active = false;
    s_stop_hr = false;
    const uint32_t period_ms =
        auto_monitor_period_ms(APP_SETTING_ID_HEALTH_HR_AUTO);
    s_next_hr_ms = (uint32_t)os_sys_time_get() + period_ms;
    APP_LOGI("HR spot stopped, next in %u s", (unsigned)(period_ms / 1000u));
}

typedef enum
{
    SPO2_GATE_WORN = 0,
    SPO2_GATE_NOT_WORN,
    SPO2_GATE_FAULT,
    SPO2_GATE_ABORTED,
} spo2_gate_t;

/* Probe wear in HR mode before powering both SpO2 LEDs. */
static spo2_gate_t spo2_wear_gate(void)
{
    if (open_mode(POSIX_HRM_MODE_HR) != 0)
    {
        state_set_error(-EIO);
        state_set_spo2_status(APP_HEALTH_READING_FAULT);
        APP_LOGW("SpO2 wear check open failed");
        return SPO2_GATE_FAULT;
    }

    bool known = false;
    bool worn = false;
    bool fault = false;
    uint8_t worn_ps = 0u;
    for (uint8_t polls = 0u; polls < HRM_SPO2_GATE_POLLS; polls++)
    {
        if (s_suspended || s_stop_spo2)
        {
            break;
        }
        posix_hrm_frame_t frame;
        if (posix_ioctl(s_fd, POSIX_HRM_IOCTL_READ_FRAME, &frame) != POSIX_OK)
        {
            state_set_error(-EIO);
            state_set_spo2_status(APP_HEALTH_READING_FAULT);
            APP_LOGW("SpO2 wear check frame read failed");
            fault = true;
            break;
        }
        if (frame.wear_changed || polls >= HRM_WEAR_SETTLE_POLLS)
        {
            worn = frame.worn;
            worn_ps = frame.ps;
            known = true;
            state_set_wear(true, worn);
            note_wear_hint(&frame, worn);
            break;
        }
        os_delay(800u);
    }
    close_sensor();

    if (fault)
    {
        return SPO2_GATE_FAULT;
    }
    if (s_suspended || s_stop_spo2 || !known)
    {
        return SPO2_GATE_ABORTED;
    }
    if (!worn)
    {
        state_set_spo2_status(worn_ps >= HRM_CONTACT_PS_MIN
                                  ? APP_HEALTH_READING_BAD_CONTACT
                                  : APP_HEALTH_READING_NOT_WORN);
        APP_LOGI("SpO2 skipped: not worn");
        return SPO2_GATE_NOT_WORN;
    }
    return SPO2_GATE_WORN;
}

static void spo2_spot(void)
{
    s_spo2_active = true;
    state_set_error(0);
    state_set_spo2_measuring(true);
    state_set_spo2_status(APP_HEALTH_READING_PENDING);
    clear_spo2_pct();

    const spo2_gate_t gate = spo2_wear_gate();
    bool have_pct = false;
    uint8_t pct = 0u;
    uint8_t pct_min = 0u;
    uint8_t pct_max = 0u;

    if (gate == SPO2_GATE_WORN)
    {
        if (open_mode(POSIX_HRM_MODE_SPO2) != 0)
        {
            state_set_error(-EIO);
            state_set_spo2_status(APP_HEALTH_READING_FAULT);
            APP_LOGW("SpO2 open failed");
        }
        else
        {
            uint16_t last_red = 0u;
            uint16_t last_ir = 0u;
            bool raw_ok = false;
            uint32_t samples = 0u;
            uint32_t bad_reads = 0u;
            spo2AlgoInit_16bit();

            const uint32_t started_ms = (uint32_t)os_sys_time_get();
            uint32_t next_ms = started_ms;
            while (!s_suspended && !s_stop_spo2 &&
                   (uint32_t)((uint32_t)os_sys_time_get() - started_ms) <
                       HRM_SPO2_WINDOW_MS)
            {
                posix_hrm_spo2_t sample = {0};
                if (posix_ioctl(s_fd, POSIX_HRM_IOCTL_READ_SPO2, &sample) ==
                        POSIX_OK &&
                    (sample.red != 0u || sample.ir != 0u))
                {
                    raw_ok = true;
                    bad_reads = 0u;
                    samples++;
                    last_red = sample.red;
                    last_ir = sample.ir;

                    const int32_t v = spo2Algo_16bit((int32_t)sample.red,
                                                       (int32_t)sample.ir, 1);
                    if (v > 0 && v <= 100)
                    {
                        have_pct = true;
                        pct = (uint8_t)v;
                        if (pct_min == 0u || pct < pct_min)
                        {
                            pct_min = pct;
                        }
                        if (pct_max == 0u || pct > pct_max)
                        {
                            pct_max = pct;
                        }
                        if (state_spo2_status_is(APP_HEALTH_READING_PENDING))
                        {
                            state_set_spo2_status(APP_HEALTH_READING_VALID);
                        }
                        publish_spo2_pct(pct, pct_max, pct_min);
                    }
                }
                else if (++bad_reads >= HRM_SPO2_MAX_BAD_READS)
                {
                    APP_LOGW("SpO2 read failed %u times in a row",
                             (unsigned)bad_reads);
                    break;
                }

                next_ms += HRM_SPO2_SAMPLE_MS;
                const uint32_t now_ms = (uint32_t)os_sys_time_get();
                if ((int32_t)(next_ms - now_ms) > 0)
                {
                    os_delay(next_ms - now_ms);
                }
                else
                {
                    next_ms = now_ms;
                }
            }
            close_sensor();

            if (raw_ok)
            {
                publish_spo2_raw(last_red, last_ir);
            }
            if (have_pct)
            {
                APP_LOGI("SpO2 pct=%u min=%u max=%u samples=%u",
                         (unsigned)pct, (unsigned)pct_min,
                         (unsigned)pct_max, (unsigned)samples);
            }
            else if (raw_ok)
            {
                APP_LOGW("SpO2 algo gave no value (%u samples)",
                         (unsigned)samples);
            }
            else if (!s_suspended && !s_stop_spo2)
            {
                state_set_error(-EIO);
                state_set_spo2_status(APP_HEALTH_READING_FAULT);
                APP_LOGW("SpO2 raw acquisition failed");
            }
        }
    }

    if (have_pct)
    {
        state_set_spo2_status(APP_HEALTH_READING_VALID);
    }
    else if (s_suspended)
    {
        state_set_spo2_status(APP_HEALTH_READING_SUSPENDED);
    }
    else if (s_stop_spo2)
    {
        state_set_spo2_status(APP_HEALTH_READING_NONE);
    }
    else if (state_spo2_status_is(APP_HEALTH_READING_PENDING))
    {
        state_set_spo2_status(APP_HEALTH_READING_TIMEOUT);
    }
    state_set_wear(false, false);
    state_set_spo2_measuring(false);
    s_spo2_active = false;
    s_stop_spo2 = false;
    s_next_spo2_ms = (uint32_t)os_sys_time_get() +
        auto_monitor_period_ms(APP_SETTING_ID_HEALTH_SPO2_AUTO);
}

static void hrm_task(void *param)
{
    (void)param;
    (void)posix_port_init_all();
    while (s_fd == POSIX_FD_NULL)
    {
        s_fd = posix_open(HRM_DEVICE_PATH);
        if (s_fd == POSIX_FD_NULL)
        {
            state_set_error(-ENODEV);
            APP_LOGW("cannot open %s, retrying", TRACE_STRING(HRM_DEVICE_PATH));
            os_delay(5000u);
        }
    }

    s_next_hr_ms = (uint32_t)os_sys_time_get() + HRM_FIRST_SPOT_MS;
    s_next_spo2_ms = (uint32_t)os_sys_time_get() + HRM_FIRST_SPO2_MS;

    for (;;)
    {
        if (s_suspended)
        {
            s_hr_requested = false;
            s_spo2_requested = false;
            if (state_hr_status_is(APP_HEALTH_READING_PENDING))
            {
                state_set_hr_status(APP_HEALTH_READING_SUSPENDED);
            }
            if (state_spo2_status_is(APP_HEALTH_READING_PENDING))
            {
                state_set_spo2_status(APP_HEALTH_READING_SUSPENDED);
            }
            os_delay(200u);
            continue;
        }

        if (!s_state.sensor_present && !probe_sensor())
        {
            s_hr_requested = false;
            s_spo2_requested = false;
            if (state_hr_status_is(APP_HEALTH_READING_PENDING))
            {
                state_set_hr_status(APP_HEALTH_READING_FAULT);
            }
            if (state_spo2_status_is(APP_HEALTH_READING_PENDING))
            {
                state_set_spo2_status(APP_HEALTH_READING_FAULT);
            }
            s_next_hr_ms = (uint32_t)os_sys_time_get() + 30000u;
            s_next_spo2_ms = s_next_hr_ms;
            os_delay(500u);
            continue;
        }

        const uint32_t now = (uint32_t)os_sys_time_get();
        const bool hr_auto_due =
            auto_monitor_active(APP_SETTING_ID_HEALTH_HR_AUTO) &&
            time_reached(now, s_next_hr_ms);
        if (s_hr_requested || hr_auto_due)
        {
            s_hr_requested = false;
            hr_spot();
            continue;
        }

        const bool spo2_auto_due =
            auto_monitor_active(APP_SETTING_ID_HEALTH_SPO2_AUTO) &&
            time_reached(now, s_next_spo2_ms);
        if (s_spo2_requested || spo2_auto_due)
        {
            s_spo2_requested = false;
            spo2_spot();
            continue;
        }

        os_delay(200u);
    }
}

int health_hrm_start(void)
{
    if (s_task != NULL)
    {
        return 0;
    }
    memset(&s_state, 0, sizeof(s_state));
    if (!os_task_create(&s_task, "hrm", hrm_task, NULL,
                        HRM_TASK_STACK, HRM_TASK_PRIO))
    {
        s_task = NULL;
        return -ENOMEM;
    }
    return 0;
}

void health_hrm_set_suspended(bool suspended)
{
    s_suspended = suspended;
    uint32_t key = os_lock();
    bool changed = s_state.suspended != suspended;
    s_state.suspended = suspended;
    os_unlock(key);
    if (changed)
    {
        notify_health_changed();
    }
    APP_LOGI("sensor %s", TRACE_STRING(suspended ? "suspended" : "resumed"));
}

void health_hrm_start_heart_rate(void)
{
    /* A result from before this request must not read as the new one. */
    publish_hr(0u, false);
    if (s_suspended)
    {
        state_set_hr_status(APP_HEALTH_READING_SUSPENDED);
        return;
    }
    state_set_hr_status(APP_HEALTH_READING_PENDING);
    s_hr_requested = true;
    s_stop_hr = false;
}

void health_hrm_stop_heart_rate(void)
{
    uint32_t key = os_lock();
    bool active = s_state.hr_measuring || s_hr_active;
    bool requested = s_hr_requested;
    s_hr_requested = false;
    if (active)
    {
        s_stop_hr = true;
    }
    os_unlock(key);

    if (!active && requested)
    {
        state_set_hr_status(hr_has_result() ? APP_HEALTH_READING_VALID
                                            : APP_HEALTH_READING_NONE);
    }
}

void health_hrm_start_spo2(void)
{
    if (s_suspended)
    {
        state_set_spo2_status(spo2_has_pct() ? APP_HEALTH_READING_VALID
                                             : APP_HEALTH_READING_SUSPENDED);
        return;
    }
    state_set_spo2_status(APP_HEALTH_READING_PENDING);
    s_spo2_requested = true;
    s_stop_spo2 = false;
}

void health_hrm_stop_spo2(void)
{
    uint32_t key = os_lock();
    bool active = s_state.spo2_measuring || s_spo2_active;
    bool requested = s_spo2_requested;
    s_spo2_requested = false;
    if (active)
    {
        s_stop_spo2 = true;
    }
    os_unlock(key);

    if (!active && requested)
    {
        state_set_spo2_status(spo2_has_pct() ? APP_HEALTH_READING_VALID
                                             : APP_HEALTH_READING_NONE);
    }
}

bool health_hrm_take_reading(uint8_t *bpm)
{
    const uint32_t key = os_lock();
    *bpm = s_unread_bpm;
    s_unread_bpm = 0u;
    os_unlock(key);
    return *bpm != 0u;
}

bool health_hrm_get_wear_hint(bool *worn, uint32_t *age_ms)
{
    const uint32_t now = (uint32_t)os_sys_time_get();
    const uint32_t key = os_lock();
    const bool known = s_wear_hint_known;
    *worn = s_wear_hint_worn;
    *age_ms = now - s_wear_hint_ms;
    os_unlock(key);
    return known;
}

void health_hrm_get_state(app_health_hrm_state_t *out)
{
    if (out == NULL)
    {
        return;
    }
    uint32_t key = os_lock();
    *out = s_state;
    os_unlock(key);
}
