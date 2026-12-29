#ifndef GUI_PORT_SYSVAL_WORKOUT_H
#define GUI_PORT_SYSVAL_WORKOUT_H

#include "app_workout.h"
#include "gui_sysval_keys.h"

/* Fallbacks so this builds against a HoneyGUI that predates these keys. */
#ifndef GUI_SYSVAL_KEY_WORKOUT_AUTO_PAUSE_ENABLED
#define GUI_SYSVAL_KEY_WORKOUT_AUTO_PAUSE_ENABLED "workout/auto_pause/enabled"
#endif
#ifndef GUI_SYSVAL_KEY_WORKOUT_AUTO_DETECT_ENABLED
#define GUI_SYSVAL_KEY_WORKOUT_AUTO_DETECT_ENABLED "workout/auto_detect/enabled"
#endif
#ifndef GUI_SYSVAL_KEY_WORKOUT_AUTO_DETECT_MODE
#define GUI_SYSVAL_KEY_WORKOUT_AUTO_DETECT_MODE "workout/auto_detect/mode"
#endif

/** workout/state token of an app_workout_state_t. */
const char *gui_port_sysval_workout_state_name(uint8_t state);

/** workout/mode token of an app_workout_mode_t; "none" for no mode. */
const char *gui_port_sysval_workout_mode_name(uint8_t mode);

#endif
