/*
 * app_power.c
 *
 * Battery gauge and charger state of the C18 screenless band:
 *   - battery voltage: ADC channel 5 (P2_5), external 1830/330 divider,
 *     high-impedance bypass input (same conversion as the C18 reference)
 *   - charger detect: ADC channel 1 (P2_1), LP4069P CHG_DET ladder
 *
 * A 1 s timer samples both, publishes EVT_POWER_LEVEL / EVT_POWER_CHARGING on
 * change, publishes EVT_POWER_LOW on the edge into the low-battery band and
 * answers EVT_POWER_VOLTAGE_REQ with EVT_POWER_VOLTAGE_RSP for the L2 factory
 * battery query. The cache is shared with the timer task, so every access is
 * taken under os_lock().
 */
#include "app_power.h"
#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"

#include "posix.h"
#include "ioctls/posix_ioctl_adc.h"
#include "posix_port.h"
#include "posix_port_adc.h"

#include <stdbool.h>
#include <stdint.h>

#include <os_timer.h>
#include <os_sync.h>

APP_LOG_MODULE_REGISTER(app_power);

#define POWER_ADC_DEV_PATH          "/dev/adc0"
#define POWER_BATTERY_ADC_CHANNEL   5u      /* P2_5 */
#define POWER_CHARGER_ADC_CHANNEL   1u      /* P2_1 */
#define POWER_BATTERY_DIV_NUM       1830    /* C18 battery divider */
#define POWER_BATTERY_DIV_DEN       330
#define POWER_POLL_MS               1000u
#define POWER_TIMER_ID              1u
#define POWER_LOW_THRESHOLD         20u

/* LP4069P CHG_DET ladder, same thresholds as the C18 charger driver:
 * >= 2500 mV unplugged, < 1150/1250 mV charging, in between charge complete. */
#define POWER_CHARGE_ABSENT_MV      2500
#define POWER_CHARGE_PRESENT_MV     1150
#define POWER_CHARGE_HYST_MV        1250

#define POWER_TABLE_ROWS            15u

enum
{
    POWER_CHG_NONE = 0,
    POWER_CHG_IN,
    POWER_CHG_FULL,
};

/* C18 discharge / charging curves: {mV, percent}. */
static const uint16_t s_table_discharge[POWER_TABLE_ROWS][2] =
{
    {4050, 100}, {3973, 90}, {3869, 80}, {3777, 70}, {3702, 60},
    {3642, 50},  {3609, 40}, {3579, 30}, {3536, 20}, {3483, 12},
    {3467, 10},  {3442, 7},  {3408, 4},  {3371, 2},  {3288, 0},
};

static const uint16_t s_table_charging[POWER_TABLE_ROWS][2] =
{
    {4160, 100}, {4094, 90}, {4044, 80}, {4005, 70}, {3972, 60},
    {3942, 50},  {3914, 40}, {3891, 30}, {3857, 20}, {3807, 12},
    {3794, 10},  {3766, 7},  {3684, 4},  {3571, 2},  {3406, 0},
};

static posix_fd_t s_adc_fd = POSIX_FD_NULL;
static void      *s_timer;

static bool     s_have_voltage;
static bool     s_have_level;
static uint16_t s_voltage_mv;
static uint8_t  s_level;

static uint8_t  s_chg_sample;
static uint8_t  s_chg_state;
static bool     s_have_charging;
static bool     s_low;
static bool     s_low_known;
static bool     s_publish_enabled;

static uint8_t power_table_level(const uint16_t table[POWER_TABLE_ROWS][2], uint32_t mv)
{
    if (mv >= table[0][0])
    {
        return (uint8_t)table[0][1];
    }
    if (mv <= table[POWER_TABLE_ROWS - 1u][0])
    {
        return 0u;
    }
    for (uint8_t i = 1u; i < POWER_TABLE_ROWS; i++)
    {
        if (mv >= table[i][0])
        {
            const uint32_t mv_lo = table[i][0];
            const uint32_t mv_hi = table[i - 1u][0];
            const uint32_t lv_lo = table[i][1];
            const uint32_t lv_hi = table[i - 1u][1];
            return (uint8_t)(((mv - mv_lo) * (lv_hi - lv_lo)) / (mv_hi - mv_lo) + lv_lo);
        }
    }
    return 0u;
}

static bool power_read_channel(unsigned long cmd, int channel, int *out)
{
    if (s_adc_fd == POSIX_FD_NULL)
    {
        return false;
    }
    int value = channel;
    if (posix_ioctl(s_adc_fd, cmd, &value) < 0)
    {
        return false;
    }
    *out = value;
    return true;
}

static void power_update_charger(void)
{
    int min_mv;
    if (!power_read_channel(POSIX_ADC_IOCTL_READ_CHANNEL_MV,
                            (int)POWER_CHARGER_ADC_CHANNEL, &min_mv))
    {
        return;
    }

    uint32_t key = os_lock();
    uint8_t next;
    if (min_mv >= POWER_CHARGE_ABSENT_MV)
    {
        next = POWER_CHG_NONE;
    }
    else if (s_chg_state == POWER_CHG_FULL)
    {
        /* Latch "full" until the charger is unplugged. */
        next = POWER_CHG_FULL;
    }
    else if (min_mv < ((s_chg_sample == POWER_CHG_IN)
                       ? POWER_CHARGE_HYST_MV : POWER_CHARGE_PRESENT_MV))
    {
        next = POWER_CHG_IN;
    }
    else
    {
        next = POWER_CHG_FULL;
    }

    /* The first sample seeds the state; later changes require two consecutive
     * samples before being committed. */
    const bool first = !s_have_charging;
    const bool changed = first
                         ? true
                         : (next == s_chg_sample && next != s_chg_state);
    if (first)
    {
        s_chg_state = next;
        s_have_charging = true;
    }
    else if (changed)
    {
        s_chg_state = next;
    }
    s_chg_sample = next;

    const uint8_t charging = (s_chg_state == POWER_CHG_IN) ? 1u : 0u;
    const bool ready = s_publish_enabled;
    os_unlock(key);

    if (changed && ready)
    {
        (void)app_event_publish(EVT_POWER_CHARGING, &charging, sizeof(charging));
        DBG_DIRECT("power: charger %s", charging ? "in" : "out");
    }
}

static void power_update_battery(void)
{
    int pin_mv;
    if (!power_read_channel(POSIX_ADC_IOCTL_READ_CHANNEL_BYPASS_MV,
                            (int)POWER_BATTERY_ADC_CHANNEL, &pin_mv) || pin_mv <= 0)
    {
        return;
    }

    const uint32_t raw_mv = (uint32_t)pin_mv * POWER_BATTERY_DIV_NUM / POWER_BATTERY_DIV_DEN;
    if (raw_mv < 2500u || raw_mv > 4500u)
    {
        APP_LOGW("battery sample out of range: pin %d mV -> %u mV",
                 pin_mv, (unsigned)raw_mv);
        return;
    }

    uint32_t key = os_lock();
    if (!s_have_voltage)
    {
        s_voltage_mv = (uint16_t)raw_mv;
        s_have_voltage = true;
    }
    else
    {
        /* Charging uses the fast 1/2 filter, discharging the slow 1/8 one. */
        uint16_t filtered;
        if (s_chg_state == POWER_CHG_IN)
        {
            filtered = (uint16_t)((s_voltage_mv + raw_mv) / 2u);
        }
        else
        {
            filtered = (uint16_t)((s_voltage_mv * 7u + raw_mv) / 8u);
        }
        s_voltage_mv = filtered;
    }

    uint8_t level;
    if (s_chg_state == POWER_CHG_IN)
    {
        level = power_table_level(s_table_charging, s_voltage_mv);
    }
    else if (s_chg_state == POWER_CHG_FULL)
    {
        level = 100u;
    }
    else
    {
        level = power_table_level(s_table_discharge, s_voltage_mv);
    }

    const bool level_changed = !s_have_level || level != s_level;
    if (level_changed)
    {
        s_level = level;
        s_have_level = true;
    }
    const bool low_now = level <= POWER_LOW_THRESHOLD;
    const bool low_edge = low_now && (!s_low_known || !s_low);
    s_low = low_now;
    s_low_known = true;
    const uint16_t voltage_now = s_voltage_mv;
    const bool ready = s_publish_enabled;
    os_unlock(key);

    if (!ready)
    {
        return;
    }

    if (level_changed)
    {
        (void)app_event_publish(EVT_POWER_LEVEL, &level, sizeof(level));
        DBG_DIRECT("power: batt %u mV %u%%", (unsigned)voltage_now, (unsigned)level);
    }
    if (low_edge)
    {
        (void)app_event_publish(EVT_POWER_LOW, NULL, 0u);
        DBG_DIRECT("power: low battery %u%%", (unsigned)level);
    }
}

static void power_timer_cb(void *param)
{
    (void)param;
    power_update_charger();
    power_update_battery();
}

static void on_power_voltage_req(app_event_id_t id, const void *payload,
                                 size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;

    int16_t mv = 0;
    (void)app_power_get_voltage_mv(&mv);
    (void)app_event_publish(EVT_POWER_VOLTAGE_RSP, &mv, sizeof(mv));
}

static int app_power_init(void)
{
    posix_port_init_all();
    s_adc_fd = posix_open(POWER_ADC_DEV_PATH);
    if (s_adc_fd == POSIX_FD_NULL)
    {
        APP_LOGE("open %s failed", TRACE_STRING(POWER_ADC_DEV_PATH));
        return -1;
    }

    if (app_event_subscribe(EVT_POWER_VOLTAGE_REQ,
                            on_power_voltage_req, NULL) != 0)
    {
        APP_LOGE("subscribe EVT_POWER_VOLTAGE_REQ failed");
        return -1;
    }

    /* Seed the cache so getters are valid from boot; initial values are not
     * broadcast (watch convention: consumers read them via the getters). */
    s_publish_enabled = false;
    power_update_charger();
    power_update_battery();
    s_publish_enabled = true;

    if (!os_timer_create(&s_timer, "power", POWER_TIMER_ID,
                         POWER_POLL_MS, true, power_timer_cb) ||
        !os_timer_start(&s_timer))
    {
        APP_LOGE("power timer create/start failed");
        return -1;
    }
    return 0;
}

bool app_power_get_battery(uint8_t *percent)
{
    if (percent == NULL)
    {
        return false;
    }
    uint32_t key = os_lock();
    const bool valid = s_have_level;
    if (valid)
    {
        *percent = s_level;
    }
    os_unlock(key);
    return valid;
}

bool app_power_get_charging(bool *charging)
{
    if (charging == NULL)
    {
        return false;
    }
    uint32_t key = os_lock();
    const bool valid = s_have_charging;
    if (valid)
    {
        *charging = (s_chg_state == POWER_CHG_IN);
    }
    os_unlock(key);
    return valid;
}

bool app_power_get_charger_state(uint8_t *state)
{
    if (state == NULL)
    {
        return false;
    }
    uint32_t key = os_lock();
    const bool valid = s_have_charging;
    if (valid)
    {
        *state = s_chg_state;
    }
    os_unlock(key);
    return valid;
}

bool app_power_get_voltage_mv(int16_t *millivolts)
{
    if (millivolts == NULL)
    {
        return false;
    }
    uint32_t key = os_lock();
    const bool valid = s_have_voltage;
    if (valid)
    {
        *millivolts = (int16_t)s_voltage_mv;
    }
    os_unlock(key);
    return valid;
}

const app_module_t app_power_module =
{
    .name = "power",
    .init = app_power_init,
};

APP_MODULE_REGISTER(app_power_module, 20);
