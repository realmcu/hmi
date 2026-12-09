#include <stddef.h>
#include <string.h>

#include "os_msg.h"

#include "app_event.h"

typedef struct
{
    app_event_id_t id;
    uint16_t len;
    uint8_t payload[APP_EVENT_MAX_PAYLOAD];
} app_event_msg_t;

typedef struct
{
    app_event_id_t id;
    app_event_cb_t cb;
    void *user;
} app_event_sub_t;

static void *s_queue;
static app_event_sub_t s_subs[APP_EVENT_MAX_SUBS];
static unsigned int s_sub_count;

bool app_event_bus_init(void)
{
    return os_msg_queue_create(&s_queue, APP_EVENT_MAX_SUBS, sizeof(app_event_msg_t));
}

bool app_event_subscribe(app_event_id_t id, app_event_cb_t cb, void *user)
{
    if ((cb == NULL) || (s_sub_count >= APP_EVENT_MAX_SUBS))
    {
        return false;
    }

    s_subs[s_sub_count].id   = id;
    s_subs[s_sub_count].cb   = cb;
    s_subs[s_sub_count].user = user;
    s_sub_count++;

    return true;
}

bool app_event_publish(app_event_id_t id, const void *payload, uint16_t len)
{
    app_event_msg_t msg;

    if (len > APP_EVENT_MAX_PAYLOAD)
    {
        return false;
    }

    msg.id  = id;
    msg.len = len;
    if ((len != 0) && (payload != NULL))
    {
        memcpy(msg.payload, payload, len);
    }

    return os_msg_send(s_queue, &msg, 0);
}

static void app_event_dispatch(const app_event_msg_t *msg)
{
    for (unsigned int i = 0; i < s_sub_count; i++)
    {
        if (s_subs[i].id == msg->id)
        {
            s_subs[i].cb(msg->id, msg->payload, msg->len, s_subs[i].user);
        }
    }
}

void app_event_dispatch_forever(void)
{
    app_event_msg_t msg;

    for (;;)
    {
        if (os_msg_recv(s_queue, &msg, 0xFFFFFFFFu))
        {
            app_event_dispatch(&msg);
        }
    }
}
