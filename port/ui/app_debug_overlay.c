/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * FPS / CPU usage / widget count / RAM debug badge over the dashboard.
 *
 * Same idea as the watch demo (example/application/screen_410_502/
 * app_main_watch.c: fps_create()), ported to the 1024x600 dashboard: a
 * translucent rounded rect at the top centre of the screen, refreshed by a
 * widget timer that reads the HoneyGUI statistics.
 *
 * It deliberately lives outside ui_design/, so the HoneyGUI Designer export
 * (which rewrites everything under ui_design/src plus the HML file) can never
 * overwrite it. dashboard/port/ui/CMakeLists.txt globs *.c, so the file is
 * compiled as soon as it exists -- no generated file is touched.
 *
 * Ordering: the badge must be the last child of the GUI root, otherwise the
 * view created by the designer's app_init() is drawn after it and hides it
 * (gui_fb.c draws root children in list order, last = top). A plain
 * GUI_INIT_APP_EXPORT would race with the designer entry, because entries of
 * one level run in link order. Level "8" is the section after
 * ".honeygui$init7" (GUI_INIT_APP_EXPORT); the linker script collects
 * .honeygui$init* with SORT_BY_NAME, so level 8 runs after every app init and
 * still before the .honeygui$initZ end marker.
 */

/*============================================================================*
 *                        Header Files
 *============================================================================*/
#include <stdio.h>
#include <string.h>
#include "gui_api.h"                 /* gui_api_os.h: gui_mem_used(), gui_log() */
#include "gui_api_color.h"           /* gui_rgb() */
#include "gui_obj.h"
#include "gui_rect.h"
#include "gui_text.h"
#include "gui_fb.h"                  /* gui_fb_fps() */
#include "gui_components_init.h"     /* GUI_APP_INIT_EXPORT() */
#include "app_debug_overlay.h"
#include "trace.h"
#include <zephyr/kernel.h>

#if defined(CONFIG_DASHBOARD_DEBUG_OVERLAY)

/*============================================================================*
 *                            Macros
 *============================================================================*/
/* Geometry of the badge, in pixels.
 *
 * Two lines keep it inside the band above the dashboard's own top-centre
 * information (text_loc_temp starts at y=40 in win_common), so nothing of the
 * design is hidden. The watch demo used four 24 px lines because its screen was
 * only 410 px wide; here the same values fit in two 16 px lines. The badge is
 * widened to 300 px so CPU:% fits on the first line.
 *
 * To get the demo's one-value-per-line look instead, set OVERLAY_LINE_COUNT to
 * 4 and split the snprintf() calls in overlay_update_cb() the same way
 * app_main_watch.c does. */
#define OVERLAY_WIDTH       300
#define OVERLAY_TOP         0
#define OVERLAY_RADIUS      10
#define OVERLAY_FONT_SIZE   16
#define OVERLAY_LINE_HEIGHT 18
#define OVERLAY_LINE_COUNT  2
#define OVERLAY_PAD_X       10
#define OVERLAY_PAD_Y       2
#define OVERLAY_HEIGHT      (OVERLAY_LINE_HEIGHT * OVERLAY_LINE_COUNT + OVERLAY_PAD_Y * 2)

/* Longest text one line can hold, including the terminating NUL. */
#define OVERLAY_LINE_MAX    32

/* Background: grey, dimmed by the widget opacity below.
 *
 * Two traps here:
 *  - A dark/black fill blends into the dashboard, whose views are drawn on a
 *    black background (gui_view_set_bg_color(view, gui_rgb(0, 0, 0))), and the
 *    badge then looks like it has no background at all.
 *  - The alpha inside gui_color_t is discarded by the A8 mask path
 *    (gui_geometry_image.c builds fg_color_set as 0xFF000000 | RGB), so a
 *    translucent colour has to be expressed with gui_rect_set_opacity(), which
 *    does reach the blitter for both the A8 and the ARGB payload. */
#define OVERLAY_BG_COLOR    gui_rgb(128, 128, 128)
#define OVERLAY_BG_OPACITY  150

/* Bitmap font already packed in the dashboard romfs: FONT_SRC_FILESYS resolves
 * it through the VFS mounted by the designer entry. The size passed to
 * gui_text_set() must match the number in the file name. */
#define OVERLAY_FONT_BIN    "/HarmonyOS_Sans_Bold_size16_bits4_bitmap.bin"

/* Text refresh period in ms. The watch demo used 10 ms; that is too aggressive
 * here because gui_mem_used()/gui_low_mem_used() walk the TLSF pools (the lower
 * pool is 6 MB) and every update repaints the badge. */
#define OVERLAY_UPDATE_MS   500

/* The RAM line is refreshed once every OVERLAY_MEM_DIV ticks, so the heap walk
 * costs nothing on three of four timer hits. */
#define OVERLAY_MEM_DIV     4

/*============================================================================*
 *                            Variables
 *============================================================================*/
typedef struct
{
    const char *name;
    gui_text_t *text;
    char        buffer[OVERLAY_LINE_MAX];
} overlay_line_t;

static gui_rounded_rect_t *s_overlay;
static bool s_overlay_created;

/* gui_text keeps the pointer, it does not copy the string: these buffers live
 * for as long as the widget exists. */
static overlay_line_t s_lines[OVERLAY_LINE_COUNT] =
{
    { "debug_overlay_fps", NULL, {0} },
    { "debug_overlay_ram", NULL, {0} },
};

/*============================================================================*
 *                           Private Functions
 *============================================================================*/
static void overlay_set_line(overlay_line_t *line, const char *text)
{
    size_t len = strlen(text);

    if (line->text == NULL)
    {
        return;
    }
    if (len > OVERLAY_LINE_MAX - 1u)
    {
        len = OVERLAY_LINE_MAX - 1u;
    }
    memcpy(line->buffer, text, len);
    line->buffer[len] = '\0';
    gui_text_content_set(line->text, line->buffer, (uint16_t)len);
}

/* CPU usage since the previous call, in percent. */
static unsigned int overlay_cpu_usage(void)
{
    static uint64_t prev_busy;
    static uint64_t prev_exec;
    k_thread_runtime_stats_t stats;

    if (k_thread_runtime_stats_all_get(&stats) != 0 ||
        stats.execution_cycles < prev_exec)
    {
        return 0u;
    }

    uint64_t busy = stats.total_cycles - prev_busy;
    uint64_t exec = stats.execution_cycles - prev_exec;

    prev_busy = stats.total_cycles;
    prev_exec = stats.execution_cycles;

    if (exec == 0u || busy > exec)
    {
        return 0u;
    }
    return (unsigned int)((busy * 100u) / exec);
}

/*============================================================================*
 *  Per-thread CPU and stack usage, printed every OVERLAY_REPORT_MS
 *============================================================================*/
#define OVERLAY_REPORT_MS   5000u
#define OVERLAY_THREAD_MAX  32u

typedef struct
{
    const struct k_thread *thread;
    uint64_t cycles;
    bool seen;
} overlay_thread_prev_t;

typedef struct
{
    const char *name;
    uint32_t cpu_pct;
    uint32_t stack_used;
    uint32_t stack_size;
    uint32_t stack_pct;
} overlay_thread_info_t;

typedef struct
{
    uint64_t window_cycles;
    uint32_t count;
    overlay_thread_info_t thread[OVERLAY_THREAD_MAX];
} overlay_thread_report_t;

static overlay_thread_prev_t s_thread_prev[OVERLAY_THREAD_MAX];
static overlay_thread_report_t s_thread_report;
static uint64_t s_thread_all_prev;
static bool s_thread_all_valid;

static void overlay_thread_usage_cb(const struct k_thread *thread, void *user_data)
{
    overlay_thread_report_t *report = user_data;
    k_thread_runtime_stats_t stats;
    uint32_t slot = OVERLAY_THREAD_MAX;

    if (k_thread_runtime_stats_get((k_tid_t)thread, &stats) != 0)
    {
        return;
    }

    for (uint32_t i = 0; i < OVERLAY_THREAD_MAX; i++)
    {
        if (s_thread_prev[i].thread == thread)
        {
            slot = i;
            break;
        }
    }

    if (slot == OVERLAY_THREAD_MAX)
    {
        /* New thread: start its window here. */
        for (uint32_t i = 0; i < OVERLAY_THREAD_MAX; i++)
        {
            if (s_thread_prev[i].thread == NULL)
            {
                s_thread_prev[i].thread = thread;
                s_thread_prev[i].cycles = stats.execution_cycles;
                s_thread_prev[i].seen = true;
                return;
            }
        }
        return;                    /* table full: thread not reported */
    }

    s_thread_prev[slot].seen = true;

    if (stats.execution_cycles < s_thread_prev[slot].cycles)
    {
        /* Counter reset: start a new window. */
        s_thread_prev[slot].cycles = stats.execution_cycles;
        return;
    }

    uint64_t delta = stats.execution_cycles - s_thread_prev[slot].cycles;
    s_thread_prev[slot].cycles = stats.execution_cycles;

    if ((report->count < OVERLAY_THREAD_MAX) && (report->window_cycles != 0u))
    {
        overlay_thread_info_t *info = &report->thread[report->count];
        const char *name = k_thread_name_get((k_tid_t)thread);
        size_t unused = 0u;
        size_t size = thread->stack_info.size;

        info->name = (name != NULL) ? name : "?";
        info->cpu_pct = (uint32_t)((delta * 100u) / report->window_cycles);

        info->stack_size = (uint32_t)size;
        info->stack_used = (uint32_t)size;
        if (k_thread_stack_space_get(thread, &unused) == 0 && unused <= size)
        {
            info->stack_used = (uint32_t)(size - unused);
        }
        info->stack_pct = (size != 0u)
                          ? (uint32_t)((info->stack_used * 100u) / size) : 0u;
        report->count++;
    }
}

/* Drop slots whose thread no longer exists. */
static void overlay_thread_prune(void)
{
    for (uint32_t i = 0; i < OVERLAY_THREAD_MAX; i++)
    {
        if ((s_thread_prev[i].thread != NULL) && !s_thread_prev[i].seen)
        {
            s_thread_prev[i].thread = NULL;
            s_thread_prev[i].cycles = 0u;
        }
    }
}

static void overlay_thread_usage_report(void)
{
    k_thread_runtime_stats_t all;

    if (k_thread_runtime_stats_all_get(&all) != 0)
    {
        return;
    }

    s_thread_report.count = 0;

    if (!s_thread_all_valid)
    {
        /* Seed baselines. */
        s_thread_all_valid = true;
        s_thread_all_prev = all.execution_cycles;
        s_thread_report.window_cycles = 0u;
        k_thread_foreach_unlocked(overlay_thread_usage_cb, &s_thread_report);
        overlay_thread_prune();
        return;
    }

    s_thread_report.window_cycles = all.execution_cycles - s_thread_all_prev;
    s_thread_all_prev = all.execution_cycles;

    if (s_thread_report.window_cycles == 0u)
    {
        return;
    }

    for (uint32_t i = 0; i < OVERLAY_THREAD_MAX; i++)
    {
        s_thread_prev[i].seen = false;
    }
    k_thread_foreach_unlocked(overlay_thread_usage_cb, &s_thread_report);
    overlay_thread_prune();

    APP_PRINT_INFO1("[cpu] ============ per-thread usage, last %u ms ============",
                    (uint32_t)(s_thread_report.window_cycles * 1000u /
                               CONFIG_SYS_CLOCK_HW_CYCLES_PER_SEC));

    for (uint32_t i = 0; i < s_thread_report.count; i++)
    {
        const overlay_thread_info_t *info = &s_thread_report.thread[i];

        APP_PRINT_INFO5("[cpu] %s: %u%% cpu, stack %u/%u (%u%%)",
                        TRACE_STRING((char *)info->name),
                        (unsigned int)info->cpu_pct,
                        (unsigned int)info->stack_used,
                        (unsigned int)info->stack_size,
                        (unsigned int)info->stack_pct);
    }
}

static void overlay_update_cb(void *p)
{
    static uint8_t tick;
    static uint8_t report_tick;
    char buf[OVERLAY_LINE_MAX];

    GUI_UNUSED(p);

    snprintf(buf, sizeof(buf), "FPS:%d  CPU:%u%%  WIDGETS:%u",
             (int)gui_fb_fps(), (unsigned)overlay_cpu_usage(),
             (unsigned)gui_get_obj_count());
    overlay_set_line(&s_lines[0], buf);

    if (++report_tick >= (OVERLAY_REPORT_MS / OVERLAY_UPDATE_MS))
    {
        report_tick = 0;
        overlay_thread_usage_report();
    }

    if ((tick++ % OVERLAY_MEM_DIV) == 0u)
    {
        snprintf(buf, sizeof(buf), "RAM:%uKB  lowRAM:%uKB",
                 (unsigned)(gui_mem_used() / 1024u),
                 (unsigned)(gui_low_mem_used() / 1024u));
        overlay_set_line(&s_lines[1], buf);
    }
}

/*============================================================================*
 *                           Public Functions
 *============================================================================*/
void app_debug_overlay_show(void)
{
    static const char *const placeholder[OVERLAY_LINE_COUNT] =
    {
        "FPS:--  CPU:--%  WIDGETS:--",
        "RAM:--KB  lowRAM:--KB",
    };
    gui_obj_t *root;
    int x;

    if (s_overlay_created)
    {
        return;
    }
    s_overlay_created = true;

    root = gui_obj_get_root();
    if (root == NULL)
    {
        return;
    }

    x = (int)(gui_get_screen_width() / 2u) - OVERLAY_WIDTH / 2;
    s_overlay = gui_rect_create(root, "debug_overlay_rect", x, OVERLAY_TOP,
                                OVERLAY_WIDTH, OVERLAY_HEIGHT, OVERLAY_RADIUS,
                                OVERLAY_BG_COLOR);
    if (s_overlay == NULL)
    {
        return;
    }
    gui_rect_set_opacity(s_overlay, OVERLAY_BG_OPACITY);

    for (int i = 0; i < OVERLAY_LINE_COUNT; i++)
    {
        gui_text_t *text = gui_text_create(s_overlay, s_lines[i].name,
                                           OVERLAY_PAD_X,
                                           OVERLAY_PAD_Y + i * OVERLAY_LINE_HEIGHT,
                                           OVERLAY_WIDTH - 2 * OVERLAY_PAD_X,
                                           OVERLAY_FONT_SIZE);
        if (text == NULL)
        {
            continue;
        }
        s_lines[i].text = text;

        strncpy(s_lines[i].buffer, placeholder[i], OVERLAY_LINE_MAX - 1u);
        gui_text_set(text, s_lines[i].buffer, GUI_FONT_SRC_BMP, gui_rgb(255, 255, 255),
                     (uint16_t)strlen(s_lines[i].buffer), OVERLAY_FONT_SIZE);
        gui_text_type_set(text, (void *)OVERLAY_FONT_BIN, FONT_SRC_FILESYS);
    }

    /* Timer on the rect: its handler runs from the draw pass, so the badge
     * keeps updating even when no other widget animates. */
    gui_obj_create_timer(GUI_BASE(s_overlay), OVERLAY_UPDATE_MS, true, overlay_update_cb);

    overlay_update_cb(NULL);
    overlay_thread_usage_report();

    gui_log("[debug_overlay] FPS/CPU/RAM badge created at (%d, %d), %dx%d\n",
            x, OVERLAY_TOP, OVERLAY_WIDTH, OVERLAY_HEIGHT);
}

static int app_debug_overlay_init(void)
{
    app_debug_overlay_show();
    return 0;
}
GUI_APP_INIT_EXPORT(app_debug_overlay_init, "8");

#endif /* CONFIG_DASHBOARD_DEBUG_OVERLAY */
