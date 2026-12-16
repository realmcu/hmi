/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: LicenseRef-Realtek-5-Clause
 */

#include "guidef.h"
#include "gui_port.h"
#include "gui_api.h"
#include "string.h"
#include "platform_utils.h"
#include "section.h"
#include "rtk_display.h"
#include "rtk_display_irq.h"
#include "rtl_lcdc_edpi.h"
#include "board_display.h"
#include "address_map.h"
#include "rtl876x_rcc.h"
#include "rtl876x_gdma.h"
#include "dma_channel.h"
#include <os_sync.h>
#include "os_task.h"
#include "trace.h"

static void *frame_sync_handle, *gui_ready_sem, *lcd_ready_sem, *gui_wait_sem;
static rtk_display_t *display;
static uint8_t *full_fb_a;
static uint8_t *full_fb_b;
static uint8_t *full_fb_c;
static uint8_t  psram_cycle;
static uint32_t full_pixels;
static uint32_t full_bytes;
/* Frame handed from the GUI to frame_sync_thread. */
static uint8_t *pending_frame;

/* 30 fps slot accounting: at most one token is parked in lcd_ready_sem. */
static volatile uint32_t slot_given;
static volatile uint32_t slot_taken;

/* EDPI line interrupt position. */
#define DASHBOARD_LCD_LINE_INT  570u

/* 60.06 Hz / 2 -> 30.03 fps. */
#if defined(CONFIG_DASHBOARD_GUI_FPS_LIMIT)
#define DASHBOARD_FRAME_DIV     2u
#endif

static void frame_sync_thread(void *param)
{
#if defined(CONFIG_DASHBOARD_GUI_FPS_LIMIT)
    bool first = true;   /* first frame: the LCDC is not scanning yet */
#endif

    GUI_UNUSED(param);

    while (1)
    {
        uint8_t *target;

        os_sem_take(gui_ready_sem, RTK_DISPLAY_WAIT_FOREVER);
        target = pending_frame;

#if defined(CONFIG_DASHBOARD_GUI_FPS_LIMIT)
        if (first)
        {
            first = false;
        }
        else
        {
            (void)os_sem_take(lcd_ready_sem, RTK_DISPLAY_WAIT_FOREVER);
            slot_taken++;
        }
#endif

        /* Previous hand-over: read-only poll. With three buffers the switch is
         * a frame old, so this only spins if the GUI ran ahead of the VSYNC. */
        if (!rtk_display_switch_done(display))
        {
            (void)rtk_display_wait_complete(display, RTK_DISPLAY_WAIT_FOREVER);
        }

        if (rtk_display_submit(display, target, full_pixels,
                               RTK_DISPLAY_WAIT_FOREVER, false) != 0)
        {
            gui_log("LCD frame submit failed");
        }

        /* Frame handed to the LCDC: let the GUI stage the next one. */
        os_sem_give(gui_wait_sem);
    }
}

/* NAVI keeps the first 512 KiB of SPIC1. */
#define DASHBOARD_LCD_FB_OFFSET 0x100000U

#if !CONFIG_REALTEK_LCD_DC_DOUBLE
DSP_RAM_BSS_SECTION static uint8_t __attribute__((aligned(4))) __attribute__((
        used)) pfb_buf_a[CONFIG_REALTEK_LCD_MAX_WIDTH *
                                                      CONFIG_REALTEK_LCD_SECTION_HEIGHT *
                                                      CONFIG_REALTEK_LCD_MAX_BYTES_PER_PIXEL];
DSP_RAM_BSS_SECTION static uint8_t __attribute__((aligned(4))) __attribute__((
        used)) pfb_buf_b[CONFIG_REALTEK_LCD_MAX_WIDTH *
                                                      CONFIG_REALTEK_LCD_SECTION_HEIGHT *
                                                      CONFIG_REALTEK_LCD_MAX_BYTES_PER_PIXEL];
#endif

static uint8_t  dma_num = 0xA5;
static bool     dma_ready;
static uint8_t *psram_frame;
static uint32_t psram_pixels;
static uint32_t bytes_per_pixel;

static void dashboard_dma_start(const uint8_t *src, uint8_t *dst, uint32_t bytes)
{
    GDMA_ChannelTypeDef *channel;
    GDMA_InitTypeDef     init;
    bool                 word = ((bytes & 3U) == 0U) &&
                                ((((uint32_t)src | (uint32_t)dst) & 3U) == 0U);

    if (bytes == 0U)
    {
        return;
    }

    if (!dma_ready)
    {
        memcpy(dst, src, bytes);
        psram_pixels += bytes / bytes_per_pixel;
        return;
    }

    RCC_PeriphClockCmd(APBPeriph_GDMA, APBPeriph_GDMA_CLOCK, ENABLE);
    channel = DMA_CH_BASE(dma_num);

    GDMA_StructInit(&init);
    init.GDMA_ChannelNum          = dma_num;
    init.GDMA_BufferSize          = word ? (bytes / 4U) : bytes;
    init.GDMA_DIR                 = GDMA_DIR_MemoryToMemory;
    init.GDMA_SourceInc           = DMA_SourceInc_Inc;
    init.GDMA_DestinationInc      = DMA_DestinationInc_Inc;
    init.GDMA_SourceDataSize      = word ? GDMA_DataSize_Word : GDMA_DataSize_Byte;
    init.GDMA_DestinationDataSize = word ? GDMA_DataSize_Word : GDMA_DataSize_Byte;
    init.GDMA_SourceMsize         = GDMA_Msize_16;
    init.GDMA_DestinationMsize    = GDMA_Msize_16;
    init.GDMA_SourceAddr          = (uint32_t)src;
    init.GDMA_DestinationAddr     = (uint32_t)dst;

    GDMA_ClearINTPendingBit(dma_num, GDMA_INT_Transfer);
    GDMA_Init(channel, &init);
    GDMA_INTConfig(dma_num, GDMA_INT_Transfer, ENABLE);
    GDMA_Cmd(dma_num, ENABLE);

    psram_pixels += bytes / bytes_per_pixel;
}

static void dashboard_dma_wait(void)
{
    if (!dma_ready)
    {
        return;
    }
    while (GDMA_GetTransferINTStatus(dma_num) != SET)
    {
    }
    GDMA_Cmd(dma_num, DISABLE);
    GDMA_ClearINTPendingBit(dma_num, GDMA_INT_Transfer);
}

static struct gui_dispdev dc;

static void port_gui_lcd_update(struct gui_dispdev *dc)
{
    if (dc == NULL || dc->frame_buf == NULL || display == NULL)
    {
        return;
    }

    const uint8_t *src = dc->frame_buf;
    uint32_t y = dc->section_count * dc->fb_height;
    if (y >= dc->screen_height)
    {
        return;
    }
    uint32_t h = dc->screen_height - y;
    if (h > dc->fb_height)
    {
        h = dc->fb_height;
    }

    /* DC_DOUBLE renders inside the PSRAM frame area, DC_RAMLESS in an SRAM section. */
    bool in_psram = (src >= (const uint8_t *)full_fb_a) &&
                    (src < (const uint8_t *)(full_fb_b + full_bytes));
    uint8_t *target = in_psram ? (uint8_t *)src : psram_frame;

    if (target == NULL)
    {
        return;
    }

    if (!in_psram)
    {
        if (psram_pixels != 0U)
        {
            dashboard_dma_wait();
        }
        /* y is a row index: the section starts at y * fb_width * bytes_per_pixel. */
        uint32_t byte_offset = (uint32_t)y * dc->fb_width * bytes_per_pixel;
        uint32_t byte_count = (uint32_t)dc->fb_width * h * bytes_per_pixel;

        dashboard_dma_start(src, target + byte_offset, byte_count);
    }

    if ((y + h) < dc->screen_height)
    {
        return;
    }

    if (!in_psram)
    {
        /* The last section's staging DMA has to land before the hand-over. */
        dashboard_dma_wait();
        psram_pixels = 0;

        /* Hand the frame to the presenter and wait for its submission. */
        pending_frame = target;
        os_sem_give(gui_ready_sem);
        os_sem_take(gui_wait_sem, RTK_DISPLAY_WAIT_FOREVER);

        psram_cycle = (uint8_t)((psram_cycle + 1U) % 3U);
        psram_frame = (psram_cycle == 0U) ? full_fb_a :
                      (psram_cycle == 1U) ? full_fb_b : full_fb_c;
        return;
    }

    /* DC_DOUBLE submits inline; frame_sync_thread is for DC_RAMLESS only. */
    if (rtk_display_submit(display, target, full_pixels,
                           RTK_DISPLAY_WAIT_FOREVER, true) != 0)
    {
        gui_log("LCD frame submit failed");
    }
}

static void gui_dc_lcd_power_on(void)
{
    if (display != NULL)
    {
        (void)rtk_display_power_on(display);
    }
}

static void gui_dc_lcd_power_off(void)
{
    if (display != NULL)
    {
        (void)rtk_display_power_off(display);
    }
}

static bool gui_dc_reserve_psram_frames(uint32_t width, uint32_t height, uint32_t bits)
{
    uint32_t frame_bytes = width * height * (bits / 8U);
#if CONFIG_REALTEK_LCD_DC_DOUBLE
    const uint32_t frames = 2U;
#else
    const uint32_t frames = 3U;
#endif

    if (width == 0 || height == 0 ||
        frame_bytes * frames + DASHBOARD_LCD_FB_OFFSET > CONFIG_REALTEK_LCD_FULL_FB_SIZE)
    {
        gui_log("LCD %ux%u %ubit framebuffer does not fit: %u bytes x%u",
                width, height, bits, frame_bytes, (unsigned)frames);
        return false;
    }

    full_bytes = frame_bytes;
    full_pixels = (uint32_t)width * height;
    full_fb_a = (uint8_t *)(SPIC1_MEM_BASE + DASHBOARD_LCD_FB_OFFSET);
    full_fb_b = full_fb_a + frame_bytes;
    full_fb_c = full_fb_b + frame_bytes;
    psram_cycle = 0;
    return true;
}

#if defined(CONFIG_DASHBOARD_GUI_FPS_LIMIT)
static void port_display_frame_done_cb(rtk_display_irq_src_t src, void *ctx)
{
    GUI_UNUSED(src);
    GUI_UNUSED(ctx);
    EDPI_ClearLineINTPendingBit();
    EDPI_MaskLineINTConfig(DISABLE);
}


static void port_display_edpi_line_cb(rtk_display_irq_src_t src, void *ctx)
{
    static uint8_t phase;      /* only this ISR touches it */
    GUI_UNUSED(src);
    GUI_UNUSED(ctx);
    EDPI_MaskLineINTConfig(ENABLE);
    if (++phase < DASHBOARD_FRAME_DIV)
    {
        return;
    }
    phase = 0;
    if (lcd_ready_sem != NULL && slot_given == slot_taken)
    {
        (void)os_sem_give(lcd_ready_sem);
        slot_given++;
        return;
    }
}
#endif /* CONFIG_DASHBOARD_GUI_FPS_LIMIT */

void gui_port_dc_init(void)
{
    if (display != NULL)
    {
        rtk_display_delete(display);
        display = NULL;
    }

    int ret = board_display_new(&display);
    if (ret == 0)
    {
        ret = rtk_display_init(display);
    }
    if (ret != 0)
    {
        gui_log("LCD display init failed");
        if (display != NULL)
        {
            rtk_display_delete(display);
            display = NULL;
        }
        return;
    }

    /* 30 fps pacing: frame-done re-arms the line interrupt. */
#if defined(CONFIG_DASHBOARD_GUI_FPS_LIMIT)
    (void)rtk_display_irq_cb_register(RTK_DISPLAY_IRQ_SRC_LCDC_FRAME_DONE,
                                      port_display_frame_done_cb, &dc);
    (void)rtk_display_irq_cb_register(RTK_DISPLAY_IRQ_SRC_EDPI_LINE,
                                      port_display_edpi_line_cb, &dc);
    (void)rtk_display_line_interrupt(display, DASHBOARD_LCD_LINE_INT, true);
#endif

    uint32_t width = rtk_display_get_width(display);
    uint32_t height = rtk_display_get_height(display);
    uint32_t bits = rtk_display_get_pixel_bits(display);
    bool     rgb = (rtk_display_get_type(display) == RTK_DISPLAY_TYPE_RGB);

    if (!gui_dc_reserve_psram_frames(width, height, bits))
    {
        rtk_display_delete(display);
        display = NULL;
        return;
    }

    dc.section_count = 0;
    dc.frame_buf = NULL;
    dc.fb_width = width;
    dc.bit_depth = bits;
    dc.screen_width = width;
    dc.screen_height = height;
    dc.lcd_power_off = gui_dc_lcd_power_off;
    dc.lcd_power_on = gui_dc_lcd_power_on;
    dc.reset_lcd_timer = NULL;
    dc.get_lcd_us = NULL;
    dc.lcd_te_wait = NULL;
    dc.lcd_update = port_gui_lcd_update;
    bytes_per_pixel = bits / 8U;

#if CONFIG_REALTEK_LCD_DC_DOUBLE
    dc.type = DC_DOUBLE;
    dc.fb_height = height;
    dc.disp_buf_1 = full_fb_a;
    dc.disp_buf_2 = full_fb_b;

    gui_dc_info_register(&dc);
    gui_log("gui_port_dc DC_DOUBLE %s %ux%u %ubit, fb=%u bytes",
            rgb ? "RGB" : "QSPI", width, height, bits, full_bytes);
#else
    if (width > CONFIG_REALTEK_LCD_MAX_WIDTH ||
        bits / 8U > CONFIG_REALTEK_LCD_MAX_BYTES_PER_PIXEL)
    {
        gui_log("PFB %ux%u %ubit does not fit the section buffers", width, height, bits);
        rtk_display_delete(display);
        display = NULL;
        return;
    }

    psram_frame = full_fb_a;
    psram_cycle = 0;
    if (GDMA_channel_request(&dma_num, NULL, true))
    {
        dma_ready = true;
    }
    else
    {
        gui_log("LCD PFB: no GDMA channel, staging with memcpy");
    }

    dc.type = DC_RAMLESS;
    dc.pfb_type = PFB_Y_DIRECTION;
    dc.fb_height = CONFIG_REALTEK_LCD_SECTION_HEIGHT;
    dc.disp_buf_1 = pfb_buf_a;
    dc.disp_buf_2 = pfb_buf_b;

    gui_dc_info_register(&dc);
    gui_log("gui_port_dc DC_RAMLESS %s %ux%u %ubit, section=%u lines, dma=%d",
            rgb ? "RGB->PSRAM" : "QSPI->PSRAM", width, height, bits,
            dc.fb_height, (int)dma_ready);
    /* Initial count 0: the GUI must block on its first frame until presented. */
    if (os_sem_create(&gui_wait_sem, "gui_wait", 0, 1))
    {
        DBG_DIRECT("GUI wait semaphore created");
    }
    if (os_sem_create(&gui_ready_sem, "gui_ready", 0, 1))
    {
        DBG_DIRECT("GUI ready semaphore created");
    }
    if (os_sem_create(&lcd_ready_sem, "lcd_ready", 0, 1))
    {
        DBG_DIRECT("LCD ready semaphore created");
    }
    if (os_task_create(&frame_sync_handle, "frame_sync", frame_sync_thread, 0, 2048, 3))
    {
        DBG_DIRECT("Frame sync thread created");
    }
#endif
}
