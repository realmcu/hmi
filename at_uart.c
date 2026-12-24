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
#include <zephyr/drivers/uart.h>
#include <zephyr/kernel.h>

#include "trace.h"
#include "at_uart.h"

#define UART_RX_BUF_LEN   128
#define UART_LINE_MAX     200
#define UART_TX_BUF_LEN   96

static const struct device *const uart_dev = DEVICE_DT_GET(DT_ALIAS(uart3));

static uint8_t rx_dma_buf[UART_RX_BUF_LEN * 2];
static uint8_t rx_buf_index;
static char line_buf[UART_LINE_MAX];
static size_t line_len;

static char tx_buf[UART_TX_BUF_LEN];
static bool tx_busy;

static K_SEM_DEFINE(tx_done_sem, 0, 1);
static K_SEM_DEFINE(resp_sem, 0, 1);

static const char *wait_ok;
static const char *wait_err;
static bool wait_active;
static bool wait_ok_hit;

static void handle_line(const char *line)
{
    APP_PRINT_INFO1("at: %s", TRACE_STRING(line));

    if (!wait_active)
    {
        return;
    }

    if (wait_err != NULL && strstr(line, wait_err) != NULL)
    {
        wait_active = false;
        wait_ok_hit = false;
        k_sem_give(&resp_sem);
        return;
    }

    if (wait_ok != NULL && strstr(line, wait_ok) != NULL)
    {
        wait_active = false;
        wait_ok_hit = true;
        k_sem_give(&resp_sem);
    }
}

static void consume_rx(const uint8_t *data, size_t len)
{
    for (size_t i = 0; i < len; ++i)
    {
        char ch = (char)data[i];

        if (ch == '\r')
        {
            continue;
        }

        if (ch == '\n')
        {
            if (line_len > 0)
            {
                line_buf[line_len] = '\0';
                handle_line(line_buf);
                line_len = 0;
            }
            continue;
        }

        if (line_len + 1 < sizeof(line_buf))
        {
            line_buf[line_len++] = ch;
        }
        else
        {
            line_len = 0;
        }
    }
}

static void uart_async_callback(const struct device *dev, struct uart_event *evt, void *user_data)
{
    ARG_UNUSED(dev);
    ARG_UNUSED(user_data);

    switch (evt->type)
    {
    case UART_TX_DONE:
        tx_busy = false;
        k_sem_give(&tx_done_sem);
        break;

    case UART_RX_RDY:
        consume_rx(&evt->data.rx.buf[evt->data.rx.offset], evt->data.rx.len);
        break;

    case UART_RX_BUF_REQUEST:
        rx_buf_index ^= 1U;
        uart_rx_buf_rsp(uart_dev,
                        &rx_dma_buf[rx_buf_index * UART_RX_BUF_LEN],
                        UART_RX_BUF_LEN);
        break;

    default:
        break;
    }
}

int at_uart_init(void)
{
    int ret;

    if (!device_is_ready(uart_dev))
    {
        APP_PRINT_ERROR0("uart3 not ready");
        return -ENODEV;
    }

    ret = uart_callback_set(uart_dev, uart_async_callback, NULL);
    if (ret != 0)
    {
        APP_PRINT_ERROR1("uart callback set failed: %d", ret);
        return ret;
    }

    rx_buf_index = 0;
    ret = uart_rx_enable(uart_dev, rx_dma_buf, UART_RX_BUF_LEN, 0);
    if (ret != 0)
    {
        APP_PRINT_ERROR1("uart rx enable failed: %d", ret);
        return ret;
    }

    APP_PRINT_INFO0("uart3 ready");
    return 0;
}

int at_uart_cmd(const char *cmd, const char *ok_token, const char *err_token, int timeout_ms)
{
    int ret;
    int len;

    len = snprintk(tx_buf, sizeof(tx_buf), "%s\r\n", cmd);
    if (len <= 0 || len >= (int)sizeof(tx_buf))
    {
        return -ENOMEM;
    }

    if (tx_busy)
    {
        k_sem_take(&tx_done_sem, K_MSEC(1000));
    }

    wait_ok = ok_token;
    wait_err = err_token;
    wait_ok_hit = false;
    wait_active = true;
    k_sem_reset(&resp_sem);

    APP_PRINT_INFO1("at send: %s", TRACE_STRING(cmd));

    tx_busy = true;
    ret = uart_tx(uart_dev, tx_buf, (size_t)len, SYS_FOREVER_US);
    if (ret != 0)
    {
        tx_busy = false;
        wait_active = false;
        APP_PRINT_ERROR1("uart tx failed: %d", ret);
        return ret;
    }

    ret = k_sem_take(&resp_sem, K_MSEC(timeout_ms));
    if (ret != 0)
    {
        wait_active = false;
        APP_PRINT_INFO1("at timeout: %s", TRACE_STRING(cmd));
        return -ETIMEDOUT;
    }

    return wait_ok_hit ? 0 : -EIO;
}
