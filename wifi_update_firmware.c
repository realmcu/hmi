/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/kernel.h>

#include "fmc_api.h"
#include "rtl876x_gpio.h"
#include "rtl876x_pinmux.h"
#include "trace.h"

#include "at_uart.h"
#include "wifi_update_firmware.h"

/* Z2 GPIO_0 (TEST_MODE_SEL) has an external 10K pull-down and Z2 GPIO_13 a 10K
 * pull-up; the strap pair (GPIO_0, GPIO_13) = (1, 1) puts the z2plus ROM into
 * its UART MP download mode. P5_6 is the 8783 pin routed to GPIO_0 (the EVB
 * joins them across the DP21 pad pair; inside the SiP only the SDIO and UART
 * pins are bonded between the two dies). The download UART is the same uart3
 * link (P5_4/P5_5) used for AT commands. */
#define WIFI_FW_CTRL_PIN     P5_6
/* WL_PWEN, z2plus module power enable. */
#define WIFI_FW_POWER_PIN       P6_4

#define WIFI_FW_BAUD_BOOT    115200U
#define WIFI_FW_BAUD_FAST    1000000U

#define XM_STX             0x02
#define XM_EOT             0x04
#define XM_ACK             0x06
#define XM_NAK             0x15
#define XM_BLOCK           1024U
#define XM_FRAME           (XM_BLOCK + 4U)

#define WIFI_FW_LOG_MAX      48

static uint8_t xm_frame[XM_FRAME];
static uint8_t xm_chunk[XM_BLOCK];

static void mp_log_rx(const char *tag, const uint8_t *buf, int n)
{
    char hex[WIFI_FW_LOG_MAX * 3 + 1];
    size_t pos = 0;
    int show = n;

    if (show < 0)
    {
        show = 0;
    }
    if (show > WIFI_FW_LOG_MAX)
    {
        show = WIFI_FW_LOG_MAX;
    }

    hex[0] = '\0';
    for (int i = 0; i < show; ++i)
    {
        int w;

        if (pos + 4U >= sizeof(hex))
        {
            break;
        }
        w = snprintk(&hex[pos], sizeof(hex) - pos, "%02x ", buf[i]);
        if (w > 0)
        {
            pos += (size_t)w;
        }
    }

    APP_PRINT_INFO3("wifi_fw %s: n=%d %s", TRACE_STRING(tag), n, TRACE_STRING(hex));
}

static const uint8_t *mp_find_token(const uint8_t *buf, size_t len,
                                    const char *tok, size_t tok_len)
{
    if (len < tok_len)
    {
        return NULL;
    }

    for (size_t i = 0; i + tok_len <= len; ++i)
    {
        if (memcmp(&buf[i], tok, tok_len) == 0)
        {
            return &buf[i];
        }
    }

    return NULL;
}

static void wifi_fw_ctrl_level(bool high)
{
    Pad_HighSpeedMuxSel(WIFI_FW_CTRL_PIN, FROM_AON_DOMAIN);
    Pad_Config(WIFI_FW_CTRL_PIN, PAD_SW_MODE, PAD_IS_PWRON, PAD_PULL_NONE,
               PAD_OUT_ENABLE, high ? PAD_OUT_HIGH : PAD_OUT_LOW);
    APP_PRINT_INFO3("wifi_fw: P5_6 %s outctrl=0x%x lvl=%u", TRACE_STRING(high ? "HIGH" : "LOW"),
                    Pad_GetOutputCtrl(WIFI_FW_CTRL_PIN),
                    GPIO_ReadInputDataBitByPinNum(WIFI_FW_CTRL_PIN));
}

void wifi_power_cycle(void)
{
    Pad_Config(WIFI_FW_POWER_PIN, PAD_SW_MODE, PAD_IS_PWRON, PAD_PULL_DOWN,
               PAD_OUT_ENABLE, PAD_OUT_LOW);
    k_msleep(500);
    Pad_Config(WIFI_FW_POWER_PIN, PAD_SW_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_ENABLE, PAD_OUT_HIGH);
    k_msleep(1000);
}

/* The ROM download loader answers "ping\n" with "ping". */
static int mp_command_ping(void)
{
    uint8_t rx[32];

    for (int attempt = 0; attempt < 3; ++attempt)
    {
        int n;

        at_uart_raw_flush();
        (void)at_uart_raw_send((const uint8_t *)"ping\n", 5);
        n = at_uart_raw_recv(rx, sizeof(rx), 500);
        if (n > 0)
        {
            mp_log_rx("ping", rx, n);
            if (mp_find_token(rx, (size_t)n, "ping", 4) != NULL)
            {
                return 0;
            }
        }
        k_msleep(100);
    }

    return -ETIMEDOUT;
}

static int mp_command_setup(void)
{
    uint8_t rx[64];
    int n;

    /* Disable the ROM watchdog (WDT control register write used by PG tool). */
    at_uart_raw_flush();
    (void)at_uart_raw_send((const uint8_t *)"EW 40002800 7EFFFFFF\n", 21);
    n = at_uart_raw_recv(rx, sizeof(rx), 200);
    if (n > 0)
    {
        mp_log_rx("EW", rx, n);
    }

    /* Reconfigure the loader and this UART to the fast download baud rate. */
    at_uart_raw_flush();
    (void)at_uart_raw_send((const uint8_t *)"ucfg 1000000 0 0\n", 17);
    k_msleep(50);
    if (at_uart_raw_set_baud(WIFI_FW_BAUD_FAST) != 0)
    {
        APP_PRINT_ERROR0("wifi_fw ucfg: uart switch failed");
        return -EIO;
    }

    n = at_uart_raw_recv(rx, sizeof(rx), 1000);
    if (n > 0)
    {
        mp_log_rx("ucfg", rx, n);
    }
    if ((n < 2) || (rx[0] != 'O') || (rx[1] != 'K'))
    {
        APP_PRINT_ERROR0("wifi_fw ucfg: no OK");
        return -EIO;
    }

    /* Ask the ROM to load its built-in flash loader. */
    at_uart_raw_flush();
    (void)at_uart_raw_send((const uint8_t *)"floader\r\n", 10);
    n = at_uart_raw_recv(rx, sizeof(rx), 400);
    if (n > 0)
    {
        mp_log_rx("floader", rx, n);
    }
    else
    {
        APP_PRINT_INFO0("wifi_fw floader: no reply, retry");
        at_uart_raw_flush();
        (void)at_uart_raw_send((const uint8_t *)"floader\r\n", 10);
        n = at_uart_raw_recv(rx, sizeof(rx), 400);
        if (n > 0)
        {
            mp_log_rx("floader2", rx, n);
        }
    }

    return 0;
}

static int mp_command_fwd(uint32_t flash_offset)
{
    char cmd[40];
    uint8_t rx[32];
    int len;
    int n;

    /* The loader takes the flash address in hex, like the PG tool's
     * "fwd 0 1 0x0000c000" setting. */
    len = snprintk(cmd, sizeof(cmd), "fwd 0 1 0x%x\n", (unsigned int)flash_offset);
    if ((len <= 0) || (len >= (int)sizeof(cmd)))
    {
        return -EINVAL;
    }

    at_uart_raw_flush();
    (void)at_uart_raw_send((const uint8_t *)"pkt 1028\n", 9);
    k_msleep(10);
    (void)at_uart_raw_send((const uint8_t *)cmd, (size_t)len);
    /* Like the PG tool: let the loader digest pkt/fwd, drop whatever it sent
     * right away, then wait for a fresh invitation to send the first block. */
    k_msleep(100);
    at_uart_raw_flush();

    for (int i = 0; i < 10; ++i)
    {
        n = at_uart_raw_recv(rx, sizeof(rx), 1000);
        if (n > 0)
        {
            mp_log_rx("fwd", rx, n);
            for (int k = 0; k < n; ++k)
            {
                if (rx[k] == XM_NAK)
                {
                    return 0;
                }
            }
        }
    }

    APP_PRINT_ERROR0("wifi_fw fwd: no NAK from loader");
    return -EIO;
}

static int xm_send_block(uint8_t seq, const uint8_t *data, size_t len)
{
    uint8_t sum = 0;

    if (len > XM_BLOCK)
    {
        len = XM_BLOCK;
    }

    xm_frame[0] = XM_STX;
    xm_frame[1] = seq;
    xm_frame[2] = (uint8_t)(0xFFU - seq);
    if (len > 0U)
    {
        memcpy(&xm_frame[3], data, len);
    }
    for (size_t i = len; i < XM_BLOCK; ++i)
    {
        xm_frame[3 + i] = 0x1A;   /* XMODEM CP/M EOF padding */
    }
    for (size_t i = 0; i < XM_BLOCK; ++i)
    {
        sum = (uint8_t)(sum + xm_frame[3 + i]);
    }
    xm_frame[3 + XM_BLOCK] = sum;

    for (int retry = 0; retry < 5; ++retry)
    {
        uint8_t resp = 0;
        int n;

        if (at_uart_raw_send(xm_frame, XM_FRAME) != 0)
        {
            return -EIO;
        }

        n = at_uart_raw_recv(&resp, 1, 3000);
        if ((n == 1) && (resp == XM_ACK))
        {
            k_msleep(20);
            return 0;
        }
        if ((n == 1) && (resp == XM_NAK))
        {
            APP_PRINT_INFO1("wifi_fw block %u: NAK, resend", seq);
            continue;
        }
        APP_PRINT_INFO3("wifi_fw block %u: unexpected response n=%d b=0x%02x", seq, n, resp);
    }

    return -EIO;
}

static int mp_transfer(uint32_t payload_addr, uint32_t len)
{
    uint32_t off = 0;
    uint8_t seq = 0;
    int ret;

    while (off < len)
    {
        size_t chunk = (size_t)(len - off);

        if (chunk > XM_BLOCK)
        {
            chunk = XM_BLOCK;
        }

        if (!fmc_flash_nor_read(payload_addr + off, xm_chunk, (uint32_t)chunk))
        {
            APP_PRINT_ERROR1("wifi_fw: flash read failed at 0x%x", (unsigned int)(payload_addr + off));
            return -EIO;
        }

        seq++;
        ret = xm_send_block(seq, xm_chunk, chunk);
        if (ret != 0)
        {
            APP_PRINT_ERROR1("wifi_fw: block %u failed", seq);
            return ret;
        }
        off += (uint32_t)chunk;
    }

    APP_PRINT_INFO1("wifi_fw: sent %u bytes", (unsigned int)len);
    return 0;
}

static void mp_finish(void)
{
    uint8_t eot = XM_EOT;
    uint8_t rx[16];
    int n;

    at_uart_raw_flush();
    (void)at_uart_raw_send(&eot, 1);
    n = at_uart_raw_recv(rx, sizeof(rx), 500);
    if (n > 0)
    {
        mp_log_rx("eot", rx, n);
    }

    at_uart_raw_flush();
    (void)at_uart_raw_send((const uint8_t *)"ucfg 115200 0 0\n", 16);
    k_msleep(50);
    (void)at_uart_raw_set_baud(WIFI_FW_BAUD_BOOT);
    n = at_uart_raw_recv(rx, sizeof(rx), 500);
    if (n > 0)
    {
        mp_log_rx("ucfg115200", rx, n);
    }
}

static int mp_check_image(const struct wifi_fw_image_hdr *hdr)
{
    uint32_t payload_addr = WIFI_FW_IMAGE_ADDR + (uint32_t)WIFI_FW_IMAGE_HDR_SIZE;

    if (memcmp(hdr->magic, "WIFIFW01", 8) != 0)
    {
        APP_PRINT_ERROR0("wifi_fw: no image in flash");
        return -ENOENT;
    }
    if ((hdr->length == 0U) || (hdr->length > (WIFI_FW_IMAGE_MAX - WIFI_FW_IMAGE_HDR_SIZE)))
    {
        APP_PRINT_ERROR1("wifi_fw: bad image length %u", (unsigned int)hdr->length);
        return -EINVAL;
    }
    if ((hdr->flash_offset & 0xFFFU) != 0U)
    {
        APP_PRINT_ERROR1("wifi_fw: bad flash offset 0x%x", (unsigned int)hdr->flash_offset);
        return -EINVAL;
    }

    if (hdr->crc32 != 0U)
    {
        uint32_t crc = 0xFFFFFFFFU;
        uint32_t off = 0;

        while (off < hdr->length)
        {
            uint32_t chunk = hdr->length - off;

            if (chunk > XM_BLOCK)
            {
                chunk = XM_BLOCK;
            }
            if (!fmc_flash_nor_read(payload_addr + off, xm_chunk, chunk))
            {
                return -EIO;
            }
            for (uint32_t i = 0; i < chunk; ++i)
            {
                crc ^= xm_chunk[i];
                for (int b = 0; b < 8; ++b)
                {
                    crc = (crc & 1U) ? ((crc >> 1) ^ 0xEDB88320U) : (crc >> 1);
                }
            }
            off += chunk;
        }
        crc = ~crc;
        if (crc != hdr->crc32)
        {
            APP_PRINT_ERROR2("wifi_fw: crc mismatch 0x%x != 0x%x", (unsigned int)crc,
                             (unsigned int)hdr->crc32);
            return -EIO;
        }
    }

    return 0;
}

int wifi_update_firmware(void)
{
    struct wifi_fw_image_hdr hdr;
    uint32_t payload_addr = WIFI_FW_IMAGE_ADDR + (uint32_t)WIFI_FW_IMAGE_HDR_SIZE;
    int ret;

    if (!fmc_flash_nor_read(WIFI_FW_IMAGE_ADDR, &hdr, sizeof(hdr)))
    {
        APP_PRINT_ERROR0("wifi_fw: cannot read flash header");
        return -EIO;
    }

    ret = mp_check_image(&hdr);
    if (ret != 0)
    {
        return ret;
    }
    APP_PRINT_INFO2("wifi_fw: image len=%u offset=0x%x", (unsigned int)hdr.length,
                    (unsigned int)hdr.flash_offset);

    /* Assert the download strap and power cycle into the ROM download mode. */
    wifi_fw_ctrl_level(true);
    wifi_power_cycle();
    k_msleep(200);

    ret = at_uart_raw_begin(WIFI_FW_BAUD_BOOT);
    if (ret == 0)
    {
        ret = mp_command_ping();
    }
    if (ret == 0)
    {
        ret = mp_command_setup();
    }
    if (ret == 0)
    {
        ret = mp_command_fwd(hdr.flash_offset);
    }
    if (ret == 0)
    {
        ret = mp_transfer(payload_addr, hdr.length);
    }
    if (ret == 0)
    {
        mp_finish();
    }

    /* Back to normal boot: release the strap and power cycle again. */
    at_uart_raw_end();
    wifi_fw_ctrl_level(false);
    wifi_power_cycle();

    APP_PRINT_INFO1("wifi_fw: download %s", TRACE_STRING(ret == 0 ? "ok" : "failed"));
    return ret;
}
