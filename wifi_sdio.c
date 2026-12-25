/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/sd/sd.h>
#include <zephyr/sd/sdio.h>

#include "trace.h"
#include "wdg.h"
#include "wifi_sdio.h"

#define SDIO_RX_BUF_SIZE        4096

#define SDIO_LOCAL_DEVICE_ID                    0
#define WLAN_RX_FIFO_DEVICE_ID                  7
#define WLAN_RX_FIFO_MSK                        0x3

#define SDIO_REG_STATIS_RECOVERY_TIMOUT         0x02
#define SDIO_REG_32K_TRANS_IDLE_TIME            0x04
#define SDIO_REG_HIMR                           0x14
#define SDIO_REG_HISR                           0x18
#define SDIO_REG_RX0_REQ_LEN                    0x1c
#define SDIO_REG_FREE_TXBD_NUM                  0x20
#define SDIO_REG_HCPWM                          0x38
#define SDIO_REG_CPU_IND                        0x87
#define SDIO_REG_AVAI_BD_NUM_TH_L               0xD0
#define SDIO_REG_AVAI_BD_NUM_TH_H               0xD4
#define SDIO_REG_FREE_RXBD_CNT                  0x1DA

#define SDIO_HISR_RX_REQUEST                    BIT(0)
#define SDIO_HISR_AVAL_INT                      BIT(1)
#define SDIO_HISR_TXPKT_OVER_BUFF               BIT(2)
#define SDIO_HISR_TX_AGG_SIZE_MISMATCH          BIT(3)
#define SDIO_HISR_TXBD_OVF                      BIT(4)
#define SDIO_HISR_C2H_MSG_INT                   BIT(17)
#define SDIO_HISR_CPWM1                         BIT(18)
#define SDIO_HISR_CPWM2                         BIT(19)
#define SDIO_HISR_H2C_BUS_FAIL                  BIT(20)
#define SDIO_HISR_CPU_NOT_RDY                   BIT(22)

#define MASK_SDIO_HISR_CLEAR (SDIO_HISR_TXPKT_OVER_BUFF | \
                              SDIO_HISR_TX_AGG_SIZE_MISMATCH | \
                              SDIO_HISR_TXBD_OVF | \
                              SDIO_HISR_C2H_MSG_INT | \
                              SDIO_HISR_CPWM1 | \
                              SDIO_HISR_CPWM2 | \
                              SDIO_HISR_H2C_BUS_FAIL | \
                              SDIO_HISR_CPU_NOT_RDY)

#define SDIO_HIMR_RX_REQUEST_MSK                BIT(0)
#define SDIO_HIMR_AVAL_MSK                      BIT(1)
#define SDIO_HIMR_CPWM1_MSK                     BIT(18)

typedef struct
{
    uint32_t ip_addr;
    uint16_t port;
    uint8_t seq;
    uint8_t rsvd1;
    uint32_t rsvd2;
    uint32_t rsvd3;
} extdesc_t;

typedef struct
{
    uint32_t pkt_len: 16;
    uint32_t offset: 8;
    uint32_t rsvd0: 6;
    uint32_t icv: 1;
    uint32_t crc: 1;
    uint32_t type: 8;
    uint32_t rsvd1: 24;
    uint32_t rsvd2;
    uint32_t rsvd3;
    uint32_t rsvd4;
    uint32_t seq: 8;
    uint32_t rsvd5: 24;
    extdesc_t ext_desc;
} rxdesc_t;

static const struct device *const sdhc_dev = DEVICE_DT_GET(DT_ALIAS(sdhc0));
static const struct gpio_dt_spec wifi_int = GPIO_DT_SPEC_GET(DT_ALIAS(wifi_int), gpios);

static struct sd_card wifi_card;
static struct sdio_func wifi_sdio_func;
static struct gpio_callback wifi_int_cb_data;
static K_SEM_DEFINE(sdio_int_sem, 0, UINT_MAX);

/*
 * NOTE: known SDIO D-cache bug - the SDH driver does not maintain the
 * D-cache around SDIO (CMD53) data transfers, so a buffer in cacheable
 * SRAM/PSRAM can be read back stale after the controller's DMA write.
 * Keep this buffer static so it is linked into DTCM (not cached).
 */
static uint32_t sdio_read_buf[SDIO_RX_BUF_SIZE / sizeof(uint32_t)];

static struct wifi_sdio_stats stats;

static void wifi_sdio_int_handler(const struct device *port,
                                  struct gpio_callback *cb,
                                  uint32_t pins)
{
    ARG_UNUSED(port);
    ARG_UNUSED(cb);
    ARG_UNUSED(pins);

    k_sem_give(&sdio_int_sem);
}

static bool sdio_read_packet(uint8_t *read_data, uint16_t *size)
{
    static uint32_t fifo_cnt;
    uint32_t rx_len = 0;

    int rc;

    rc = sdio_read_addr(&wifi_sdio_func, SDIO_REG_RX0_REQ_LEN, (uint8_t *)&rx_len, 4);
    if (rc != 0)
    {
        APP_PRINT_ERROR1("sdio read rxlen rc=%d", rc);
        return false;
    }
    rx_len &= 0xFFFF;
    rx_len = ((rx_len >> 2) + ((rx_len & 3U) ? 1U : 0U)) << 2;

    if (rx_len == 0U || rx_len > *size)
    {
        return false;
    }

    {
        uint32_t reg = (WLAN_RX_FIFO_DEVICE_ID << 13) | (fifo_cnt & WLAN_RX_FIFO_MSK);
        uint16_t free_cnt = 1;

        fifo_cnt++;
        rc = sdio_read_addr(&wifi_sdio_func, reg, read_data, rx_len);
        if (rc != 0)
        {
            APP_PRINT_ERROR2("sdio read data rc=%d len=%u", rc, rx_len);
            return false;
        }
        rc = sdio_write_addr(&wifi_sdio_func, SDIO_REG_FREE_RXBD_CNT,
                             (uint8_t *)&free_cnt, 2);
        if (rc != 0)
        {
            APP_PRINT_ERROR1("sdio write freebd rc=%d", rc);
        }
        *size = (uint16_t)rx_len;
        return true;
    }
}

static void sdio_drain_packets(void)
{
    for (;;)
    {
        uint16_t read_size = sizeof(sdio_read_buf);
        rxdesc_t *rx_desc = (rxdesc_t *)sdio_read_buf;

        if (!sdio_read_packet((uint8_t *)sdio_read_buf, &read_size))
        {
            break;
        }

        if (read_size < sizeof(*rx_desc) || rx_desc->pkt_len == 0U)
        {
            continue;
        }

        if (rx_desc->offset >= read_size)
        {
            APP_PRINT_ERROR1("invalid rx offset=%u", rx_desc->offset);
            continue;
        }

        stats.packets++;
        stats.bytes += rx_desc->pkt_len;
        stats.last_len = rx_desc->pkt_len;

        {
            const uint8_t *p = ((uint8_t *)sdio_read_buf) + rx_desc->offset;

            for (uint16_t i = 0; i < rx_desc->pkt_len; i++)
            {
                stats.sum += p[i];
            }
        }

        if (!stats.first_valid)
        {
            uint16_t n = rx_desc->pkt_len > sizeof(stats.first_bytes)
                             ? sizeof(stats.first_bytes)
                             : rx_desc->pkt_len;

            memcpy(stats.first_bytes, ((uint8_t *)sdio_read_buf) + rx_desc->offset, n);
            if (n >= 4U)
            {
                stats.first_word = (uint32_t)stats.first_bytes[0] |
                                   ((uint32_t)stats.first_bytes[1] << 8) |
                                   ((uint32_t)stats.first_bytes[2] << 16) |
                                   ((uint32_t)stats.first_bytes[3] << 24);
            }
            stats.first_valid = 1;
        }
    }
}

static void sdio_thread(void *p1, void *p2, void *p3)
{
    ARG_UNUSED(p1);
    ARG_UNUSED(p2);
    ARG_UNUSED(p3);

    while (true)
    {
        wdg_kick();
        k_sem_take(&sdio_int_sem, K_MSEC(20));
        wdg_kick();
        sdio_drain_packets();
    }
}

K_THREAD_DEFINE(sdio_thread_id, 2048, sdio_thread, NULL, NULL, NULL, 5, 0, 0);

void wifi_sdio_get_stats(struct wifi_sdio_stats *out)
{
    *out = stats;
}

int wifi_sdio_init(void)
{
    int ret;
    uint8_t read_val = 0;
    uint32_t read_reg = 0;
    uint32_t write_data = 0xFFFFFFFF;

    if (!device_is_ready(sdhc_dev))
    {
        APP_PRINT_ERROR0("sdhc0 not ready");
        return -ENODEV;
    }

    ret = sd_init(sdhc_dev, &wifi_card);
    if (ret != 0)
    {
        APP_PRINT_ERROR1("sd_init failed: %d", ret);
        return ret;
    }

    ret = sdio_init_func(&wifi_card, &wifi_sdio_func, 1);
    if (ret != 0)
    {
        APP_PRINT_ERROR1("sdio_init_func failed: %d", ret);
        return ret;
    }

    ret = sdio_set_block_size(&wifi_sdio_func, wifi_sdio_func.cis.max_blk_size);
    if (ret != 0)
    {
        APP_PRINT_ERROR1("sdio_set_block_size failed: %d", ret);
        return ret;
    }

    sdio_write_byte(&wifi_card.func0, 0x110, 0x00);
    sdio_write_byte(&wifi_card.func0, 0x111, 0x02);
    sdio_read_byte(&wifi_card.func0, SDIO_REG_STATIS_RECOVERY_TIMOUT, &read_val);
    sdio_write_byte(&wifi_card.func0, SDIO_REG_STATIS_RECOVERY_TIMOUT, 0x02);
    sdio_read_byte(&wifi_card.func0, 0x03, &read_val);
    sdio_write_byte(&wifi_card.func0, 0x110, 0x00);
    sdio_write_byte(&wifi_card.func0, 0x111, 0x02);
    sdio_read_byte(&wifi_sdio_func, SDIO_REG_CPU_IND, &read_val);
    sdio_read_addr(&wifi_sdio_func, SDIO_REG_FREE_TXBD_NUM, (uint8_t *)&read_reg, 4);

    sdio_write_byte(&wifi_sdio_func, SDIO_REG_AVAI_BD_NUM_TH_L, 0x16);
    sdio_write_byte(&wifi_sdio_func, 0xD1, 0x00);
    sdio_write_byte(&wifi_sdio_func, SDIO_REG_AVAI_BD_NUM_TH_H, 0x0b);
    sdio_write_byte(&wifi_sdio_func, 0xD5, 0x00);

    sdio_write_addr(&wifi_sdio_func, SDIO_REG_HISR, (uint8_t *)&write_data, 4);
    write_data = 0;
    sdio_write_addr(&wifi_sdio_func, SDIO_REG_HIMR, (uint8_t *)&write_data, 4);
    sdio_read_byte(&wifi_sdio_func, 0x21, &read_val);
    sdio_read_byte(&wifi_sdio_func, SDIO_REG_FREE_TXBD_NUM, &read_val);
    sdio_read_byte(&wifi_sdio_func, SDIO_REG_HCPWM, &read_val);

    sdio_read_byte(&wifi_card.func0, SDIO_REG_32K_TRANS_IDLE_TIME, &read_val);
    sdio_write_byte(&wifi_card.func0, SDIO_REG_32K_TRANS_IDLE_TIME, 0x03);

    write_data = SDIO_HIMR_RX_REQUEST_MSK | SDIO_HIMR_CPWM1_MSK;
    sdio_write_addr(&wifi_sdio_func, SDIO_REG_HIMR, (uint8_t *)&write_data, 4);

    if (!device_is_ready(wifi_int.port))
    {
        APP_PRINT_ERROR0("wifi_int gpio not ready");
        return -ENODEV;
    }

    ret = gpio_pin_configure_dt(&wifi_int, GPIO_INPUT | GPIO_PULL_UP);
    if (ret != 0)
    {
        APP_PRINT_ERROR1("wifi_int configure failed: %d", ret);
        return ret;
    }

    ret = gpio_pin_interrupt_configure_dt(&wifi_int, GPIO_INT_EDGE_TO_ACTIVE);
    if (ret != 0)
    {
        APP_PRINT_ERROR1("wifi_int irq configure failed: %d", ret);
        return ret;
    }

    gpio_init_callback(&wifi_int_cb_data, wifi_sdio_int_handler, BIT(wifi_int.pin));
    gpio_add_callback(wifi_int.port, &wifi_int_cb_data);

    APP_PRINT_INFO0("sdio ready");
    return 0;
}
