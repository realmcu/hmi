/*
 * Bind confirmation sysval adapter.
 *
 * The app publishes system/bind_request ("1" while a confirmation is pending)
 * and the watch UI answers through system/bind_response ("accept"/"reject").
 */

#include "app_event.h"
#include "app_event_defs.h"
#include "gui_components_init.h"
#include "gui_port_sysval_common.h"
#include "gui_sysval.h"
#include "gui_sysval_adapter.h"
#include "watch_l2_cmd_bind.h"

#include <string.h>

#define GUI_SYSVAL_KEY_SYSTEM_BIND_REQUEST  "system/bind_request"
#define GUI_SYSVAL_KEY_SYSTEM_BIND_RESPONSE "system/bind_response"

static void get_bind_request(gui_sysval_request_t *request)
{
    gui_port_sysval_respond_str(request,
                                watch_l2_bind_ui_pending() ? "1" : "");
}

static void set_bind_response(const gui_sysval_value_t *value,
                              gui_sysval_request_t *request)
{
    if (value == NULL || value->type != GUI_SYSVAL_TYPE_STR)
    {
        gui_sysval_respond(request, GUI_SYSVAL_STATUS_INVALID_VALUE, NULL);
        return;
    }

    uint8_t accept;
    if (strcmp(value->data.s, "accept") == 0)
    {
        accept = 1u;
    }
    else if (strcmp(value->data.s, "reject") == 0)
    {
        accept = 0u;
    }
    else
    {
        gui_sysval_respond(request, GUI_SYSVAL_STATUS_INVALID_VALUE, NULL);
        return;
    }

    if (app_event_publish(EVT_BIND_USER_RESPONSE, &accept, sizeof(accept)) != 0)
    {
        gui_port_sysval_respond_error(request);
        return;
    }
    gui_port_sysval_respond_str(request, value->data.s);
}

static gui_sysval_adapter_t bind_request_adapter = {
    .key = GUI_SYSVAL_KEY_SYSTEM_BIND_REQUEST,
    .type = GUI_SYSVAL_TYPE_STR,
    .get_request = get_bind_request,
};

static gui_sysval_adapter_t bind_response_adapter = {
    .key = GUI_SYSVAL_KEY_SYSTEM_BIND_RESPONSE,
    .type = GUI_SYSVAL_TYPE_STR,
    .set_request = set_bind_response,
};

static int gui_port_sysval_bind_init(void)
{
    gui_sysval_adapter_t *const adapters[] = {
        &bind_request_adapter,
        &bind_response_adapter,
    };
    return gui_port_sysval_register_adapters(
        adapters, sizeof(adapters) / sizeof(adapters[0]));
}

GUI_INIT_DEVICE_EXPORT(gui_port_sysval_bind_init);
