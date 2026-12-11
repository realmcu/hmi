#include "watch_l2_cmd_settings.h"
#include "watch_l2.h"
#include "honey_protocol.h"
#include "honey_protocol_log.h"
#include "app_event.h"
#include "app_event_defs.h"
#include <gap.h>
#include <string.h>
#include <time.h>

#include "posix.h"
#include "posix_port.h"
#include "ioctls/posix_ioctl_rtc.h"

static posix_fd_t s_rtc_fd = POSIX_FD_NULL;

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

static void send_device_info(void)
{
    uint64_t ver = running_image_version();
    uint8_t rsp[] =
    {
        WATCH_L2_CMD_SETTINGS, 0x00u, WATCH_L2_DEVICE_INFO, 0x00u, 0x12u,
        0x02u,             /* read response */
        0x00u, 0x01u,      /* model */
        0x00u, 0x00u, 0x00u, /* firmware major.minor.revision */
        0x00u, 0x00u,      /* build */
        0x01u,             /* protocol version */
        0x01u,             /* hardware version */
        0x01u,             /* platform */
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, /* MAC */
        0x00u,             /* serial length */
    };
    uint32_t build = (uint32_t)(ver & 0xffffffffu);
    rsp[8]  = (uint8_t)((ver >> 56) & 0xffu);   /* major */
    rsp[9]  = (uint8_t)((ver >> 48) & 0xffu);   /* minor */
    rsp[10] = (uint8_t)((ver >> 32) & 0xffu);   /* revision */
    rsp[11] = (uint8_t)((build >> 8) & 0xffu);  /* build, high byte */
    rsp[12] = (uint8_t)(build & 0xffu);         /* build, low byte */
    uint8_t bd_addr[6] = {0};
    if (gap_get_param(GAP_PARAM_BD_ADDR, bd_addr) == GAP_CAUSE_SUCCESS)
    {
        for (uint8_t i = 0; i < 6; i++)
        {
            rsp[16u + i] = bd_addr[5u - i];
        }
    }
    (void)honey_protocol_send_with_ack(rsp, sizeof(rsp));
}

static void on_cmd_settings(uint8_t version, const watch_l2_kv_t *kvs, uint8_t n)
{
    (void)version;
    for (uint8_t i = 0; i < n; i++)
    {
        HONEY_PROTOCOL_LOG("L2 SETTINGS key=0x%02x val_len=%u",
                  kvs[i].key, (unsigned)kvs[i].val_len);

        if (kvs[i].key == WATCH_L2_DEVICE_INFO)
        {
            if (kvs[i].val_len == 1u && kvs[i].val[0] == 0x01u)
            {
                send_device_info();
            }
            continue;
        }
        if (kvs[i].key != WATCH_L2_SET_TIME) { continue; }
        if (kvs[i].val_len != 5u || kvs[i].val[0] != 0x00u)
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
    }
}

void watch_l2_settings_register(void)
{
    watch_l2_register(WATCH_L2_CMD_SETTINGS, on_cmd_settings);
}
