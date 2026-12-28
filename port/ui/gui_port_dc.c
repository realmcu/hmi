
#include "guidef.h"
#include "gui_port.h"
#include "gui_api.h"
#include "trace.h"
#include "string.h"
#include "platform_utils.h"
#include "os_sched.h"
#include "trace.h"
#include "os_mem.h"
#include "rtl876x_pinmux.h"
#include "rtl_lcdc.h"
#include "system_status_api.h"
#include "fmc_api_ext.h"
#include "section.h"
#include <zephyr/devicetree.h>
#include <zephyr/linker/devicetree_regions.h>
#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/drivers/dma.h>
#if defined(CONFIG_REALTEK_LCD_AUTO_360_360_QSPI)
#include "lcd_auto_detect_360_360_qspi.h"
#elif defined(CONFIG_REALTEK_LCD_ST77916_360_360_QSPI)
#include "lcd_st77916_360_360_qspi.h"
#else
#include "lcd_sh8601z_410_502_qspi.h"
#endif


#define DRV_LCD_WIDTH   360
#define DRV_LCD_HIGHT   360

/* Backlight pin of the auto-detect 360x360 panel (LCD_PIN_BL in
 * lcd_auto_detect_360_360_qspi.c); high = backlight on. */
#define LCD_BACKLIGHT_PIN P5_0


#define LCD_SECTION_HEIGHT                      20


#include <rtl876x_rcc.h>
#include <rtl876x_gdma.h>
#include <dma_channel.h>

static uint8_t psram0_fb1[DRV_LCD_WIDTH * DRV_LCD_HIGHT * 2]
    __attribute__((section(LINKER_DT_NODE_REGION_NAME(DT_NODELABEL(psram0_free))),aligned(4)));

static uint8_t psram0_fb2[DRV_LCD_WIDTH * DRV_LCD_HIGHT * 2]
    __attribute__((section(LINKER_DT_NODE_REGION_NAME(DT_NODELABEL(psram0_free))),aligned(4)));

/* LCD staging copies go through the Zephyr dma0 driver. Channels 2/3 belong
 * to the uart3 log port, so keep the allocator away from them. */
static const struct device *const lcd_dma_dev = DEVICE_DT_GET(DT_NODELABEL(dma0));
static int lcd_dma_chan = -1;
static bool lcd_dma_ready;

static void memcpy_use_dma_init(void)
{
    static uint32_t ch_mask = ~(BIT(2) | BIT(3));

    if (!device_is_ready(lcd_dma_dev))
    {
        gui_log("dma0 not ready, LCD staging disabled");
        return;
    }

    lcd_dma_chan = dma_request_channel(lcd_dma_dev, &ch_mask);
    if (lcd_dma_chan < 0)
    {
        gui_log("no dma channel, LCD staging disabled");
        return;
    }

    lcd_dma_ready = true;
    gui_log("rect copy dma channel %d", lcd_dma_chan);
}

static void memcpy_use_dma(uint8_t *target, uint8_t *source, uint32_t len /* bytes*/)
{
    struct dma_block_config block = {0};
    struct dma_config cfg = {0};

    if (!lcd_dma_ready)
    {
        return;
    }

    block.source_address = (uint32_t)source;
    block.dest_address   = (uint32_t)target;
    block.block_size     = len;
    block.source_addr_adj = DMA_ADDR_ADJ_INCREMENT;
    block.dest_addr_adj   = DMA_ADDR_ADJ_INCREMENT;

    cfg.channel_direction   = MEMORY_TO_MEMORY;
    cfg.source_data_size    = 2;
    cfg.dest_data_size      = 2;
    cfg.source_burst_length = 8;
    cfg.dest_burst_length   = 8;
    cfg.block_count         = 1;
    cfg.head_block          = &block;

    if (dma_config(lcd_dma_dev, lcd_dma_chan, &cfg) != 0 ||
        dma_start(lcd_dma_dev, lcd_dma_chan) != 0)
    {
        gui_log("lcd dma start failed");
    }
}

static void wait_memcpy_use_dma_done(void)
{
    struct dma_status status;

    if (!lcd_dma_ready)
    {
        return;
    }

    /* Poll the driver state; no DMA interrupt is registered here. */
    while (dma_get_status(lcd_dma_dev, lcd_dma_chan, &status) == 0 &&
           status.busy && status.pending_length != 0U)
    {
        k_busy_wait(10);
    }
}

uint8_t *base_fb = psram0_fb1;


void port_gui_lcd_update(struct gui_dispdev *dc)
{
    uint32_t total_section_cnt = (rtk_lcd_hal_get_height() / LCD_SECTION_HEIGHT + ((
            rtk_lcd_hal_get_height() % LCD_SECTION_HEIGHT) ? 1 : 0));

    uint8_t *target = base_fb +
                      (uint32_t)dc->section_count * dc->fb_height * dc->fb_width * 2;

    if (dc->section_count == 0)
    {
        memcpy_use_dma(target, dc->frame_buf, dc->fb_width * dc->fb_height * 2);
    }
    else if (dc->section_count == total_section_cnt - 1)
    {
        uint32_t last_height = dc->screen_height - dc->section_count * dc->fb_height;
        wait_memcpy_use_dma_done();
        memcpy_use_dma(target, dc->frame_buf, dc->fb_width * last_height * 2);
        wait_memcpy_use_dma_done();        
    }
    else
    {
        wait_memcpy_use_dma_done();
        memcpy_use_dma(target, dc->frame_buf, dc->fb_width * dc->fb_height * 2);
    }

    if (dc->section_count == total_section_cnt - 1)
    {   
        rtk_lcd_hal_transfer_done();
        rtk_lcd_hal_set_TE_type(LCDC_TE_TYPE_SW_TE);
        rtk_lcd_hal_set_window(0, 0, dc->screen_width, dc->screen_height);
        rtk_lcd_hal_start_transfer(base_fb, dc->screen_width * dc->screen_height);

        base_fb = (base_fb == psram0_fb1) ? psram0_fb2 : psram0_fb1;
    }

}
static bool s_lcd_powered = true;
static uint8_t s_lcd_brightness = 100u;

bool gui_port_lcd_is_on(void)
{
    return s_lcd_powered;
}

static void gui_dc_lcd_backlight_write(bool on)
{
    Pad_Config(LCD_BACKLIGHT_PIN, PAD_SW_MODE, PAD_IS_PWRON, PAD_PULL_NONE,
               PAD_OUT_ENABLE, on ? PAD_OUT_HIGH : PAD_OUT_LOW);
}

static void gui_dc_lcd_power_on(void)
{
    if (s_lcd_powered) { return; }
    s_lcd_powered = true;
    gui_dc_lcd_backlight_write(s_lcd_brightness > 0u);
    gui_log("port_gui_lcd_power_on");
}

static void gui_dc_lcd_power_off(void)
{
    if (!s_lcd_powered) { return; }
    s_lcd_powered = false;
    gui_dc_lcd_backlight_write(false);
    gui_log("port_gui_lcd_power_off");
}

static void gui_dc_lcd_set_brightness(uint8_t percent)
{
    if (percent > 100u)
    {
        return;
    }

    s_lcd_brightness = percent;
    /* P5_0 is a backlight-enable GPIO on this board, not a PWM-capable pin.
     * Keep the requested percentage for protocol/UI state; 0 is the only
     * distinct hardware level available here. A future PWM backlight driver
     * can use s_lcd_brightness for intermediate levels. */
    if (s_lcd_powered)
    {
        gui_dc_lcd_backlight_write(percent > 0u);
    }
}

static void gui_dc_lcd_init(void)
{
    gui_log("port_gui_lcd_init");
    rtk_lcd_hal_init();
}
static struct gui_dispdev dc =
{
    .type = DC_RAMLESS,
    .section = {0, 0, 0, 0},
    .section_count = 0,

    .lcd_update = port_gui_lcd_update,
    .lcd_power_off = gui_dc_lcd_power_off,
    .lcd_power_on = gui_dc_lcd_power_on,
    .lcd_set_brightness = gui_dc_lcd_set_brightness,
    .lcd_init = gui_dc_lcd_init,

    .reset_lcd_timer = NULL,
    .get_lcd_us = NULL,

    .lcd_te_wait = NULL,

};


DSP_RAM_BSS_SECTION static uint8_t __attribute__((aligned(4))) __attribute__((
        used)) disp_write_buff1_port[DRV_LCD_WIDTH *
                                                   LCD_SECTION_HEIGHT * 2];
DSP_RAM_BSS_SECTION static uint8_t __attribute__((aligned(4))) __attribute__((
        used)) disp_write_buff2_port[DRV_LCD_WIDTH *
                                                   LCD_SECTION_HEIGHT * 2];


void gui_port_dc_init(void)
{
    // rtk_lcd_hal_init();
    memcpy_use_dma_init();
    dc.frame_buf = NULL;
    dc.fb_height = LCD_SECTION_HEIGHT;
    dc.fb_width = rtk_lcd_hal_get_width();
    dc.disp_buf_1 = disp_write_buff1_port;
    dc.disp_buf_2 = disp_write_buff2_port;
    dc.bit_depth = rtk_lcd_hal_get_pixel_bits();

    dc.screen_width =  rtk_lcd_hal_get_width();
    dc.screen_height = rtk_lcd_hal_get_height();

    gui_dc_info_register(&dc);
    gui_log("gui_port_dc_init ");
    gui_log("dc addr is 0x%x,line is %d", &dc, __LINE__);

}

