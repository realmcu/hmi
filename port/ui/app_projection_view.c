/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: LicenseRef-Realtek-5-Clause
 */

/* Reports which area the projection layer should encode for, follows the
 * carplay <-> full-screen toggle and leaves the full-screen view when the
 * session ends.  The area follows a 200 ms poll of the current view (on a
 * private child object: the root's timer slot belongs to the Designer's app
 * tick): modules/honeygui is upstream, and HoneyGUI exposes no view-switch
 * event the application could hook. */

#include <string.h>

#include "app_projection_view.h"

#include "gui_api.h"
#include "gui_obj.h"
#include "gui_view.h"
#include "gui_components_init.h"       /* GUI_APP_INIT_EXPORT() */
#include "navi_projection_service.h"

#define PROJ_FS_VIEW_NAME      "full_screen"
#define PROJ_WIN_VIEW_NAME     "carplay_view"

#define PROJ_AREA_TICK_MS      200U

/* navi_projection_set_area() is a no-op when the value does not change. */
static void proj_publish_area(const char *view_name)
{
    if (view_name != NULL && strcmp(view_name, PROJ_FS_VIEW_NAME) == 0)
    {
        navi_projection_set_area(NAVI_PROJECTION_FULLSCREEN_W,
                                 NAVI_PROJECTION_FULLSCREEN_H);
    }
    else
    {
        navi_projection_set_area(NAVI_PROJECTION_WINDOW_W,
                                 NAVI_PROJECTION_WINDOW_H);
    }
}

static void proj_area_tick_cb(void *p)
{
    gui_view_t *current = gui_view_get_current();

    GUI_UNUSED(p);

    if (current != NULL)
    {
        proj_publish_area(GUI_BASE(current)->name);
    }
}

void app_projection_view_toggle(void)
{
    gui_view_t *current = gui_view_get_current();
    const char *name;

    if (current == NULL)
    {
        return;
    }
    name = GUI_BASE(current)->name;
    if (name == NULL)
    {
        return;
    }

    if (strcmp(name, PROJ_FS_VIEW_NAME) == 0)
    {
        /* Publish the target area first: the phone polls 0x0B while casting and
         * the tick would only catch up 200 ms later. */
        navi_projection_set_area(NAVI_PROJECTION_WINDOW_W,
                                 NAVI_PROJECTION_WINDOW_H);
        gui_view_switch_direct(current, PROJ_WIN_VIEW_NAME,
                               SWITCH_OUT_NONE_ANIMATION, SWITCH_IN_NONE_ANIMATION);
        return;
    }

    /* Only the carplay view hosts the windowed projection, and only once frames
     * are actually flowing (an open session has nothing to show full screen). */
    if (strcmp(name, PROJ_WIN_VIEW_NAME) != 0 || !navi_projection_stream_live())
    {
        return;
    }

    navi_projection_set_area(NAVI_PROJECTION_FULLSCREEN_W,
                             NAVI_PROJECTION_FULLSCREEN_H);
    gui_view_switch_direct(current, PROJ_FS_VIEW_NAME,
                           SWITCH_OUT_NONE_ANIMATION, SWITCH_IN_NONE_ANIMATION);
}

void app_projection_view_on_session_reset(void)
{
    gui_view_t *current = gui_view_get_current();

    if (current == NULL || GUI_BASE(current)->name == NULL ||
        strcmp(GUI_BASE(current)->name, PROJ_FS_VIEW_NAME) != 0)
    {
        return;
    }

    navi_projection_set_area(NAVI_PROJECTION_WINDOW_W, NAVI_PROJECTION_WINDOW_H);
    gui_view_switch_direct(current, PROJ_WIN_VIEW_NAME,
                           SWITCH_OUT_NONE_ANIMATION, SWITCH_IN_NONE_ANIMATION);
}

static int app_projection_area_init(void)
{
    gui_obj_t *root = gui_obj_get_root();
    gui_obj_t *holder;

    if (root == NULL)
    {
        return 0;
    }

    holder = gui_obj_create(root, "proj_area_tick", 0, 0, 1, 1);
    if (holder == NULL)
    {
        return 0;
    }
    gui_obj_hidden(holder, true);
    gui_obj_create_timer(holder, PROJ_AREA_TICK_MS, true, proj_area_tick_cb);
    gui_obj_start_timer(holder);
    return 0;
}

/* After the Designer entry (7) created the root and the first view, and the
 * debug overlay (8). */
GUI_APP_INIT_EXPORT(app_projection_area_init, "9");
