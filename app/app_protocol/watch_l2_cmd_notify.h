#ifndef _WATCH_L2_CMD_NOTIFY_H_
#define _WATCH_L2_CMD_NOTIFY_H_

#include "watch_l2_cmd_ids.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define WATCH_L2_CALL_RING        0x01u
#define WATCH_L2_CALL_ANSWER      0x02u
#define WATCH_L2_CALL_REJECT      0x03u

/* 0x04 music state / control keys. */
#define WATCH_L2_NOTIFY_MUSIC_STATE     0x20u  /* phone -> watch */
#define WATCH_L2_NOTIFY_MUSIC_CONTROL   0x21u  /* watch -> phone */
#define WATCH_L2_NOTIFY_MUSIC_REQUEST   0x22u  /* watch -> phone */

/* 0x04 find watch / find phone keys. */
#define WATCH_L2_NOTIFY_FIND_WATCH      0x30u  /* phone -> watch */
#define WATCH_L2_NOTIFY_FIND_WATCH_END  0x31u  /* watch -> phone */
#define WATCH_L2_NOTIFY_FIND_PHONE      0x32u  /* watch -> phone */
#define WATCH_L2_NOTIFY_FIND_PHONE_END  0x33u  /* phone -> watch */

/* 0x04 camera state / photo keys. */
#define WATCH_L2_NOTIFY_CAMERA_STATE    0x40u  /* phone -> watch */
#define WATCH_L2_NOTIFY_PHOTO           0x41u  /* watch -> phone */

/* 0x04 battery query / report keys. */
#define WATCH_L2_NOTIFY_BATTERY_REQ     0x50u  /* phone -> watch */
#define WATCH_L2_NOTIFY_BATTERY         0x51u  /* watch -> phone */

#define WATCH_L2_NOTIFY_ACTION_STOP     0x00u
#define WATCH_L2_NOTIFY_ACTION_START    0x01u

#define WATCH_L2_MUSIC_STATE_STOPPED    0x00u
#define WATCH_L2_MUSIC_STATE_PLAYING    0x01u
#define WATCH_L2_MUSIC_STATE_PAUSED     0x02u

#define WATCH_L2_MUSIC_CTRL_PLAY        0x00u
#define WATCH_L2_MUSIC_CTRL_PAUSE       0x01u
#define WATCH_L2_MUSIC_CTRL_TOGGLE      0x02u
#define WATCH_L2_MUSIC_CTRL_NEXT        0x03u
#define WATCH_L2_MUSIC_CTRL_PREV        0x04u
#define WATCH_L2_MUSIC_CTRL_VOL_UP      0x05u
#define WATCH_L2_MUSIC_CTRL_VOL_DOWN    0x06u

#define WATCH_L2_NOTIFY_END_USER        0x00u
#define WATCH_L2_NOTIFY_END_TIMEOUT     0x01u

#define WATCH_L2_CAMERA_STATE_OFF       0x00u
#define WATCH_L2_CAMERA_STATE_ON        0x01u

#define WATCH_L2_BATTERY_NOT_CHARGING   0x00u
#define WATCH_L2_BATTERY_CHARGING       0x01u
#define WATCH_L2_BATTERY_FULL           0x02u

void watch_l2_notify_register(void);

/* Watch -> phone actions the firmware initiates. */
bool watch_l2_notify_music_control(uint8_t action);
bool watch_l2_notify_request_music_state(void);
bool watch_l2_notify_find_phone(uint8_t action);
bool watch_l2_notify_find_watch_stop(void);
bool watch_l2_notify_photo(void);
bool watch_l2_notify_battery_report(void);

/* Phone -> watch state received through 0x04. */
bool watch_l2_notify_get_music_state(uint8_t *state, uint8_t *volume,
                                     char *title, size_t title_size,
                                     char *artist, size_t artist_size);
bool watch_l2_notify_camera_active(void);
bool watch_l2_notify_find_watch_active(void);
bool watch_l2_notify_find_phone_active(void);

#ifdef __cplusplus
}
#endif

#endif /* _WATCH_L2_CMD_NOTIFY_H_ */
