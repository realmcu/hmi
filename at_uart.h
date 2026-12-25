/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef AT_UART_H_
#define AT_UART_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Initialize uart3, the AT command link to the z2plus Wi-Fi module. */
int at_uart_init(void);

/* Send an AT command (without line ending) and wait for the response line that
 * contains ok_token or err_token. Every received line is logged.
 *
 * Returns 0 when ok_token matched, -EIO when err_token matched and -ETIMEDOUT
 * when neither arrived in time. */
int at_uart_cmd(const char *cmd, const char *ok_token, const char *err_token, int timeout_ms);

/* Raw byte mode used by the z2plus firmware update (UART download). While active
 * the AT line parser is bypassed and everything received is queued for
 * at_uart_raw_recv(). */
int at_uart_raw_begin(uint32_t baud);
void at_uart_raw_end(void);
int at_uart_raw_set_baud(uint32_t baud);
void at_uart_raw_flush(void);
int at_uart_raw_send(const uint8_t *data, size_t len);
int at_uart_raw_recv(uint8_t *buf, size_t max_len, int timeout_ms);

#endif /* AT_UART_H_ */
