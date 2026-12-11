/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation.
 *
 * SPDX-License-Identifier: LicenseRef-Realtek-5-Clause
 */

/* Keeps the cross-frame glyph cache on the six labels the dashboard's second
 * view draws as vector text: without it every frame re-rasterizes their TTF
 * outlines (measured ~11 ms of a ~40 ms frame).  The labels are rebuilt with
 * the view, so the enable is re-applied by a 200 ms timer -- on a private child
 * object, because gui_obj_create_timer() overwrites the timer of the object it
 * is given and the root's slot belongs to the Designer's app tick. */

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "app_font_cache.h"

#include "gui_obj.h"
#include "gui_text.h"
#include "gui_components_init.h"        /* GUI_APP_INIT_EXPORT() */
#include "trace.h"                      /* DBG_DIRECT() */

#define FONT_CACHE_TICK_MS      200U
#define FONT_CACHE_LOG          1       /* one line per label, per view entry */

static const char *const s_targets[] =
{
    "text_speed",
    "text_speed_unit",
    "text_odo",
    "text_power",
    "text_power_unit",
    "text_battery",
};

#define FONT_CACHE_TARGETS      (sizeof(s_targets) / sizeof(s_targets[0]))

static uint32_t s_enabled_mask;         /* bit i: s_targets[i] is cached */

static int font_cache_target_index(const char *name)
{
    for (uint32_t i = 0; i < FONT_CACHE_TARGETS; i++)
    {
        if (strcmp(name, s_targets[i]) == 0)
        {
            return (int)i;
        }
    }
    return -1;
}

static void font_cache_walk(gui_obj_t *obj)
{
    gui_node_list_t *node = NULL;

    gui_list_for_each(node, &obj->child_list)
    {
        gui_obj_t *child = gui_list_entry(node, gui_obj_t, brother_list);
        int        index;

        if (child == NULL)
        {
            continue;
        }

        index = (child->name != NULL) ? font_cache_target_index(child->name) : -1;
        if (index >= 0)
        {
            gui_text_t *text = (gui_text_t *)child;

            /* set_cache() forces a rebuild, so only flip it on when it is off. */
            if (!text->font_cache_enable)
            {
                gui_text_set_cache(text, true);
                s_enabled_mask |= (1UL << (uint32_t)index);
#if FONT_CACHE_LOG
                DBG_DIRECT("[FONTCACHE] %s cached", child->name);
#endif
            }
        }

        font_cache_walk(child);
    }
}

static void font_cache_apply(void)
{
    gui_obj_t *root = gui_obj_get_root();

    if (root != NULL)
    {
        font_cache_walk(root);
    }
}

static void font_cache_tick_cb(void *p)
{
    GUI_UNUSED(p);
    font_cache_apply();
}

static int app_font_cache_init(void)
{
    gui_obj_t *root = gui_obj_get_root();
    gui_obj_t *holder;

    if (root == NULL)
    {
        return 0;
    }

    font_cache_apply();

    holder = gui_obj_create(root, "font_cache_tick", 0, 0, 1, 1);
    if (holder == NULL)
    {
        return 0;
    }
    gui_obj_hidden(holder, true);
    gui_obj_create_timer(holder, FONT_CACHE_TICK_MS, true, font_cache_tick_cb);
    gui_obj_start_timer(holder);
    return 0;
}

/* After the Designer entry (7) created the root and the views, and the debug
 * overlay (8). */
GUI_APP_INIT_EXPORT(app_font_cache_init, "9");

uint32_t app_font_cache_state(void)
{
    return s_enabled_mask;
}
