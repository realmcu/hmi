#ifndef APP_EVENT_DEFS_H
#define APP_EVENT_DEFS_H

/* Event ids shared between app modules. Projects add their own ids here. */
typedef enum
{
    APP_EVT_NONE = 0,
    APP_EVT_APP_STARTED,    /* published once after all modules started */
} app_event_id_e;

#endif /* APP_EVENT_DEFS_H */
