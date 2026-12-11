/*
 * app_phone.c
 *
 * Thin call-state facade over the HFP layer. The facade stays buildable when
 * the app_bluetooth module (which owns HFP) is removed: every entry point
 * then reports "unavailable" instead of failing to link.
 */

#include "app_phone.h"

#include <string.h>
#include "app_event.h"
#include "app_event_defs.h"

#if __has_include("app_hfp.h")
#include "app_hfp.h"
#define PHONE_HAVE_HFP 1
#else
#define PHONE_HAVE_HFP 0
#endif

static app_phone_state_t s_state = APP_PHONE_STATE_DISCONNECTED;

#if PHONE_HAVE_HFP

static app_phone_state_t from_bt_phone(app_bt_phone_state_t state)
{
    switch (state)
    {
    case APP_BT_PHONE_IDLE: return APP_PHONE_STATE_IDLE;
    case APP_BT_PHONE_INCOMING: return APP_PHONE_STATE_INCOMING;
    case APP_BT_PHONE_DIALING: return APP_PHONE_STATE_OUTGOING;
    case APP_BT_PHONE_ACTIVE: return APP_PHONE_STATE_ACTIVE;
    default: return APP_PHONE_STATE_DISCONNECTED;
    }
}

#endif

static void on_phone_state(app_event_id_t id, const void *payload, size_t len, void *user)
{
    (void)id;
    (void)user;
    if (payload == NULL || len != sizeof(uint8_t))
    {
        return;
    }

    switch (*(const uint8_t *)payload)
    {
    case EVT_PHONE_STATE_IDLE:
        s_state = APP_PHONE_STATE_IDLE;
        break;
    case EVT_PHONE_STATE_INCOMING:
        s_state = APP_PHONE_STATE_INCOMING;
        break;
    case EVT_PHONE_STATE_DIALING:
        s_state = APP_PHONE_STATE_OUTGOING;
        break;
    case EVT_PHONE_STATE_ACTIVE:
        s_state = APP_PHONE_STATE_ACTIVE;
        break;
    default:
        s_state = APP_PHONE_STATE_DISCONNECTED;
        break;
    }
}

static int phone_init(void)
{
#if PHONE_HAVE_HFP
    s_state = from_bt_phone(app_bt_phone_get_state());
#endif
    int rc = app_event_subscribe(EVT_PHONE_STATE_CHANGED, on_phone_state, NULL);
    return rc < 0 ? rc : 0;
}

app_phone_state_t app_phone_state(void)
{
    return s_state;
}

#if PHONE_HAVE_HFP

int app_phone_dial(const char *number)
{
    return app_bt_phone_dial(number) ? 0 : -1;
}

int app_phone_answer(void)
{
    return app_bt_phone_answer() ? 0 : -1;
}

int app_phone_hangup(void)
{
    return app_bt_phone_hangup() ? 0 : -1;
}

int app_phone_set_muted(bool muted)
{
    return app_bt_phone_set_muted(muted) ? 0 : -1;
}

int app_phone_set_watch_audio(bool on_watch)
{
    return app_bt_phone_set_watch_audio(on_watch) ? 0 : -1;
}

void app_phone_peer_number(char *out, size_t size)
{
    app_bt_phone_get_number(out, size);
}

bool app_phone_get_muted(void)
{
    return app_bt_phone_get_muted();
}

bool app_phone_get_watch_audio(void)
{
    return app_bt_phone_get_watch_audio();
}

#else /* !PHONE_HAVE_HFP */

int app_phone_dial(const char *number) { (void)number; return -1; }
int app_phone_answer(void) { return -1; }
int app_phone_hangup(void) { return -1; }
int app_phone_set_muted(bool muted) { (void)muted; return -1; }
int app_phone_set_watch_audio(bool on_watch) { (void)on_watch; return -1; }
void app_phone_peer_number(char *out, size_t size)
{
    if (out != NULL && size != 0u)
    {
        out[0] = '\0';
    }
}
bool app_phone_get_muted(void) { return false; }
bool app_phone_get_watch_audio(void) { return false; }

#endif /* PHONE_HAVE_HFP */

const app_module_t app_phone_module =
{
    .name = "phone",
    .init = phone_init,
};
