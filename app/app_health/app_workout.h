#ifndef __APP_WORKOUT_H__
#define __APP_WORKOUT_H__

/*
 * Workout session shared by the watch UI (workout/... sysval) and the phone
 * (L2 0x11 keys 0x60..0x6A). The firmware never starts a session by itself:
 * commands from either side are applied in arrival order.
 */

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    APP_WORKOUT_IDLE = 0,
    APP_WORKOUT_COUNTDOWN, /* reserved by the UI, not yet a session */
    APP_WORKOUT_ACTIVE,
    APP_WORKOUT_PAUSED,
    APP_WORKOUT_FINISHED,  /* results stay readable until the next one */
} app_workout_state_t;

/* Values are the HoneyProtocol mode numbers. */
typedef enum
{
    APP_WORKOUT_MODE_NONE    = 0,
    APP_WORKOUT_MODE_RUNNING = 1,
    APP_WORKOUT_MODE_WALKING = 2,
    APP_WORKOUT_MODE_CYCLING = 3,
} app_workout_mode_t;

/* Values are the "ended by" byte of 0x11 key 0x64. */
typedef enum
{
    APP_WORKOUT_BY_PHONE = 0,
    APP_WORKOUT_BY_WATCH = 1,
} app_workout_origin_t;

typedef enum
{
    APP_WORKOUT_OK = 0,
    APP_WORKOUT_BUSY,         /* another session holds the engine */
    APP_WORKOUT_INVALID,      /* not allowed in the current state */
    APP_WORKOUT_NOT_READY,    /* not bound or clock not set */
    APP_WORKOUT_SENSOR_FAULT,
    APP_WORKOUT_SUSPENDED,    /* low battery */
} app_workout_result_t;

/* EVT_WORKOUT_UPDATED payload bits. */
#define APP_WORKOUT_CHANGE_STATE      0x01u /* state or mode */
#define APP_WORKOUT_CHANGE_METRICS    0x02u /* 1 Hz while in a session */
#define APP_WORKOUT_CHANGE_CANDIDATE  0x04u
#define APP_WORKOUT_CHANGE_SETTINGS   0x08u
#define APP_WORKOUT_CHANGE_WATCH_START 0x10u /* the watch started a session */

#define APP_WORKOUT_HR_NONE 0xFFu

typedef struct
{
    uint8_t  state;          /* app_workout_state_t */
    uint8_t  mode;           /* app_workout_mode_t */
    bool     motion_valid;   /* steps, distance and calories have a source */
    uint8_t  hr_now;         /* APP_WORKOUT_HR_NONE when there is no reading */
    uint8_t  hr_avg;         /* 0 when there is no sample */
    uint8_t  hr_min;
    uint8_t  hr_max;
    uint32_t start_ts;       /* wall clock seconds */
    uint32_t active_s;       /* without countdown and pauses */
    uint32_t paused_s;
    uint32_t steps;
    uint32_t distance_m;
    uint32_t calories_dkcal; /* 0.1 kcal */
} app_workout_snapshot_t;

/* Stored summary, 18 bytes so it travels in EVT_HEALTH_DATA_RSP. All-ones in
 * steps, distance or calories means "no source"; hr_avg 0 means none. */
typedef struct
{
    uint32_t start_ts;       /* also the protocol sport_id */
    uint16_t total_s;        /* end = start_ts + total_s */
    uint16_t active_s;
    uint8_t  mode;
    uint8_t  hr_avg;
    uint8_t  steps[3];       /* little endian */
    uint8_t  distance_m[3];  /* little endian */
    uint16_t calories_dkcal;
} __attribute__((packed)) app_workout_record_t;

_Static_assert(sizeof(app_workout_record_t) == 18,
               "app_workout_record_t is stored on flash");

/** Payload of EVT_WORKOUT_ENDED and EVT_WORKOUT_SAVED. */
typedef struct
{
    uint8_t origin; /* app_workout_origin_t that ended the session */
    uint8_t saved;  /* EVT_WORKOUT_SAVED only: 1 = stored */
    app_workout_record_t record;
} __attribute__((packed)) app_workout_end_t;

#define APP_WORKOUT_MISSING_U24 0xFFFFFFu
#define APP_WORKOUT_MISSING_U16 0xFFFFu

void app_workout_get(app_workout_snapshot_t *out);

/** Mode the next countdown or start from the watch uses. */
app_workout_result_t app_workout_set_mode(app_workout_mode_t mode);
app_workout_mode_t app_workout_get_selected_mode(void);

app_workout_result_t app_workout_countdown(void);
/** Start a session; also leaves the countdown. */
app_workout_result_t app_workout_start(app_workout_mode_t mode,
                                       app_workout_origin_t origin);
app_workout_result_t app_workout_pause(void);
app_workout_result_t app_workout_resume(void);
app_workout_result_t app_workout_finish(app_workout_origin_t origin);
/** Cancel a countdown or dismiss finished results. */
app_workout_result_t app_workout_reset(void);

bool app_workout_auto_pause_enabled(void);
bool app_workout_auto_detect_enabled(void);
bool app_workout_set_auto_pause(bool enabled);
bool app_workout_set_auto_detect(bool enabled);

/** Activity detected while no session runs; NONE when there is none. */
app_workout_mode_t app_workout_candidate(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_WORKOUT_H__ */
