/*
 * Copyright (c) 2024, Realtek Semiconductor Corporation. All rights reserved.
 */

#ifndef _APP_BT_AVRCP_H_
#define _APP_BT_AVRCP_H_

#include <stdint.h>
#include <stdbool.h>

#define APP_BT_MEDIA_IO_MSG_TYPE        0x7001u
#define APP_BT_MEDIA_VOLUME_IO_MSG_TYPE 0x7002u

typedef enum
{
    APP_BT_MEDIA_TOGGLE,
    APP_BT_MEDIA_PREVIOUS,
    APP_BT_MEDIA_NEXT,
    APP_BT_MEDIA_VOLUME_DOWN,
    APP_BT_MEDIA_VOLUME_UP,
    APP_BT_MEDIA_REFRESH,
} app_bt_media_command_t;

#define APP_BT_MEDIA_NAME_MAX 96

typedef struct
{
    bool connected;
    bool playing;
    bool has_position;
    uint32_t position_ms;
    uint32_t length_ms;
    char title[APP_BT_MEDIA_NAME_MAX];
    char artist[APP_BT_MEDIA_NAME_MAX];
} app_bt_media_snapshot_t;

void app_bt_avrcp_init(void);

/* Media requests are marshalled to bt_task before touching AVRCP. */
bool app_bt_media_send(app_bt_media_command_t command);
bool app_bt_media_set_volume(uint8_t percent);
void app_bt_media_handle_volume(void *value);    /* bt_task only */
void app_bt_media_handle_command(void *command); /* bt_task only */
void app_bt_media_snapshot(app_bt_media_snapshot_t *snapshot);

/* Update local play status so TG can respond to registration requests correctly */
void app_bt_avrcp_play_status_update(uint8_t *bd_addr, bool playing);

/* Update local absolute volume (0-127) so TG can respond to registration requests */
void app_bt_avrcp_volume_update(uint8_t *bd_addr, uint8_t vol_0_127);

/* Called when remote TG notifies a play status change */
void app_bt_avrcp_set_play_status_cb(void (*cb)(uint8_t *bd_addr, uint8_t play_status));

/* Called when remote TG sets absolute volume (0-127) */
void app_bt_avrcp_set_volume_cb(void (*cb)(uint8_t *bd_addr, uint8_t vol_0_127));

#endif /* _APP_BT_AVRCP_H_ */
