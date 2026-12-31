/*
 * app_ota.c
 *
 * OTA/DFU services of the RTL8762D SDK, registered next to the HMI service
 * instead of starting a second Bluetooth stack. Both upgrade modes share the
 * same firmware:
 *   - normal OTA: the phone writes FFD1=1 on the OTA service, the link drops
 *     and the SDK re-enters the dedicated OTA mode (dfu_main);
 *   - silent OTA: the phone stays connected and runs the DFU procedure
 *     against the DFU service exposed by this application, so the app keeps
 *     running until the received image is activated.
 */
#include <stdint.h>

#include <gap_conn_le.h>
#include <gap_le.h>
#include <trace.h>

#include "app_bt_task.h"
#include "app_ble_ctrl.h"
#include "app_log.h"
#include "app_msg.h"
#include "app_ota.h"
#include "ota_ext.h"
#include "dfu_api.h"
#include "dfu_flash.h"
#include "dfu_main.h"
#include "dfu_service.h"
#include "ota_service.h"
#include "patch_header_check.h"
#include "version.h"

#include "posix.h"
#include "ioctls/posix_ioctl_adc.h"
#include "posix_port.h"
#include "posix_port_adc.h"

APP_LOG_MODULE_REGISTER(app_ota);

static T_SERVER_ID s_ota_service_id = 0xFF;
static T_SERVER_ID s_ota_info_service_id = 0xFF;
static volatile bool s_switch_to_ota;
static volatile bool s_active_reset;
static volatile uint8_t s_active_reset_mode;
static volatile bool s_dfu_busy;
static posix_fd_t s_adc_fd = POSIX_FD_NULL;

#define OTA_ADC_PATH             "/dev/adc0"
#define OTA_ADC_CH_CHARGER       1       /* P2_1 charger detect */
#define OTA_ADC_CH_BATTERY       5       /* P2_5 battery divider */
#define OTA_BATTERY_DIV_NUM      1830u
#define OTA_BATTERY_DIV_DEN      330u
#define OTA_BATTERY_VALID_MIN_MV 2500u
#define OTA_BATTERY_VALID_MAX_MV 5500u
#define APP_OTA_MIN_BATTERY_MV   4000u

static bool ota_adc_read(unsigned long cmd, int channel, int *out)
{
    if (s_adc_fd == POSIX_FD_NULL || out == NULL)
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

bool app_ota_power_ok(void)
{
    int pin_mv = 0;
    if (!ota_adc_read(POSIX_ADC_IOCTL_READ_CHANNEL_BYPASS_MV,
                      OTA_ADC_CH_BATTERY, &pin_mv) || pin_mv <= 0)
    {
        APP_LOGW("OTA power check: battery ADC read failed");
        return false;
    }

    const uint32_t vbat_mv = (uint32_t)pin_mv * OTA_BATTERY_DIV_NUM /
                             OTA_BATTERY_DIV_DEN;
    if (vbat_mv < OTA_BATTERY_VALID_MIN_MV ||
        vbat_mv > OTA_BATTERY_VALID_MAX_MV)
    {
        APP_LOGW("OTA power check: invalid battery %u mV",
                 (unsigned)vbat_mv);
        return false;
    }
    if (vbat_mv <= APP_OTA_MIN_BATTERY_MV)
    {
        APP_LOGW("OTA refused: battery %u mV (need > %u mV)",
                 (unsigned)vbat_mv,
                 (unsigned)APP_OTA_MIN_BATTERY_MV);
        return false;
    }

    int chg_mv = 0;
    (void)ota_adc_read(POSIX_ADC_IOCTL_READ_CHANNEL_MV,
                       OTA_ADC_CH_CHARGER, &chg_mv);
    APP_LOGI("OTA power ok: battery %u mV, charger pin %d mV",
             (unsigned)vbat_mv, chg_mv);
    return true;
}

T_APP_RESULT app_ota_profile_callback(T_SERVER_ID service_id, void *p_data)
{
    if (service_id == SERVICE_PROFILE_GENERAL_ID)
    {
        T_SERVER_APP_CB_DATA *p_param = (T_SERVER_APP_CB_DATA *)p_data;
        if (p_param->eventId == PROFILE_EVT_SEND_DATA_COMPLETE)
        {
            APP_LOGD("OTA notify done: conn %d cause 0x%x",
                     p_param->event_data.send_data_result.conn_id,
                     p_param->event_data.send_data_result.cause);
        }
        return APP_RESULT_SUCCESS;
    }

    if (service_id != s_ota_service_id)
    {
        if (service_id != s_ota_info_service_id)
        {
            return APP_RESULT_SUCCESS;
        }

        T_OTA_CALLBACK_DATA *p_info = (T_OTA_CALLBACK_DATA *)p_data;
        if (p_info->msg_type == SERVICE_CALLBACK_TYPE_WRITE_CHAR_VALUE &&
            p_info->msg_data.write.opcode == OTA_WRITE_CHAR_VAL &&
            p_info->msg_data.write.u.value == OTA_VALUE_ENTER)
        {
            if (!app_ota_power_ok())
            {
                APP_LOGW("OTA enter refused: battery check failed");
                return APP_RESULT_SUCCESS;
            }
            APP_LOGI("OTA enter requested");
            s_switch_to_ota = true;
            le_disconnect(0);
        }
        else if (p_info->msg_type == SERVICE_CALLBACK_TYPE_READ_CHAR_VALUE)
        {
            APP_LOGD("OTA info read %d", p_info->msg_data.read_value_index);
        }
        return APP_RESULT_SUCCESS;
    }

    T_DFU_CALLBACK_DATA *p_dfu = (T_DFU_CALLBACK_DATA *)p_data;
    switch (p_dfu->msg_type)
    {
    case SERVICE_CALLBACK_TYPE_INDIFICATION_NOTIFICATION:
        APP_LOGI("OTA notify %s",
                 TRACE_STRING(p_dfu->msg_data.notification_indification_index == DFU_NOTIFY_ENABLE
                              ? "enabled" : "disabled"));
        break;

    case SERVICE_CALLBACK_TYPE_WRITE_CHAR_VALUE:
        switch (p_dfu->msg_data.write.opcode)
        {
        case DFU_WRITE_ATTR_EXIT:
            if (p_dfu->msg_data.write.write_attrib_index == INDEX_DFU_CONTROL_POINT_CHAR_VALUE &&
                p_dfu->msg_data.write.length > 0)
            {
                const uint8_t control_point_opcode = p_dfu->msg_data.write.p_value[0];
                if (control_point_opcode == DFU_OPCODE_VALID_FW)
                {
                    T_IO_MSG msg = {0};
                    msg.type = IO_MSG_TYPE_DFU_VALID_FW;
                    msg.u.param = p_dfu->conn_id;
                    if (!app_bt_send_msg_to_bt_task(&msg))
                    {
                        APP_LOGE("OTA valid-fw message queue failed");
                    }
                }
                else if (control_point_opcode == DFU_OPCODE_ACTIVE_IMAGE_RESET)
                {
                    /* The DFU service already marked the received image ready
                     * and unlocked the flash.  Drop the link first, then reset
                     * into the new image from the GAP disconnect path. */
                    s_active_reset_mode = (p_dfu->msg_data.write.length >= 2)
                                          ? p_dfu->msg_data.write.p_value[1] : 0u;
                    s_active_reset = true;
                    APP_LOGI("OTA active image reset (mode %u)",
                             (unsigned)s_active_reset_mode);
                    le_disconnect(0);
                }
            }
            break;

        case DFU_WRITE_START:
            if (!app_ota_power_ok())
            {
                APP_LOGW("OTA start refused: battery check failed");
                return APP_RESULT_REJECT;
            }
            s_dfu_busy = true;
            APP_LOGI("OTA start: image 0x%04x, payload %lu",
                     (unsigned)g_dfu_para.ctrl_header.image_id,
                     (unsigned long)g_dfu_para.ctrl_header.payload_len);
            break;

        case DFU_WRITE_END:
            s_dfu_busy = false;
            APP_LOGI("OTA image transferred");
            break;

        case DFU_WRITE_FAIL:
            s_dfu_busy = false;
            if (p_dfu->msg_data.write.length > 0)
            {
                APP_LOGE("OTA write failed, reason %d", p_dfu->msg_data.write.p_value[0]);
            }
            break;

        default:
            break;
        }
        break;

    default:
        break;
    }

    return APP_RESULT_SUCCESS;
}

bool app_ota_init(void)
{
    posix_port_init_all();
    s_adc_fd = posix_open(OTA_ADC_PATH);
    if (s_adc_fd == POSIX_FD_NULL)
    {
        APP_LOGE("OTA power check: open %s failed",
                 TRACE_STRING(OTA_ADC_PATH));
    }

    s_ota_service_id = dfu_add_service((void *)app_ota_profile_callback);
    if (s_ota_service_id == 0xFF)
    {
        APP_LOGE("OTA service registration failed");
        return false;
    }

    s_ota_info_service_id = ota_add_service((void *)app_ota_profile_callback);
    if (s_ota_info_service_id == 0xFF)
    {
        APP_LOGE("OTA info service registration failed");
        return false;
    }

    APP_LOGI("OTA services registered: dfu %d, info %d",
             s_ota_service_id, s_ota_info_service_id);
    return true;
}

bool app_ota_switch_requested(void)
{
    return s_switch_to_ota;
}

bool app_ota_take_switch_request(void)
{
    bool requested = s_switch_to_ota;
    s_switch_to_ota = false;
    return requested;
}

bool app_ota_take_active_reset_request(uint8_t *mode)
{
    if (!s_active_reset)
    {
        return false;
    }
    s_active_reset = false;
    if (mode != NULL)
    {
        *mode = s_active_reset_mode;
    }
    return true;
}

bool app_ota_dfu_is_busy(void)
{
    if (!app_ble_ctrl_is_connected())
    {
        s_dfu_busy = false;
    }
    return s_dfu_busy || s_switch_to_ota || s_active_reset;
}

bool app_ota_mode_check(void)
{
    return s_switch_to_ota;
}

bool app_ota_reset_check(void)
{
    return s_active_reset;
}

/*
 * Image version table queried by the L2 device-info reply
 * (watch_l2_cmd_settings.c). Only the running MCUAPP version is reported; the
 * RTL8762D build has no multi-image bank table yet.
 */
void app_ota_get_img_version(uint8_t *p_data, uint8_t bank)
{
    (void)bank;
    if (p_data == NULL)
    {
        return;
    }

    /* Record layout: 2-byte image id + 8-byte version, read by
     * watch_l2_cmd_settings.c as:
     *   [63:56] major, [55:48] minor, [47:32] revision, [31:0] build. */
    const uint64_t version = ((uint64_t)VERSION_MAJOR << 56) |
                             ((uint64_t)VERSION_MINOR << 48) |
                             ((uint64_t)VERSION_REVISION << 32) |
                             (uint64_t)VERSION_BUILDNUM;

    p_data[0] = 1u;                         /* number of image records */
    p_data[1] = (uint8_t)(IMG_MCUAPP & 0xffu);
    p_data[2] = (uint8_t)(IMG_MCUAPP >> 8);
    for (uint8_t i = 0u; i < 8u; i++)
    {
        p_data[3u + i] = (uint8_t)(version >> (8u * i));
    }
}
