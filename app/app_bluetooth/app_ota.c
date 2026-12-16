/*
 * app_ota.c
 *
 * Normal OTA/DFU service of the RTL8762D SDK, registered next to the HMI
 * service instead of starting a second Bluetooth stack. The SDK DFU service
 * owns the flash writes; this file only provides the application callback and
 * routes the two things the DFU task would normally do back into the BT task:
 * restarting the transfer timers and validating the received image.
 */
#include <stdint.h>

#include <gap_conn_le.h>
#include <gap_le.h>
#include <os_timer.h>
#include <trace.h>

#include "app_bt_task.h"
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

APP_LOG_MODULE_REGISTER(app_ota);

/* Defined in the SDK's dfu_main.c; there it is called by the dedicated OTA
 * boot path.  The application path calls it when the first image starts so the
 * normal application is not left with the watchdog disabled. */
extern void dfu_init(void);

static T_SERVER_ID s_ota_service_id = 0xFF;
static T_SERVER_ID s_ota_info_service_id = 0xFF;
static bool s_ota_prepared;
static volatile bool s_switch_to_ota;

static void app_ota_prepare_transfer(void)
{
    if (!s_ota_prepared)
    {
        dfu_init();
        s_ota_prepared = true;
    }

    uint32_t total_period = timeout_value_total *
                            ((g_dfu_para.ctrl_header.payload_len + IMG_HEADER_SIZE) / 102400 + 1);
    uint32_t transfer_period = timeout_value_image_transfer *
                               ((g_dfu_para.ctrl_header.payload_len + IMG_HEADER_SIZE) / 102400 + 1);

    os_timer_restart(&total_timer_handle, total_period);
    os_timer_restart(&image_transfer_timer_handle, transfer_period);
    APP_LOGI("OTA start: image 0x%04x, payload %lu, total timeout %lu ms",
             (unsigned)g_dfu_para.ctrl_header.image_id,
             (unsigned long)g_dfu_para.ctrl_header.payload_len,
             (unsigned long)total_period);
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
                p_dfu->msg_data.write.length > 0 &&
                p_dfu->msg_data.write.p_value[0] == DFU_OPCODE_VALID_FW)
            {
                T_IO_MSG msg = {0};
                msg.type = IO_MSG_TYPE_DFU_VALID_FW;
                msg.u.param = p_dfu->conn_id;
                if (!app_bt_send_msg_to_bt_task(&msg))
                {
                    APP_LOGE("OTA valid-fw message queue failed");
                }
            }
            break;

        case DFU_WRITE_START:
            app_ota_prepare_transfer();
            break;

        case DFU_WRITE_END:
            APP_LOGI("OTA image transferred");
            break;

        case DFU_WRITE_FAIL:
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
    /* Create the SDK's transfer timers, but keep the wait-for-connection and
     * total timers stopped: this application is not in dedicated OTA mode, so
     * the 60 s connection timer must not reset a normally running watch. */
    dfu_timer_init();
    os_timer_stop(&total_timer_handle);
    os_timer_stop(&wait4_conn_timer_handle);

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

/*
 * Image version table queried by the L2 device-info reply
 * (watch_l2_cmd_settings.c). The RTL8762D build has no multi-image bank
 * table yet, so the table stays empty and the device reports 0.0.0.
 */
void app_ota_get_img_version(uint8_t *p_data, uint8_t bank)
{
    (void)bank;
    if (p_data != NULL)
    {
        p_data[0] = 0u;     /* number of image records */
    }
}
