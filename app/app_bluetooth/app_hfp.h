/*
 * Copyright (c) 2024, Realtek Semiconductor Corporation. All rights reserved.
 */

#ifndef _APP_BT_HFP_H_
#define _APP_BT_HFP_H_

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include "app_event_defs.h"

#define APP_BT_PHONE_IO_MSG_TYPE 0x7000u

typedef enum
{
    APP_BT_PHONE_DISCONNECTED = EVT_PHONE_STATE_DISCONNECTED,
    APP_BT_PHONE_IDLE = EVT_PHONE_STATE_IDLE,
    APP_BT_PHONE_INCOMING = EVT_PHONE_STATE_INCOMING,
    APP_BT_PHONE_DIALING = EVT_PHONE_STATE_DIALING,
    APP_BT_PHONE_ACTIVE = EVT_PHONE_STATE_ACTIVE,
} app_bt_phone_state_t;

bool app_bt_phone_dial(const char *number);
bool app_bt_phone_answer(void);
bool app_bt_phone_hangup(void);
bool app_bt_phone_set_muted(bool muted);
bool app_bt_phone_set_watch_audio(bool on_watch);
app_bt_phone_state_t app_bt_phone_get_state(void);
void app_bt_phone_get_number(char *out, size_t size);
bool app_bt_phone_get_muted(void);
bool app_bt_phone_get_watch_audio(void);
void app_bt_phone_handle_command(void *command); /* bt_task only; frees command. */

void app_bt_hfp_init(void);

/* Called when HF-role call status changes (BT_HFP_CALL_IDLE / INCOMING / ACTIVE) */
void app_bt_hfp_set_call_status_cb(void (*cb)(uint8_t *bd_addr, uint8_t status));

/* Called when SCO link is established; air_mode: 2=CVSD, 3=mSBC */
void app_bt_hfp_set_sco_conn_cb(void (*cb)(uint8_t *bd_addr, uint8_t air_mode));

/* Called with each SCO audio payload received */
void app_bt_hfp_set_sco_data_cb(void (*cb)(uint8_t *bd_addr, uint8_t *data, uint16_t len));

/* Called when SCO link is released */
void app_bt_hfp_set_sco_disconn_cb(void (*cb)(uint8_t *bd_addr));

bool app_bt_hfp_sco_send(uint8_t *bd_addr, uint16_t seq_num, uint8_t *buf, uint16_t len);

#endif /* _APP_BT_HFP_H_ */
