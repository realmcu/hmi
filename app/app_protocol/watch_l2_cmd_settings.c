#include "watch_l2_cmd_settings.h"
#include "watch_l2_cmd_factory.h"
#include "watch_l2_cmd_health.h"
#include "watch_l2.h"
#include "honey_protocol.h"
#include "honey_protocol_log.h"
#include "app_event.h"
#include "app_event_defs.h"
#include "app_setting.h"
#include "app_ble_ctrl.h"
#include "app_health.h"
#include "flashdb_registry.h"
#include <flashdb.h>
#include <gap.h>
#include <gap_bond_le.h>
#include <os_sched.h>
#include <os_sync.h>
#include <os_timer.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <time.h>

#include "posix.h"
#include "posix_port.h"
#include "ioctls/posix_ioctl_rtc.h"
#include "pm.h"
#include "wdg.h"
#ifdef CONFIG_RTK_BT_BREDR
#include "bt_bond.h"
#endif

static posix_fd_t s_rtc_fd = POSIX_FD_NULL;

#define SETTINGS_PHONE_OS_KV_KEY   "setting.phone_os"
#define SETTINGS_MESSAGE_VALUE_MAX APP_SETTING_WEATHER_MAX_LEN

static int rtc_set_epoch(uint32_t sec)
{
    if (s_rtc_fd == POSIX_FD_NULL)
    {
        (void)posix_port_init_all();
        s_rtc_fd = posix_open("/dev/rtc0");
    }
    if (s_rtc_fd == POSIX_FD_NULL)
    {
        return -1;
    }
    return posix_ioctl(s_rtc_fd, POSIX_RTC_IOCTL_SET_EPOCH, &sec) == POSIX_OK
         ? 0 : -1;
}

#if __has_include("app_ota.h")
#include "app_ota.h"
#define SETTINGS_HAVE_OTA 1
#else
#define SETTINGS_HAVE_OTA 0
#endif
#include "patch_header_check.h"
#include "ota_ext.h"

/* One record from app_ota_get_img_version(): 2 bytes image id + 8 bytes
 * T_VERSION_FORMAT on RTL87X3G. */
#define IMG_VERSION_REC_LEN     10
#define IMG_VERSION_MAX_RECS    18

#define SETTINGS_OPCODE_SET        0x00u
#define SETTINGS_OPCODE_READ       0x01u
#define SETTINGS_OPCODE_READ_RSP   0x02u
#define SETTINGS_OPCODE_NOTIFY     0x03u
#define SETTINGS_OPCODE_RESET      0x04u

/* No value table is defined for these identity fields in HoneyProtocol yet;
 * keep the values previously reported by this firmware. */
#define DEVICE_INFO_MODEL          0x0001u
#define DEVICE_INFO_PROTOCOL_VER   0x01u
#define DEVICE_INFO_HARDWARE_VER   0x01u
#define DEVICE_INFO_PLATFORM_ID    0x01u

#define DEVICE_INFO_SERIAL_MAX     32u
/* Opcode + fixed fields through the 1-byte serial length field. */
#define DEVICE_INFO_VALUE_BASE_LEN 18u
#define DEVICE_INFO_FRAME_MAX      (5u + DEVICE_INFO_VALUE_BASE_LEN + DEVICE_INFO_SERIAL_MAX)

#define FEATURE_BITMAP_LEN         16u
#define FEATURE_LIST_VALUE_LEN     (1u + FEATURE_BITMAP_LEN)
#define FEATURE_LIST_FRAME_LEN     (5u + FEATURE_LIST_VALUE_LEN)

#define DEVICE_CONTROL_DELAY_MS    1000u
#define DEVICE_CONTROL_TIMER_ID    0x34u
#define DEVICE_CONTROL_KV_BATCH    4u

static void *s_device_control_timer;
static bool s_device_control_pending;
static uint8_t s_device_control_action;

static bool handle_health_setting_notify(uint8_t key);
static bool handle_health_setting(const watch_l2_kv_t *kv);
static bool send_health_setting_with_opcode(uint8_t key, uint8_t opcode);

static bool phone_os_save(uint8_t phone_os)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (kvdb == NULL)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS phone OS kvdb unavailable");
        return false;
    }

    struct fdb_blob blob;
    fdb_err_t err = fdb_kv_set_blob(
        kvdb, SETTINGS_PHONE_OS_KV_KEY,
        fdb_blob_make(&blob, &phone_os, sizeof(phone_os)));
    if (err != FDB_NO_ERR)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS phone OS save failed err=%d", (int)err);
        return false;
    }
    return true;
}

static bool send_settings_message(uint8_t key, uint8_t opcode,
                                  const uint8_t *value, uint8_t value_len)
{
    if (value == NULL || value_len > SETTINGS_MESSAGE_VALUE_MAX)
    {
        return false;
    }

    uint8_t frame[5u + 1u + SETTINGS_MESSAGE_VALUE_MAX];
    frame[0] = WATCH_L2_CMD_SETTINGS;
    frame[1] = 0x00u;
    frame[2] = key;
    frame[3] = 0x00u;
    frame[4] = (uint8_t)(1u + value_len);
    frame[5] = opcode;
    memcpy(&frame[6], value, value_len);

    const bool ok = honey_protocol_send_with_ack(frame,
                                                  (uint16_t)(6u + value_len));
    if (!ok)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS key=0x%02x opcode=0x%02x send failed",
                           (unsigned)key, (unsigned)opcode);
    }
    return ok;
}

static bool send_settings_notify(uint8_t key, const uint8_t *value,
                                 uint8_t value_len)
{
    return send_settings_message(key, SETTINGS_OPCODE_NOTIFY, value,
                                 value_len);
}

static bool send_language_with_opcode(uint8_t opcode)
{
    const uint8_t value = app_setting_get_language();
    return send_settings_message(WATCH_L2_SET_LANGUAGE, opcode,
                                 &value, sizeof(value));
}

static bool send_display_format_with_opcode(uint8_t opcode)
{
    app_setting_display_format_t format;
    app_setting_get_display_format(&format);
    const uint8_t value[4] =
    {
        format.hour_format,
        format.date_format,
        format.distance_unit,
        format.weight_unit,
    };
    return send_settings_message(WATCH_L2_DISPLAY_FORMAT, opcode,
                                 value, sizeof(value));
}

static bool send_brightness_with_opcode(uint8_t opcode)
{
    const uint8_t value = app_setting_get_brightness();
    return send_settings_message(WATCH_L2_SET_BRIGHTNESS, opcode,
                                 &value, sizeof(value));
}

static bool send_screen_timeout_with_opcode(uint8_t opcode)
{
    const uint8_t value = app_setting_get_screen_timeout();
    return send_settings_message(WATCH_L2_SET_SCREEN_TIMEOUT, opcode,
                                 &value, sizeof(value));
}

static bool send_supported_languages_with_opcode(uint8_t opcode)
{
    size_t count = 0u;
    const uint8_t *languages = app_setting_supported_languages(&count);
    if (languages == NULL || count > (SETTINGS_MESSAGE_VALUE_MAX - 1u))
    {
        return false;
    }

    uint8_t value[SETTINGS_MESSAGE_VALUE_MAX];
    value[0] = (uint8_t)count;
    memcpy(&value[1], languages, count);
    return send_settings_message(WATCH_L2_SUPPORTED_LANGUAGES, opcode,
                                 value, (uint8_t)(1u + count));
}

/* Version of the image the device runs, read back from its header instead of
 * being baked in at compile time, so it always describes what was flashed. */
static uint64_t running_image_version(void)
{
    uint8_t buf[1 + IMG_VERSION_REC_LEN * IMG_VERSION_MAX_RECS] = {0};
    uint64_t version = 0;

#if SETTINGS_HAVE_OTA
    app_ota_get_img_version(buf, 0);     /* 0: active bank */
#endif
    uint8_t num = buf[0];
    if (num > IMG_VERSION_MAX_RECS)
    {
        num = IMG_VERSION_MAX_RECS;
    }
    for (uint8_t i = 0; i < num; i++)
    {
        const uint8_t *rec = &buf[1 + i * IMG_VERSION_REC_LEN];
        uint16_t img_id = (uint16_t)(rec[0] | (rec[1] << 8));
        if (img_id == (uint16_t)IMG_MCUAPP)
        {
            memcpy(&version, &rec[2], sizeof(version));
            break;
        }
    }
    return version;
}

static bool send_device_info_with_opcode(uint8_t opcode)
{
    const uint64_t ver = running_image_version();
    char serial[DEVICE_INFO_SERIAL_MAX + 1u];
    const size_t serial_len = watch_l2_factory_get_serial(serial, sizeof(serial));
    const uint16_t value_len = (uint16_t)(DEVICE_INFO_VALUE_BASE_LEN + serial_len);
    uint8_t frame[DEVICE_INFO_FRAME_MAX];
    uint16_t pos = 0u;

    frame[pos++] = WATCH_L2_CMD_SETTINGS;
    frame[pos++] = 0x00u;
    frame[pos++] = WATCH_L2_DEVICE_INFO;
    frame[pos++] = (uint8_t)(value_len >> 8);
    frame[pos++] = (uint8_t)value_len;
    frame[pos++] = opcode;

    frame[pos++] = (uint8_t)(DEVICE_INFO_MODEL >> 8);
    frame[pos++] = (uint8_t)DEVICE_INFO_MODEL;
    frame[pos++] = (uint8_t)((ver >> 56) & 0xffu);  /* major */
    frame[pos++] = (uint8_t)((ver >> 48) & 0xffu);  /* minor */
    frame[pos++] = (uint8_t)((ver >> 32) & 0xffu);  /* revision */

    /* The wire field is 16-bit; saturate instead of silently wrapping. */
    const uint32_t build = (uint32_t)(ver & 0xffffffffu);
    const uint16_t build16 = build > UINT16_MAX ? UINT16_MAX : (uint16_t)build;
    frame[pos++] = (uint8_t)(build16 >> 8);
    frame[pos++] = (uint8_t)build16;

    frame[pos++] = DEVICE_INFO_PROTOCOL_VER;
    frame[pos++] = DEVICE_INFO_HARDWARE_VER;
    frame[pos++] = DEVICE_INFO_PLATFORM_ID;

    uint8_t bd_addr[6] = {0};
    if (gap_get_param(GAP_PARAM_BD_ADDR, bd_addr) == GAP_CAUSE_SUCCESS)
    {
        for (uint8_t i = 0u; i < sizeof(bd_addr); i++)
        {
            frame[pos++] = bd_addr[(sizeof(bd_addr) - 1u) - i];
        }
    }
    else
    {
        memset(&frame[pos], 0, sizeof(bd_addr));
        pos += (uint16_t)sizeof(bd_addr);
    }

    frame[pos++] = (uint8_t)serial_len;
    if (serial_len > 0u)
    {
        memcpy(&frame[pos], serial, serial_len);
        pos += (uint16_t)serial_len;
    }

    if (!honey_protocol_send_with_ack(frame, pos))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS device info opcode=0x%02x send failed",
                           (unsigned)opcode);
        return false;
    }
    return true;
}

static void send_device_info(void)
{
    (void)send_device_info_with_opcode(SETTINGS_OPCODE_READ_RSP);
}

static void build_feature_bitmap(uint8_t bitmap[FEATURE_BITMAP_LEN])
{
    /* HoneyProtocol 0x02/0x31 leaves all 128 bit assignments TBD. Report
     * zeros rather than inventing capability bits for the phone. */
    memset(bitmap, 0, FEATURE_BITMAP_LEN);
}

static bool send_feature_list_with_opcode(uint8_t opcode)
{
    uint8_t frame[FEATURE_LIST_FRAME_LEN];

    frame[0] = WATCH_L2_CMD_SETTINGS;
    frame[1] = 0x00u;
    frame[2] = WATCH_L2_FEATURE_LIST;
    frame[3] = (uint8_t)(FEATURE_LIST_VALUE_LEN >> 8);
    frame[4] = (uint8_t)FEATURE_LIST_VALUE_LEN;
    frame[5] = opcode;
    build_feature_bitmap(&frame[6]);

    if (!honey_protocol_send_with_ack(frame, sizeof(frame)))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS feature list opcode=0x%02x send failed",
                           (unsigned)opcode);
        return false;
    }
    return true;
}

static void send_feature_list(void)
{
    (void)send_feature_list_with_opcode(SETTINGS_OPCODE_READ_RSP);
}

bool watch_l2_settings_notify_device_info(void)
{
    return send_device_info_with_opcode(SETTINGS_OPCODE_NOTIFY);
}

bool watch_l2_settings_notify_feature_list(void)
{
    return send_feature_list_with_opcode(SETTINGS_OPCODE_NOTIFY);
}

bool watch_l2_settings_notify_supported_languages(void)
{
    return send_supported_languages_with_opcode(SETTINGS_OPCODE_NOTIFY);
}

static void settings_goal_to_wire(const app_setting_goal_t *goal,
                                  uint8_t raw[APP_SETTING_GOAL_LEN]);

static void on_setting_changed(app_event_id_t id, const void *payload,
                               size_t len, void *user)
{
    (void)id;
    (void)user;

    if (payload == NULL || len != sizeof(uint8_t))
    {
        return;
    }

    const uint8_t setting_id = *(const uint8_t *)payload;
    if (handle_health_setting_notify(setting_id))
    {
        return;
    }

    switch (setting_id)
    {
    case APP_SETTING_ID_LANGUAGE:
        (void)send_language_with_opcode(SETTINGS_OPCODE_NOTIFY);
        break;
    case APP_SETTING_ID_DISPLAY_FORMAT:
        (void)send_display_format_with_opcode(SETTINGS_OPCODE_NOTIFY);
        break;
    case APP_SETTING_ID_BRIGHTNESS:
        (void)send_brightness_with_opcode(SETTINGS_OPCODE_NOTIFY);
        break;
    case APP_SETTING_ID_SCREEN_TIMEOUT:
        (void)send_screen_timeout_with_opcode(SETTINGS_OPCODE_NOTIFY);
        break;
    case APP_SETTING_ID_POWER_SAVE:
    {
        const uint8_t value = app_setting_get_power_save();
        (void)send_settings_message(WATCH_L2_SET_POWER_SAVE,
                                    SETTINGS_OPCODE_NOTIFY, &value, 1u);
        break;
    }
    case APP_SETTING_ID_USER_PROFILE:
    {
        app_setting_body_profile_t profile;
        app_setting_get_body_profile(&profile);
        if (profile.revision == 0u)
        {
            break; /* cleared on unbind: nothing to report */
        }
        uint8_t value[APP_SETTING_USER_PROFILE_LEN];
        app_setting_get_user_profile(value);
        (void)send_settings_message(WATCH_L2_SET_USER_PROFILE,
                                    SETTINGS_OPCODE_NOTIFY, value,
                                    (uint8_t)sizeof(value));
        break;
    }
    case APP_SETTING_ID_GOAL:
    {
        app_setting_goal_t goal;
        app_setting_get_goal(&goal);
        uint8_t raw[APP_SETTING_GOAL_LEN];
        settings_goal_to_wire(&goal, raw);
        (void)send_settings_message(WATCH_L2_SET_GOAL, SETTINGS_OPCODE_NOTIFY,
                                    raw, (uint8_t)sizeof(raw));
        break;
    }
    case APP_SETTING_ID_HANDEDNESS:
    {
        const uint8_t value = app_setting_get_handedness();
        (void)send_settings_message(WATCH_L2_SET_HANDEDNESS,
                                    SETTINGS_OPCODE_NOTIFY, &value, 1u);
        break;
    }
    case APP_SETTING_ID_FEMALE_HEALTH:
    {
        uint8_t value[APP_SETTING_FEMALE_HEALTH_LEN];
        app_setting_get_female_health(value);
        (void)send_settings_message(WATCH_L2_SET_FEMALE_HEALTH,
                                    SETTINGS_OPCODE_NOTIFY, value,
                                    (uint8_t)sizeof(value));
        break;
    }
    case APP_SETTING_ID_HEALTH_DISPLAY:
    {
        uint8_t value[APP_SETTING_HEALTH_DISPLAY_LEN];
        app_setting_get_health_display(value);
        (void)send_settings_message(WATCH_L2_SET_HEALTH_DISPLAY,
                                    SETTINGS_OPCODE_NOTIFY, value,
                                    (uint8_t)sizeof(value));
        break;
    }
    case APP_SETTING_ID_NOTIFY_SWITCH:
    {
        uint8_t value[APP_SETTING_NOTIFY_SWITCH_LEN];
        app_setting_get_notify_switch(value);
        (void)send_settings_message(WATCH_L2_SET_NOTIFY_SWITCH,
                                    SETTINGS_OPCODE_NOTIFY, value,
                                    (uint8_t)sizeof(value));
        break;
    }
    default:
        break;
    }
}

static void on_user_bound(app_event_id_t id, const void *payload,
                          size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;

    /* Protocol 0x02 opcode 0x03 is reported after a successful login/bind.
     * This is also the point after an OTA reboot when the phone can observe
     * the new firmware version. */
    (void)watch_l2_settings_notify_device_info();
    (void)watch_l2_settings_notify_feature_list();
    (void)watch_l2_settings_notify_supported_languages();
}

static bool device_control_busy(void)
{
    if (watch_l2_health_sync_is_active())
    {
        return true;
    }
#if SETTINGS_HAVE_OTA
    if (app_ota_dfu_is_busy() || app_ota_mode_check() ||
        app_ota_reset_check())
    {
        return true;
    }
#endif
    return false;
}

static bool device_control_is_pending(uint8_t action)
{
    const uint32_t lock = os_lock();
    const bool pending = s_device_control_pending &&
                         s_device_control_action == action;
    os_unlock(lock);
    return pending;
}

static void device_control_clear(uint8_t action)
{
    const uint32_t lock = os_lock();
    if (s_device_control_pending && s_device_control_action == action)
    {
        s_device_control_pending = false;
    }
    os_unlock(lock);
}

static bool kv_has_prefix(const char *key, const char *prefix)
{
    return strncmp(key, prefix, strlen(prefix)) == 0;
}

/* Manufacturing calibration/config and FlashDB schema keys are not user
 * settings. BF directory entries are removed through fdb_bf_reset(). */
static bool kv_is_protected(const char *key)
{
    return kv_has_prefix(key, "fac.") ||
           kv_has_prefix(key, "flashdb.") ||
           kv_has_prefix(key, "bf/");
}

static uint32_t collect_user_kv_keys(fdb_kvdb_t kvdb,
                                     char keys[][FDB_KV_NAME_MAX],
                                     uint32_t capacity)
{
    struct fdb_kv_iterator it;
    uint32_t n = 0u;

    fdb_kv_iterator_init(kvdb, &it);
    while (n < capacity && fdb_kv_iterate(kvdb, &it))
    {
        const fdb_kv_t kv = &it.curr_kv;
        if (kv->name_len == 0u || kv->name_len >= FDB_KV_NAME_MAX)
        {
            continue;
        }

        char *key = keys[n];
        memcpy(key, kv->name, kv->name_len);
        key[kv->name_len] = '\0';
        if (!kv_is_protected(key))
        {
            n++;
        }
    }
    return n;
}

static bool clear_user_kv(void)
{
    fdb_kvdb_t kvdb = flashdb_registry_get_env_kvdb();
    if (kvdb == NULL)
    {
        return false;
    }

    for (;;)
    {
        char keys[DEVICE_CONTROL_KV_BATCH][FDB_KV_NAME_MAX];
        const uint32_t n = collect_user_kv_keys(
            kvdb, keys, DEVICE_CONTROL_KV_BATCH);
        if (n == 0u)
        {
            return true;
        }

        for (uint32_t i = 0u; i < n; i++)
        {
            const fdb_err_t err = fdb_kv_del(kvdb, keys[i]);
            if (err != FDB_NO_ERR && err != FDB_KV_NAME_ERR)
            {
                HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL clear KV failed key=%s err=%d",
                                   keys[i], (int)err);
                return false;
            }
        }
    }
}

static bool clear_asset_bf(void)
{
#ifdef FDB_USING_BF
    fdb_bf_t bf = flashdb_registry_get_asset_bf();
    if (bf == NULL)
    {
        return false;
    }

    uint32_t removed = 0u;
    const fdb_err_t err = fdb_bf_reset(bf, FDB_BF_RESET_DIR_ONLY, &removed);
    if (err != FDB_NO_ERR)
    {
        HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL BF reset failed err=%d", (int)err);
        return false;
    }
    HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL BF entries removed=%u",
                       (unsigned)removed);
#endif
    return true;
}

static bool factory_reset_device_data(void)
{
    if (app_health_factory_reset() != 0)
    {
        HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL health reset failed");
        return false;
    }
    if (!clear_asset_bf())
    {
        return false;
    }
    if (!clear_user_kv())
    {
        HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL user KV reset failed");
        return false;
    }
    return true;
}

static void on_device_control_execute(app_event_id_t id, const void *payload,
                                      size_t len, void *user)
{
    (void)id;
    (void)user;

    if (payload == NULL || len != sizeof(uint8_t))
    {
        return;
    }

    const uint8_t action = *(const uint8_t *)payload;
    if (!device_control_is_pending(action))
    {
        return;
    }
    if (device_control_busy())
    {
        device_control_clear(action);
        HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL action=0x%02x aborted: busy",
                           (unsigned)action);
        return;
    }

    switch (action)
    {
    case WATCH_L2_DEVICE_CONTROL_REBOOT:
        device_control_clear(action);
        HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL execute reboot");
        app_health_flush();
        (void)app_ble_ctrl_disconnect();
        chip_reset(RESET_ALL);
        break;

    case WATCH_L2_DEVICE_CONTROL_POWER_OFF:
        device_control_clear(action);
        HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL execute power-off");
        app_health_flush();
        (void)app_ble_ctrl_disconnect();
        {
            const int32_t rc = power_mode_set(POWER_POWERDOWN_MODE);
            if (rc != 0)
            {
                HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL power-off failed rc=%d",
                                   (int)rc);
            }
        }
        break;

    case WATCH_L2_DEVICE_CONTROL_FACTORY:
        HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL execute factory-reset");
        if (!factory_reset_device_data())
        {
            device_control_clear(action);
            return;
        }
        device_control_clear(action);
        (void)app_ble_ctrl_disconnect();
        le_bond_clear_all_keys();
#ifdef CONFIG_RTK_BT_BREDR
        bt_bond_clear();
#endif
        chip_reset(RESET_ALL);
        break;

    default:
        device_control_clear(action);
        break;
    }
}

/* Timer expiry runs in ISR context. Publish the event and leave every
 * potentially blocking operation to app_task. */
static void on_device_control_timer(void *timer)
{
    (void)timer;

    const uint32_t lock = os_lock();
    if (!s_device_control_pending)
    {
        os_unlock(lock);
        return;
    }
    const uint8_t action = s_device_control_action;
    os_unlock(lock);

    if (app_event_publish_isr(EVT_DEVICE_CONTROL_EXECUTE,
                              &action, sizeof(action)) != 0)
    {
        device_control_clear(action);
    }
}

static void schedule_device_control(uint8_t action)
{
    const uint32_t lock = os_lock();
    if (s_device_control_pending)
    {
        const uint8_t pending_action = s_device_control_action;
        os_unlock(lock);
        HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL already pending action=0x%02x",
                           (unsigned)pending_action);
        return;
    }
    s_device_control_action = action;
    s_device_control_pending = true;
    os_unlock(lock);

    bool ok;
    if (s_device_control_timer == NULL)
    {
        ok = os_timer_create(&s_device_control_timer, "dev_ctrl",
                             DEVICE_CONTROL_TIMER_ID,
                             DEVICE_CONTROL_DELAY_MS, false,
                             on_device_control_timer);
        if (ok)
        {
            /* os_timer_create only allocates the timer; it must be started. */
            ok = os_timer_start(&s_device_control_timer);
        }
    }
    else
    {
        ok = os_timer_restart(&s_device_control_timer,
                              DEVICE_CONTROL_DELAY_MS);
    }

    if (!ok)
    {
        device_control_clear(action);
        HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL timer start failed action=0x%02x",
                           (unsigned)action);
        return;
    }
    HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL scheduled action=0x%02x delay=%ums",
                       (unsigned)action, (unsigned)DEVICE_CONTROL_DELAY_MS);
}

static void handle_device_control(const watch_l2_kv_t *kv)
{
    if (kv->val == NULL || kv->val_len != 2u)
    {
        HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL invalid value len=%u",
                           (unsigned)kv->val_len);
        return;
    }
    if (kv->val[0] != WATCH_L2_DEVICE_CONTROL_OPCODE_SET)
    {
        HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL invalid opcode=0x%02x",
                           (unsigned)kv->val[0]);
        return;
    }

    const uint8_t action = kv->val[1];
    if (action < WATCH_L2_DEVICE_CONTROL_REBOOT ||
        action > WATCH_L2_DEVICE_CONTROL_FACTORY)
    {
        HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL unsupported action=0x%02x",
                           (unsigned)action);
        return;
    }
    if (device_control_busy())
    {
        HONEY_PROTOCOL_LOG("L2 DEVICE_CTRL ignored action=0x%02x: busy",
                           (unsigned)action);
        return;
    }
    schedule_device_control(action);
}

static void handle_language_setting(const watch_l2_kv_t *kv)
{
    if (kv->val == NULL)
    {
        return;
    }

    if (kv->val_len == 1u && kv->val[0] == SETTINGS_OPCODE_READ)
    {
        (void)send_language_with_opcode(SETTINGS_OPCODE_READ_RSP);
        return;
    }

    if (kv->val_len != 2u)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS invalid language len=%u",
                           (unsigned)kv->val_len);
        return;
    }
    if (kv->val[0] != SETTINGS_OPCODE_SET)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS invalid language opcode=0x%02x",
                           (unsigned)kv->val[0]);
        return;
    }

    const uint8_t language = kv->val[1];
    if (!app_setting_language_supported(language))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS unsupported language=0x%02x",
                           (unsigned)language);
        return;
    }
    if (!app_setting_set_language(language))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS language save failed=0x%02x",
                           (unsigned)language);
    }
}

static void handle_display_format_setting(const watch_l2_kv_t *kv)
{
    if (kv->val == NULL)
    {
        return;
    }

    if (kv->val_len == 1u && kv->val[0] == SETTINGS_OPCODE_READ)
    {
        (void)send_display_format_with_opcode(SETTINGS_OPCODE_READ_RSP);
        return;
    }

    if (kv->val_len != 5u)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS invalid format len=%u",
                           (unsigned)kv->val_len);
        return;
    }
    if (kv->val[0] != SETTINGS_OPCODE_SET)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS invalid format opcode=0x%02x",
                           (unsigned)kv->val[0]);
        return;
    }

    const app_setting_display_format_t format =
    {
        .hour_format = kv->val[1],
        .date_format = kv->val[2],
        .distance_unit = kv->val[3],
        .weight_unit = kv->val[4],
    };
    if (!app_setting_display_format_valid(&format))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS invalid format values=%u,%u,%u,%u",
                           (unsigned)kv->val[1], (unsigned)kv->val[2],
                           (unsigned)kv->val[3], (unsigned)kv->val[4]);
        return;
    }
    if (!app_setting_set_display_format(&format))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS display format save failed");
    }
}

static void handle_supported_languages(const watch_l2_kv_t *kv)
{
    if (kv->val == NULL || kv->val_len != 1u)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS invalid supported-languages len=%u",
                           (unsigned)kv->val_len);
        return;
    }
    if (kv->val[0] != SETTINGS_OPCODE_READ)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS invalid supported-languages opcode=0x%02x",
                           (unsigned)kv->val[0]);
        return;
    }

    (void)send_supported_languages_with_opcode(SETTINGS_OPCODE_READ_RSP);
}

/* -------------------------------------------------------------------------
 * HoneyProtocol 0x02 settings: power save, profile, goal, handedness,
 * female health, health display, interval reminder, notification switch
 * and weather.
 * ---------------------------------------------------------------------- */

static bool settings_is_set(const watch_l2_kv_t *kv, size_t data_len)
{
    return kv->val != NULL &&
           kv->val_len == (uint16_t)(1u + data_len) &&
           kv->val[0] == SETTINGS_OPCODE_SET;
}

static bool settings_is_read(const watch_l2_kv_t *kv, size_t data_len)
{
    return kv->val != NULL &&
           kv->val_len == (uint16_t)(1u + data_len) &&
           kv->val[0] == SETTINGS_OPCODE_READ;
}

static uint16_t settings_get_u16(const uint8_t *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

static uint32_t settings_get_u32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void settings_put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void settings_put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void health_monitor_from_wire(const uint8_t *in,
                                     app_setting_health_monitor_t *out)
{
    out->enabled = in[0];
    out->start_hour = in[1];
    out->start_minute = in[2];
    out->end_hour = in[3];
    out->end_minute = in[4];
    out->interval_minutes = settings_get_u16(&in[5]);
}

static void health_monitor_to_wire(const app_setting_health_monitor_t *in,
                                   uint8_t *out)
{
    out[0] = in->enabled;
    out[1] = in->start_hour;
    out[2] = in->start_minute;
    out[3] = in->end_hour;
    out[4] = in->end_minute;
    settings_put_u16(&out[5], in->interval_minutes);
}

static void health_alert_from_wire(const uint8_t *in,
                                   app_setting_health_alert_t *out)
{
    out->high_enabled = in[0];
    out->high_threshold = settings_get_u16(&in[1]);
    out->low_enabled = in[3];
    out->low_threshold = settings_get_u16(&in[4]);
    out->start_hour = in[6];
    out->start_minute = in[7];
    out->end_hour = in[8];
    out->end_minute = in[9];
}

static void health_alert_to_wire(const app_setting_health_alert_t *in,
                                 uint8_t *out)
{
    out[0] = in->high_enabled;
    settings_put_u16(&out[1], in->high_threshold);
    out[3] = in->low_enabled;
    settings_put_u16(&out[4], in->low_threshold);
    out[6] = in->start_hour;
    out[7] = in->start_minute;
    out[8] = in->end_hour;
    out[9] = in->end_minute;
}

static bool send_health_setting_with_opcode(uint8_t key, uint8_t opcode)
{
    if (app_setting_health_monitor_key_supported(key))
    {
        app_setting_health_monitor_t cfg;
        app_setting_get_health_monitor(key, &cfg);
        uint8_t raw[APP_SETTING_HEALTH_MONITOR_LEN];
        health_monitor_to_wire(&cfg, raw);
        return send_settings_message(key, opcode, raw, (uint8_t)sizeof(raw));
    }

    if (app_setting_health_alert_key_supported(key))
    {
        app_setting_health_alert_t cfg;
        app_setting_get_health_alert(key, &cfg);
        uint8_t raw[APP_SETTING_HEALTH_ALERT_LEN];
        health_alert_to_wire(&cfg, raw);
        return send_settings_message(key, opcode, raw, (uint8_t)sizeof(raw));
    }

    if (app_setting_health_unit_key_supported(key))
    {
        const uint8_t unit = app_setting_get_health_unit(key);
        return send_settings_message(key, opcode, &unit, 1u);
    }

    return false;
}

static bool handle_health_setting_notify(uint8_t key)
{
    if (!app_setting_health_monitor_key_supported(key) &&
        !app_setting_health_alert_key_supported(key) &&
        !app_setting_health_unit_key_supported(key))
    {
        return false;
    }
    (void)send_health_setting_with_opcode(key, SETTINGS_OPCODE_NOTIFY);
    return true;
}

static bool handle_health_setting(const watch_l2_kv_t *kv)
{
    if (kv == NULL)
    {
        return false;
    }

    if (app_setting_health_monitor_key_supported(kv->key))
    {
        if (settings_is_read(kv, 0u))
        {
            (void)send_health_setting_with_opcode(kv->key,
                                                  SETTINGS_OPCODE_READ_RSP);
            return true;
        }
        if (!settings_is_set(kv, APP_SETTING_HEALTH_MONITOR_LEN))
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS key=0x%02x invalid health-monitor frame",
                               (unsigned)kv->key);
            return true;
        }
        app_setting_health_monitor_t cfg;
        health_monitor_from_wire(&kv->val[1], &cfg);
        if (!app_setting_health_monitor_valid(kv->key, &cfg))
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS key=0x%02x invalid health-monitor value",
                               (unsigned)kv->key);
            return true;
        }
        if (!app_setting_set_health_monitor(kv->key, &cfg))
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS key=0x%02x health-monitor save failed",
                               (unsigned)kv->key);
        }
        return true;
    }

    if (app_setting_health_alert_key_supported(kv->key))
    {
        if (settings_is_read(kv, 0u))
        {
            (void)send_health_setting_with_opcode(kv->key,
                                                  SETTINGS_OPCODE_READ_RSP);
            return true;
        }
        if (!settings_is_set(kv, APP_SETTING_HEALTH_ALERT_LEN))
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS key=0x%02x invalid health-alert frame",
                               (unsigned)kv->key);
            return true;
        }
        app_setting_health_alert_t cfg;
        health_alert_from_wire(&kv->val[1], &cfg);
        if (!app_setting_health_alert_valid(kv->key, &cfg))
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS key=0x%02x invalid health-alert value",
                               (unsigned)kv->key);
            return true;
        }
        if (!app_setting_set_health_alert(kv->key, &cfg))
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS key=0x%02x health-alert save failed",
                               (unsigned)kv->key);
        }
        return true;
    }

    if (app_setting_health_unit_key_supported(kv->key))
    {
        if (settings_is_read(kv, 0u))
        {
            (void)send_health_setting_with_opcode(kv->key,
                                                  SETTINGS_OPCODE_READ_RSP);
            return true;
        }
        if (!settings_is_set(kv, 1u) ||
            !app_setting_health_unit_valid(kv->key, kv->val[1]))
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS key=0x%02x invalid health-unit value",
                               (unsigned)kv->key);
            return true;
        }
        if (!app_setting_set_health_unit(kv->key, kv->val[1]))
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS key=0x%02x health-unit save failed",
                               (unsigned)kv->key);
        }
        return true;
    }

    return false;
}

static void settings_goal_to_wire(const app_setting_goal_t *goal,
                                  uint8_t raw[APP_SETTING_GOAL_LEN])
{
    settings_put_u32(&raw[0], goal->steps);
    settings_put_u16(&raw[4], goal->calories);
    settings_put_u16(&raw[6], goal->sleep_minutes);
    settings_put_u32(&raw[8], goal->distance_m);
    settings_put_u16(&raw[12], goal->active_minutes);
}

static void handle_power_save_setting(const watch_l2_kv_t *kv)
{
    if (settings_is_read(kv, 0u))
    {
        const uint8_t value = app_setting_get_power_save();
        (void)send_settings_message(WATCH_L2_SET_POWER_SAVE,
                                    SETTINGS_OPCODE_READ_RSP, &value, 1u);
        return;
    }
    if (!settings_is_set(kv, 1u) || kv->val[1] > 1u)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS invalid power-save value");
        return;
    }
    if (!app_setting_set_power_save(kv->val[1]))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS power-save save failed");
    }
}

static void handle_brightness_setting(const watch_l2_kv_t *kv)
{
    if (settings_is_read(kv, 0u))
    {
        (void)send_brightness_with_opcode(SETTINGS_OPCODE_READ_RSP);
        return;
    }
    if (!settings_is_set(kv, 1u) ||
        kv->val[1] == 0u || kv->val[1] > APP_SETTING_BRIGHTNESS_MAX)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS invalid brightness value");
        return;
    }
    if (!app_setting_set_brightness(kv->val[1]))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS brightness save failed");
    }
}

static void handle_screen_timeout_setting(const watch_l2_kv_t *kv)
{
    if (settings_is_read(kv, 0u))
    {
        (void)send_screen_timeout_with_opcode(SETTINGS_OPCODE_READ_RSP);
        return;
    }
    if (!settings_is_set(kv, 1u) ||
        kv->val[1] < APP_SETTING_SCREEN_TIMEOUT_MIN_S ||
        kv->val[1] > APP_SETTING_SCREEN_TIMEOUT_MAX_S)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS invalid screen-timeout value");
        return;
    }
    if (!app_setting_set_screen_timeout(kv->val[1]))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS screen-timeout save failed");
    }
}

static void handle_user_profile_setting(const watch_l2_kv_t *kv)
{
    if (!settings_is_set(kv, APP_SETTING_USER_PROFILE_LEN))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS invalid user-profile value");
        return;
    }
    if (!app_setting_set_user_profile(&kv->val[1]))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS user-profile rejected");
    }
}

static void handle_goal_setting(const watch_l2_kv_t *kv)
{
    if (settings_is_read(kv, 0u))
    {
        app_setting_goal_t goal;
        app_setting_get_goal(&goal);
        uint8_t raw[APP_SETTING_GOAL_LEN];
        settings_goal_to_wire(&goal, raw);
        (void)send_settings_message(WATCH_L2_SET_GOAL,
                                    SETTINGS_OPCODE_READ_RSP,
                                    raw, (uint8_t)sizeof(raw));
        return;
    }
    if (!settings_is_set(kv, APP_SETTING_GOAL_LEN))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS invalid goal value");
        return;
    }
    const app_setting_goal_t goal =
    {
        .steps = settings_get_u32(&kv->val[1]),
        .calories = settings_get_u16(&kv->val[5]),
        .sleep_minutes = settings_get_u16(&kv->val[7]),
        .distance_m = settings_get_u32(&kv->val[9]),
        .active_minutes = settings_get_u16(&kv->val[13]),
    };
    if (!app_setting_set_goal(&goal))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS goal rejected");
    }
}

static void handle_handedness_setting(const watch_l2_kv_t *kv)
{
    if (settings_is_read(kv, 0u))
    {
        const uint8_t value = app_setting_get_handedness();
        (void)send_settings_message(WATCH_L2_SET_HANDEDNESS,
                                    SETTINGS_OPCODE_READ_RSP, &value, 1u);
        return;
    }
    if (!settings_is_set(kv, 1u) || kv->val[1] > 1u)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS invalid handedness value");
        return;
    }
    if (!app_setting_set_handedness(kv->val[1]))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS handedness save failed");
    }
}

static void handle_female_health_setting(const watch_l2_kv_t *kv)
{
    if (!settings_is_set(kv, APP_SETTING_FEMALE_HEALTH_LEN))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS invalid female-health value");
        return;
    }
    if (!app_setting_set_female_health(&kv->val[1]))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS female-health rejected");
    }
}

static void handle_health_display_setting(const watch_l2_kv_t *kv)
{
    if (settings_is_read(kv, 0u))
    {
        uint8_t raw[APP_SETTING_HEALTH_DISPLAY_LEN];
        app_setting_get_health_display(raw);
        (void)send_settings_message(WATCH_L2_SET_HEALTH_DISPLAY,
                                    SETTINGS_OPCODE_READ_RSP,
                                    raw, (uint8_t)sizeof(raw));
        return;
    }
    if (!settings_is_set(kv, APP_SETTING_HEALTH_DISPLAY_LEN))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS invalid health-display value");
        return;
    }
    if (!app_setting_set_health_display(&kv->val[1]))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS health-display save failed");
    }
}

static void handle_interval_setting(const watch_l2_kv_t *kv)
{
    if (kv->val == NULL || kv->val_len < 1u)
    {
        return;
    }
    if (kv->val[0] == SETTINGS_OPCODE_SET)
    {
        if (kv->val_len != 1u + APP_SETTING_INTERVAL_LEN)
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS invalid interval len=%u",
                               (unsigned)kv->val_len);
            return;
        }
        const uint8_t type = kv->val[1];
        if (!app_setting_set_interval(type, &kv->val[1]))
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS interval rejected type=%u",
                               (unsigned)type);
            return;
        }
        /* The notification carries the 8-byte record including the type. */
        (void)send_settings_message(WATCH_L2_SET_INTERVAL_REMINDER,
                                    SETTINGS_OPCODE_NOTIFY, &kv->val[1],
                                    APP_SETTING_INTERVAL_LEN);
        return;
    }
    if (kv->val[0] == SETTINGS_OPCODE_READ)
    {
        if (kv->val_len != 2u)
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS invalid interval read len=%u",
                               (unsigned)kv->val_len);
            return;
        }
        uint8_t record[APP_SETTING_INTERVAL_LEN];
        if (!app_setting_get_interval(kv->val[1], record))
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS interval read bad type=%u",
                               (unsigned)kv->val[1]);
            return;
        }
        (void)send_settings_message(WATCH_L2_SET_INTERVAL_REMINDER,
                                    SETTINGS_OPCODE_READ_RSP, record,
                                    APP_SETTING_INTERVAL_LEN);
    }
}

static void handle_notify_switch_setting(const watch_l2_kv_t *kv)
{
    if (settings_is_read(kv, 0u))
    {
        uint8_t raw[APP_SETTING_NOTIFY_SWITCH_LEN];
        app_setting_get_notify_switch(raw);
        (void)send_settings_message(WATCH_L2_SET_NOTIFY_SWITCH,
                                    SETTINGS_OPCODE_READ_RSP,
                                    raw, (uint8_t)sizeof(raw));
        return;
    }
    if (!settings_is_set(kv, APP_SETTING_NOTIFY_SWITCH_LEN))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS invalid notify-switch value");
        return;
    }
    if (!app_setting_set_notify_switch(&kv->val[1]))
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS notify-switch save failed");
    }
}

static void handle_weather_setting(const watch_l2_kv_t *kv)
{
    if (kv->val == NULL || kv->val_len < 1u)
    {
        return;
    }
    if (kv->val[0] == SETTINGS_OPCODE_SET)
    {
        const uint8_t *data = &kv->val[1];
        const size_t len = (size_t)kv->val_len - 1u;
        if (!app_setting_set_weather(data, len))
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS weather rejected len=%u",
                               (unsigned)len);
            return;
        }
        (void)send_settings_message(WATCH_L2_SET_WEATHER,
                                    SETTINGS_OPCODE_NOTIFY, data,
                                    (uint8_t)len);
        return;
    }
    if (kv->val[0] == SETTINGS_OPCODE_RESET)
    {
        if (kv->val_len != 1u)
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS invalid weather reset len=%u",
                               (unsigned)kv->val_len);
            return;
        }
        app_setting_clear_weather();
    }
}

static void on_cmd_settings(uint8_t version, const watch_l2_kv_t *kvs, uint8_t n)
{
    if (version != 0u)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS unsupported version=%u",
                           (unsigned)version);
        return;
    }

    bool time_seen = false;
    bool phone_os_seen = false;

    for (uint8_t i = 0; i < n; i++)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS key=0x%02x val_len=%u",
                  kvs[i].key, (unsigned)kvs[i].val_len);

        if (handle_health_setting(&kvs[i]))
        {
            continue;
        }

        if (kvs[i].key == WATCH_L2_SET_LANGUAGE)
        {
            handle_language_setting(&kvs[i]);
            continue;
        }
        if (kvs[i].key == WATCH_L2_DISPLAY_FORMAT)
        {
            handle_display_format_setting(&kvs[i]);
            continue;
        }
        if (kvs[i].key == WATCH_L2_SUPPORTED_LANGUAGES)
        {
            handle_supported_languages(&kvs[i]);
            continue;
        }
        if (kvs[i].key == WATCH_L2_DEVICE_INFO)
        {
            if (kvs[i].val == NULL || kvs[i].val_len != 1u)
            {
                HONEY_PROTOCOL_LOG("L2 SETTINGS invalid device-info value len=%u",
                                   (unsigned)kvs[i].val_len);
                continue;
            }
            if (kvs[i].val[0] == SETTINGS_OPCODE_READ)
            {
                send_device_info();
            }
            else
            {
                HONEY_PROTOCOL_LOG("L2 SETTINGS invalid device-info opcode=0x%02x",
                                   (unsigned)kvs[i].val[0]);
            }
            continue;
        }
        if (kvs[i].key == WATCH_L2_FEATURE_LIST)
        {
            if (kvs[i].val == NULL || kvs[i].val_len != 1u)
            {
                HONEY_PROTOCOL_LOG("L2 SETTINGS invalid feature-list value len=%u",
                                   (unsigned)kvs[i].val_len);
                continue;
            }
            if (kvs[i].val[0] == SETTINGS_OPCODE_READ)
            {
                send_feature_list();
            }
            else
            {
                HONEY_PROTOCOL_LOG("L2 SETTINGS invalid feature-list opcode=0x%02x",
                                   (unsigned)kvs[i].val[0]);
            }
            continue;
        }
        if (kvs[i].key == WATCH_L2_DEVICE_CONTROL)
        {
            handle_device_control(&kvs[i]);
            continue;
        }
        if (kvs[i].key == WATCH_L2_SET_PHONE_OS)
        {
            if (phone_os_seen)
            {
                HONEY_PROTOCOL_LOG("L2 SETTINGS duplicate phone OS key ignored");
                continue;
            }
            phone_os_seen = true;
            if (kvs[i].val == NULL || kvs[i].val_len != 2u ||
                kvs[i].val[0] != SETTINGS_OPCODE_SET)
            {
                HONEY_PROTOCOL_LOG("L2 SETTINGS invalid phone OS value len=%u",
                                   (unsigned)kvs[i].val_len);
                continue;
            }

            uint8_t phone_os = kvs[i].val[1];
            if (phone_os != WATCH_L2_PHONE_OS_IOS &&
                phone_os != WATCH_L2_PHONE_OS_ANDROID)
            {
                HONEY_PROTOCOL_LOG("L2 SETTINGS invalid phone OS value=0x%02x",
                                   (unsigned)phone_os);
                continue;
            }
            if (!phone_os_save(phone_os))
            {
                continue;
            }

            uint8_t setting_id = WATCH_L2_SET_PHONE_OS;
            if (app_event_publish(EVT_SETTING_CHANGED, &setting_id,
                                  sizeof(setting_id)) != 0)
            {
                HONEY_PROTOCOL_LOG("L2 SETTINGS failed to publish EVT_SETTING_CHANGED");
            }
            (void)send_settings_notify(WATCH_L2_SET_PHONE_OS, &phone_os, 1u);
            continue;
        }
        if (kvs[i].key == WATCH_L2_SET_POWER_SAVE)
        {
            handle_power_save_setting(&kvs[i]);
            continue;
        }
        if (kvs[i].key == WATCH_L2_SET_BRIGHTNESS)
        {
            handle_brightness_setting(&kvs[i]);
            continue;
        }
        if (kvs[i].key == WATCH_L2_SET_SCREEN_TIMEOUT)
        {
            handle_screen_timeout_setting(&kvs[i]);
            continue;
        }
        if (kvs[i].key == WATCH_L2_SET_USER_PROFILE)
        {
            handle_user_profile_setting(&kvs[i]);
            continue;
        }
        if (kvs[i].key == WATCH_L2_SET_GOAL)
        {
            handle_goal_setting(&kvs[i]);
            continue;
        }
        if (kvs[i].key == WATCH_L2_SET_HANDEDNESS)
        {
            handle_handedness_setting(&kvs[i]);
            continue;
        }
        if (kvs[i].key == WATCH_L2_SET_FEMALE_HEALTH)
        {
            handle_female_health_setting(&kvs[i]);
            continue;
        }
        if (kvs[i].key == WATCH_L2_SET_HEALTH_DISPLAY)
        {
            handle_health_display_setting(&kvs[i]);
            continue;
        }
        if (kvs[i].key == WATCH_L2_SET_INTERVAL_REMINDER)
        {
            handle_interval_setting(&kvs[i]);
            continue;
        }
        if (kvs[i].key == WATCH_L2_SET_NOTIFY_SWITCH)
        {
            handle_notify_switch_setting(&kvs[i]);
            continue;
        }
        if (kvs[i].key == WATCH_L2_SET_WEATHER)
        {
            handle_weather_setting(&kvs[i]);
            continue;
        }
        if (kvs[i].key != WATCH_L2_SET_TIME) { continue; }
        if (time_seen)
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS duplicate time key ignored");
            continue;
        }
        time_seen = true;
        if (kvs[i].val == NULL || kvs[i].val_len != 5u ||
            kvs[i].val[0] != SETTINGS_OPCODE_SET)
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS invalid time value len=%u",
                      (unsigned)kvs[i].val_len);
            continue;
        }

        /* Opcode 0x00 (set) + 4 bytes big-endian wall clock seconds. */
        const uint8_t *v = kvs[i].val + 1;
        uint32_t sec = ((uint32_t)v[0] << 24) |
                       ((uint32_t)v[1] << 16) |
                       ((uint32_t)v[2] <<  8) |
                       (uint32_t)v[3];
        if (sec == 0u)
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS invalid time value sec=0");
            continue;
        }

        time_t when = (time_t)sec;
        struct tm calendar;
        if (gmtime_r(&when, &calendar) != NULL)
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS set time sec=%u calendar=%04d-%02d-%02d %02d:%02d:%02d",
                      (unsigned)sec, calendar.tm_year + 1900, calendar.tm_mon + 1,
                      calendar.tm_mday, calendar.tm_hour, calendar.tm_min,
                      calendar.tm_sec);
        }

        if (rtc_set_epoch(sec) != 0)
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS failed to set RTC");
            continue;
        }

        if (app_event_publish(EVT_TIME_SYNCED, &sec, sizeof(sec)) != 0)
        {
            HONEY_PROTOCOL_LOG("L2 SETTINGS failed to publish EVT_TIME_SYNCED");
        }

        const uint8_t value[] =
        {
            (uint8_t)(sec >> 24), (uint8_t)(sec >> 16),
            (uint8_t)(sec >> 8),  (uint8_t)sec,
        };
        (void)send_settings_notify(WATCH_L2_SET_TIME, value, sizeof(value));
    }
}

void watch_l2_settings_register(void)
{
    watch_l2_register(WATCH_L2_CMD_SETTINGS, on_cmd_settings);

    if (app_event_subscribe(EVT_USER_BOUND, on_user_bound, NULL) != 0)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS EVT_USER_BOUND subscribe failed");
    }
    if (app_event_subscribe(EVT_SETTING_CHANGED, on_setting_changed, NULL) != 0)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS EVT_SETTING_CHANGED subscribe failed");
    }
    if (app_event_subscribe(EVT_DEVICE_CONTROL_EXECUTE,
                            on_device_control_execute, NULL) != 0)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS device-control subscribe failed");
    }
}
