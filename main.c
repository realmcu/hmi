/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <stdint.h>
#include <string.h>

#include <zephyr/kernel.h>

#include "rtl876x_pinmux.h"
#include "trace.h"
#include "wdg.h"

#include "at_uart.h"
#include "wifi_sdio.h"
#include "wifi_update_firmware.h"

/* z2plus Wi-Fi module power enable and RF switch pins. */
#define WIFI_EN_PIN     P6_4
#define RF_SWITCH_V1    P6_0
#define RF_SWITCH_V2    P6_2

/* Demo AP and TCP/UDP peer (see Kconfig). */
#define DEMO_SSID        CONFIG_WIFI_DEMO_SSID
#define DEMO_PASSWORD    CONFIG_WIFI_DEMO_PASSWORD
#define DEMO_SERVER_IP   CONFIG_WIFI_DEMO_SERVER_IP

static void wifi_enable(void)
{
    Pad_Config(WIFI_EN_PIN, PAD_SW_MODE, PAD_IS_PWRON, PAD_PULL_UP, PAD_OUT_ENABLE, PAD_OUT_LOW);
    k_msleep(200);
    Pad_Config(WIFI_EN_PIN, PAD_SW_MODE, PAD_IS_PWRON, PAD_PULL_UP, PAD_OUT_ENABLE, PAD_OUT_HIGH);
    k_msleep(2000);

    Pad_Config(RF_SWITCH_V1, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_NONE,
               PAD_OUT_DISABLE, PAD_OUT_HIGH);
    Pinmux_Config(RF_SWITCH_V1, EN_EXLNA);

    Pad_Config(RF_SWITCH_V2, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_NONE,
               PAD_OUT_DISABLE, PAD_OUT_HIGH);
    Pinmux_Config(RF_SWITCH_V2, EN_EXPA);

    APP_PRINT_INFO0("z2plus power enabled");
}

static void demo_scan(void)
{
    int ret = at_uart_cmd("ATWS", "[ATWS] OK", "[ATWS] ERROR", 15000);

    APP_PRINT_INFO1("wifi scan: %s", TRACE_STRING(ret == 0 ? "ok" : "failed"));
}

static void demo_connect(void)
{
    char cmd[96];
    int ret;

    snprintk(cmd, sizeof(cmd), "ATPN=%s,%s", DEMO_SSID, DEMO_PASSWORD);
    ret = at_uart_cmd(cmd, "[ATPN] OK", "[ATPN] ERROR", 30000);

    APP_PRINT_INFO1("wifi connect: %s", TRACE_STRING(ret == 0 ? "ok" : "failed"));
}

static void demo_info(void)
{
    /* atcmd v2 answers ATW? with a "STA,<ssid>,..." line; there is no
     * trailing "[ATW?] OK" we can rely on, so complete on the STA line. */
    int ret = at_uart_cmd("ATW?", "STA,", NULL, 5000);

    APP_PRINT_INFO1("wifi info: %s", TRACE_STRING(ret == 0 ? "ok" : "failed"));
}

/* The z2plus AT firmware answers ATW? with a "STA,<ssid>,..." line. */
static bool z2_is_alive(void)
{
    for (int i = 0; i < 3; ++i)
    {
        if (at_uart_cmd("ATW?", "STA,", NULL, 1500) == 0)
        {
            return true;
        }
        k_msleep(200);
    }

    return false;
}

/* Wait for the freshly reflashed z2plus AT firmware to come up. */
static bool z2_wait_ready(int timeout_ms)
{
    int64_t deadline = k_uptime_get() + timeout_ms;

    while (k_uptime_get() < deadline)
    {
        if (at_uart_cmd("ATW?", "STA,", NULL, 800) == 0)
        {
            return true;
        }
        k_msleep(200);
    }

    return false;
}

/* SDIO data path: put the chip into file-transfer mode and start its TCP
 * server on DEMO_DATA_PORT; data then flows TCP <-> SDIO <-> this MCU. */
#define DEMO_DATA_PORT 5001

static void demo_data_path(void)
{
    int ret;

    ret = at_uart_cmd("ATST=4", "[ATST] OK", "[ATST] ERROR", 2000);
    APP_PRINT_INFO1("data path ATST=4: %s", TRACE_STRING(ret == 0 ? "ok" : "failed"));

    ret = at_uart_cmd("ATPS=0,5001", "[ATPS] OK", "[ATPS] ERROR", 5000);
    APP_PRINT_INFO1("data path ATPS: %s", TRACE_STRING(ret == 0 ? "ok" : "failed"));
}

int main(void)
{
    APP_PRINT_INFO1("wifi demo start: %s", TRACE_STRING(CONFIG_BOARD_TARGET));
    APP_PRINT_INFO3("[main] thread id 0x%08x, name %s, priority %d",
                    (unsigned int)(uintptr_t)k_current_get(),
                    TRACE_STRING(k_thread_name_get(k_current_get())),
                    k_thread_priority_get(k_current_get()));

    wifi_enable();

    if (at_uart_init() != 0)
    {
        APP_PRINT_ERROR0("at_uart_init failed");
    }
    else
    {
#if CONFIG_WIFI_DEMO_FW_UPDATE_FORCE
        bool need_download = true;
#else
        bool need_download = !z2_is_alive();
#endif

        /* A bricked z2plus does not answer AT commands; recover it through
         * the ROM UART download mode over the internal uart3 link. */
        if (need_download)
        {
            int ret = wifi_update_firmware();

            APP_PRINT_INFO1("wifi fw update: %s", TRACE_STRING(ret == 0 ? "ok" : "failed"));
            if (ret == 0)
            {
                z2_wait_ready(8000);
            }
        }

        if (wifi_sdio_init() != 0)
        {
            APP_PRINT_ERROR0("wifi_sdio_init failed");
        }

        demo_scan();
        demo_connect();
        demo_info();
        demo_data_path();
    }

    while (1)
    {
        struct wifi_sdio_stats st;

        wdg_kick();
        k_sleep(K_SECONDS(2));
        wifi_sdio_get_stats(&st);
        APP_PRINT_INFO5("sdio rx: pkts=%u bytes=%u last=%u sum=0x%08x first=0x%08x",
                        st.packets, st.bytes, st.last_len, st.sum, st.first_word);
    }

    return 0;
}
