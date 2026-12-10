/*
 * app_ble_ctrl_service.c
 *
 * Private HMI service on the RTL8762D profile server: one write
 * characteristic (CMD), one notify characteristic (EVENT, with CCCD) and one
 * read characteristic (STATUS). Modelled on sdk/src/ble/profile/server/
 * simple_ble_service.c (T_ATTRIB_APPL table + server_add_service).
 */
#include <string.h>

#include <profile_server.h>
#include <trace.h>

#include "app_ble_ctrl_service.h"

const uint8_t GATT_UUID128_HMI_SERVICE[16] =
{
    0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00, 0x00, 0x80,
    0x00, 0x10, 0x00, 0x00, 0x53, 0x49, 0x4D, 0x48,
};

/* Attribute indexes inside the table below. */
#define APP_BLE_CTRL_CMD_INDEX          2
#define APP_BLE_CTRL_EVENT_INDEX        4
#define APP_BLE_CTRL_STATUS_INDEX       7

static T_SERVER_ID s_service_id = 0xFF;
static app_ble_ctrl_write_cb_t s_write_cb;
static bool s_notify_enabled;
static uint8_t s_status_value[APP_BT_STATUS_MAX_LEN] = { 0x01 };
static uint16_t s_status_len = 1;

static const T_ATTRIB_APPL app_ble_ctrl_attr_tbl[] =
{
    /* <<Primary Service>> 0 */
    {
        (ATTRIB_FLAG_VOID | ATTRIB_FLAG_LE),
        {
            LO_WORD(GATT_UUID_PRIMARY_SERVICE),
            HI_WORD(GATT_UUID_PRIMARY_SERVICE),
        },
        UUID_128BIT_SIZE,
        (void *)GATT_UUID128_HMI_SERVICE,
        GATT_PERM_READ
    },
    /* <<Characteristic>> 1: CMD (write) */
    {
        ATTRIB_FLAG_VALUE_INCL,
        {
            LO_WORD(GATT_UUID_CHARACTERISTIC),
            HI_WORD(GATT_UUID_CHARACTERISTIC),
            GATT_CHAR_PROP_WRITE | GATT_CHAR_PROP_WRITE_NO_RSP,
        },
        1,
        NULL,
        GATT_PERM_READ
    },
    /* characteristic value 2: CMD */
    {
        ATTRIB_FLAG_VALUE_APPL,
        {
            LO_WORD(BLE_UUID_HMI_CMD),
            HI_WORD(BLE_UUID_HMI_CMD),
        },
        0,
        NULL,
        GATT_PERM_WRITE
    },
    /* <<Characteristic>> 3: EVENT (notify) */
    {
        ATTRIB_FLAG_VALUE_INCL,
        {
            LO_WORD(GATT_UUID_CHARACTERISTIC),
            HI_WORD(GATT_UUID_CHARACTERISTIC),
            GATT_CHAR_PROP_NOTIFY,
        },
        1,
        NULL,
        GATT_PERM_READ
    },
    /* characteristic value 4: EVENT */
    {
        ATTRIB_FLAG_VALUE_APPL,
        {
            LO_WORD(BLE_UUID_HMI_EVENT),
            HI_WORD(BLE_UUID_HMI_EVENT),
        },
        0,
        NULL,
        GATT_PERM_NONE
    },
    /* client characteristic configuration 5 */
    {
        ATTRIB_FLAG_VALUE_INCL | ATTRIB_FLAG_CCCD_APPL,
        {
            LO_WORD(GATT_UUID_CHAR_CLIENT_CONFIG),
            HI_WORD(GATT_UUID_CHAR_CLIENT_CONFIG),
            LO_WORD(GATT_CLIENT_CHAR_CONFIG_DEFAULT),
            HI_WORD(GATT_CLIENT_CHAR_CONFIG_DEFAULT),
        },
        2,
        NULL,
        GATT_PERM_READ | GATT_PERM_WRITE
    },
    /* <<Characteristic>> 6: STATUS (read) */
    {
        ATTRIB_FLAG_VALUE_INCL,
        {
            LO_WORD(GATT_UUID_CHARACTERISTIC),
            HI_WORD(GATT_UUID_CHARACTERISTIC),
            GATT_CHAR_PROP_READ,
        },
        1,
        NULL,
        GATT_PERM_READ
    },
    /* characteristic value 7: STATUS */
    {
        ATTRIB_FLAG_VALUE_APPL,
        {
            LO_WORD(BLE_UUID_HMI_STATUS),
            HI_WORD(BLE_UUID_HMI_STATUS),
        },
        0,
        NULL,
        GATT_PERM_READ
    },
};

static T_APP_RESULT app_ble_ctrl_attr_read_cb(uint8_t conn_id, T_SERVER_ID service_id,
                                             uint16_t attrib_index, uint16_t offset,
                                             uint16_t *p_length, uint8_t **pp_value)
{
    (void)conn_id;
    (void)service_id;
    (void)offset;

    if (attrib_index != APP_BLE_CTRL_STATUS_INDEX)
    {
        return APP_RESULT_ATTR_NOT_FOUND;
    }

    *pp_value = s_status_value;
    *p_length = s_status_len;
    return APP_RESULT_SUCCESS;
}

static T_APP_RESULT app_ble_ctrl_attr_write_cb(uint8_t conn_id, T_SERVER_ID service_id,
                                               uint16_t attrib_index, T_WRITE_TYPE write_type,
                                               uint16_t length, uint8_t *p_value,
                                               P_FUN_WRITE_IND_POST_PROC *p_write_ind_post_proc)
{
    (void)write_type;

    if (p_write_ind_post_proc != NULL)
    {
        *p_write_ind_post_proc = NULL;
    }

    if (attrib_index != APP_BLE_CTRL_CMD_INDEX)
    {
        return APP_RESULT_ATTR_NOT_FOUND;
    }
    if ((p_value == NULL) || (length > APP_BLE_CMD_MAX_LEN))
    {
        return APP_RESULT_INVALID_VALUE_SIZE;
    }

    APP_PRINT_INFO2("hmi cmd: conn %d len %d", conn_id, length);
    if (s_write_cb != NULL)
    {
        s_write_cb(conn_id, p_value, length);
    }
    return APP_RESULT_SUCCESS;
}

static void app_ble_ctrl_cccd_update_cb(uint8_t conn_id, T_SERVER_ID service_id,
                                        uint16_t cccd_index, uint16_t cccd_value)
{
    (void)service_id;
    (void)cccd_index;

    s_notify_enabled = (cccd_value & GATT_CLIENT_CHAR_CONFIG_NOTIFY) != 0;
    APP_PRINT_INFO2("hmi cccd: conn %d notify %d", conn_id, s_notify_enabled);
}

static const T_FUN_GATT_SERVICE_CBS app_ble_ctrl_cbs =
{
    app_ble_ctrl_attr_read_cb,
    app_ble_ctrl_attr_write_cb,
    app_ble_ctrl_cccd_update_cb,
};

uint8_t app_ble_ctrl_service_id(void)
{
    return (uint8_t)s_service_id;
}

bool app_ble_ctrl_service_add(app_ble_ctrl_write_cb_t write_cb)
{
    s_write_cb = write_cb;

    if (!server_add_service(&s_service_id, (uint8_t *)app_ble_ctrl_attr_tbl,
                            sizeof(app_ble_ctrl_attr_tbl), app_ble_ctrl_cbs))
    {
        APP_PRINT_ERROR0("app_ble_ctrl_service_add failed");
        s_service_id = 0xFF;
        return false;
    }

    APP_PRINT_INFO1("hmi service registered, id %d", s_service_id);
    return true;
}

bool app_ble_ctrl_service_notify(uint8_t conn_id, uint8_t *data, uint16_t len)
{
    if ((s_service_id == 0xFF) || !s_notify_enabled)
    {
        return false;
    }
    return server_send_data(conn_id, s_service_id, APP_BLE_CTRL_EVENT_INDEX,
                            data, len, GATT_PDU_TYPE_ANY);
}
