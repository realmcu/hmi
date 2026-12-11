/*
 * app_modules.c
 *
 * Central registry of all app-layer modules.
 *
 * Every slot is guarded by __has_include() on the module's public header, so
 * a module directory can be deleted and the image still builds and links:
 * the slot becomes NULL and app_core skips it. Adding or removing a module
 * needs no edit outside its own directory (plus its guarded block here for
 * the bring-up order).
 *
 * Order is dependency order — earlier entries come up first.
 */

#include "app_module.h"

#if __has_include("app_period.h")
#include "app_period.h"
#define APP_MODULE_PERIOD          &app_period_module
#else
#define APP_MODULE_PERIOD          NULL
#endif

#if __has_include("app_power.h")
#include "app_power.h"
#define APP_MODULE_POWER           &app_power_module
#else
#define APP_MODULE_POWER           NULL
#endif

#if __has_include("app_setting.h")
#include "app_setting.h"
#define APP_MODULE_SETTING         &app_setting_module
#else
#define APP_MODULE_SETTING         NULL
#endif

#if __has_include("app_god.h")
#include "app_god.h"
#define APP_MODULE_GOD             &app_god_module
#else
#define APP_MODULE_GOD             NULL
#endif

#if __has_include("app_media.h")
#include "app_media.h"
#define APP_MODULE_MEDIA           &app_media_module
#else
#define APP_MODULE_MEDIA           NULL
#endif

#if __has_include("app_record.h")
#include "app_record.h"
#define APP_MODULE_RECORD          &app_record_module
#else
#define APP_MODULE_RECORD          NULL
#endif

#if __has_include("app_kws.h")
#include "app_kws.h"
#define APP_MODULE_KWS             &app_kws_module
#else
#define APP_MODULE_KWS             NULL
#endif

#if __has_include("app_vad.h")
#include "app_vad.h"
#define APP_MODULE_VAD             &app_vad_module
#else
#define APP_MODULE_VAD             NULL
#endif

#if __has_include("app_haptic.h")
#include "app_haptic.h"
#define APP_MODULE_HAPTIC          &app_haptic_module
#else
#define APP_MODULE_HAPTIC          NULL
#endif

#if __has_include("app_phone.h")
#include "app_phone.h"
#define APP_MODULE_PHONE           &app_phone_module
#else
#define APP_MODULE_PHONE           NULL
#endif

#if __has_include("app_bluetooth.h")
#include "app_bluetooth.h"
#define APP_MODULE_BLUETOOTH       &app_bluetooth_module
#else
#define APP_MODULE_BLUETOOTH       NULL
#endif

#if __has_include("app_protocol.h")
#include "app_protocol.h"
#define APP_MODULE_PROTOCOL        &app_watch_l2_module
#else
#define APP_MODULE_PROTOCOL        NULL
#endif

#if __has_include("app_health.h")
#include "app_health.h"
#define APP_MODULE_HEALTH          &app_health_module
#else
#define APP_MODULE_HEALTH          NULL
#endif

#if __has_include("app_display.h")
#include "app_display.h"
#define APP_MODULE_DISPLAY         &app_display_module
#else
#define APP_MODULE_DISPLAY         NULL
#endif

#if __has_include("app_ui_sysval.h")
#include "app_ui_sysval.h"
#define APP_MODULE_UI_SYSVAL       &app_ui_sysval_module
#else
#define APP_MODULE_UI_SYSVAL       NULL
#endif

#if __has_include("app_notify.h")
#include "app_notify.h"
#define APP_MODULE_NOTIFY          &app_notify_module
#else
#define APP_MODULE_NOTIFY          NULL
#endif

#include <stddef.h>

const app_module_t *const app_module_list[] =
{
    APP_MODULE_PERIOD,      /* 15-min / day boundary events off the RTC */
    APP_MODULE_POWER,       /* battery monitor, come up early */
    APP_MODULE_SETTING,     /* KV backing, others read defaults during init */
    APP_MODULE_GOD,         /* privileged services, subscribed before protocol */
    APP_MODULE_MEDIA,       /* audio hub: subscribes before other audio users */
    APP_MODULE_RECORD,      /* record event subscriptions, before UI fills slots */
    APP_MODULE_KWS,         /* wake word, starts from the audio-ready hook */
    APP_MODULE_VAD,         /* HW VAD, starts from the audio-ready hook */
    APP_MODULE_HAPTIC,      /* vibration motor, independent of audio stack */
    APP_MODULE_PHONE,       /* phone state/event bridge, before BT task starts */
    APP_MODULE_BLUETOOTH,   /* stack ready before higher profiles */
    APP_MODULE_PROTOCOL,    /* depends on ble */
    APP_MODULE_HEALTH,      /* depends on time + setting */
    APP_MODULE_DISPLAY,     /* GUI server bring-up, display hot-plug */
    APP_MODULE_UI_SYSVAL,   /* bridge app events to HoneyGUI sysval */
    APP_MODULE_NOTIFY,      /* depends on ble */
};

const size_t app_module_count =
    sizeof(app_module_list) / sizeof(app_module_list[0]);
