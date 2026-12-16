#include "app_ota_mode.h"

#include "app_ota.h"
#include "app_bt_task.h"
#include "gap_conn_le.h"
#include "indirect_access.h"
#include "wdg.h"

#include <stdio.h>
#include "trace.h"

#define BTAON_FAST_REBOOT_SW_INFO0 0x2

typedef union
{
    uint16_t d16;
    struct
    {
        uint16_t ota_valid: 1;
        uint16_t is_rom_code_patch: 1;
        uint16_t is_fw_trig_wdg_to: 1;
        uint16_t is_airplane_mode: 1;
        uint16_t is_send_patch_end_evt: 1;
        uint16_t ota_mode: 1;
        uint16_t reserved: 10;
    };
} T_OTA_FASTBOOT_FLAG;

static bool ota_mode_active;
static volatile bool ota_switch_pending;

static T_OTA_FASTBOOT_FLAG read_fastboot_flag(void)
{
    T_OTA_FASTBOOT_FLAG flag;
    flag.d16 = btaon_fast_read_safe(BTAON_FAST_REBOOT_SW_INFO0);
    return flag;
}

static void write_fastboot_flag(T_OTA_FASTBOOT_FLAG flag)
{
    btaon_fast_write_safe(BTAON_FAST_REBOOT_SW_INFO0, flag.d16);
}

bool app_ota_mode_requested(void)
{
    return read_fastboot_flag().ota_mode != 0;
}

void app_ota_mode_clear_request(void)
{
    T_OTA_FASTBOOT_FLAG flag = read_fastboot_flag();
    flag.ota_mode = 0;
    write_fastboot_flag(flag);
}

bool app_ota_mode_is_active(void)
{
    return ota_mode_active;
}

void app_ota_mode_set_active(bool active)
{
    ota_mode_active = active;
}

void app_ota_mode_request_switch(uint8_t conn_id)
{
    ota_switch_pending = true;
    (void)le_disconnect(conn_id);
}

bool app_ota_mode_consume_switch_request(void)
{
    bool pending = ota_switch_pending;
    ota_switch_pending = false;
    return pending;
}

void app_ota_mode_switch_and_reset(void)
{
    T_OTA_FASTBOOT_FLAG flag = read_fastboot_flag();
    flag.ota_mode = 1;
    write_fastboot_flag(flag);
    chip_reset(RESET_ALL_EXCEPT_AON);
}

bool app_boot_enter_ota(void)
{
#if defined(CONFIG_DFU_NORMAL_OTA) && CONFIG_DFU_NORMAL_OTA
    if (!app_ota_mode_requested())
    {
        return false;
    }

    printf("[OTA] enter dedicated normal OTA mode\n");
    DBG_DIRECT("[OTA] enter dedicated normal OTA mode");
    app_ota_mode_clear_request();
    app_ota_mode_set_active(true);
    if (app_bt_task_start_ota_mode())
    {
        return true;
    }
    printf("[OTA] failed to start OTA task\n");
    DBG_DIRECT("[OTA] failed to start OTA task");
#endif
    return false;
}
