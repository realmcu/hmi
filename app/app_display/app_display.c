/*
 * app_display.c
 *
 * Display bring-up. Every LCD_DET interrupt asks the GUI thread to run
 * the panel initialization flow.
 */

#include "app_display.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_setting.h"
#include "posix.h"
#include "posix_port.h"
#include "ioctls/posix_ioctl_gpio.h"
#include "trace.h"

#include "gui_server.h"
#include "gui_message.h"
#include "gui_api_dc.h"

#define LCD_DET_PATH "/dev/gpio1/p9"  /* P4_2 / GPIOB9 */

static posix_fd_t s_lcd_det_fd = POSIX_FD_NULL;

static void lcd_det_isr(void *arg)
{
    (void)arg;

    DBG_DIRECT("lcd_det: irq");

    gui_msg_t msg = { .event = GUI_EVENT_DISPLAY_INIT };
    (void)gui_send_msg_to_server(&msg);
}

static void lcd_det_init(void)
{
    (void)posix_port_init_all();

    s_lcd_det_fd = posix_open(LCD_DET_PATH);
    if (s_lcd_det_fd == POSIX_FD_NULL)
    {
        DBG_DIRECT("lcd_det: open failed");
        return;
    }

    posix_gpio_config_t cfg = {
        .pin = 0,
        .direction = POSIX_GPIO_DIR_INPUT,
        .pull = POSIX_GPIO_PULL_UP,
    };
    if (posix_ioctl(s_lcd_det_fd, POSIX_GPIO_IOCTL_SET_DIR, &cfg) != POSIX_OK)
    {
        DBG_DIRECT("lcd_det: gpio config failed");
        return;
    }

    posix_gpio_irq_t irq = {
        .pin = 0,
        .trigger = POSIX_GPIO_INT_FALLING,
        .callback = lcd_det_isr,
        .arg = NULL,
    };
    if (posix_ioctl(s_lcd_det_fd, POSIX_GPIO_IOCTL_SET_IRQ, &irq) != POSIX_OK)
    {
        DBG_DIRECT("lcd_det: irq setup failed");
        return;
    }

    if (posix_ioctl(s_lcd_det_fd, POSIX_GPIO_IOCTL_ENABLE_IRQ, NULL) != POSIX_OK)
    {
        DBG_DIRECT("lcd_det: enable irq failed");
    }
}

/* KWS runs on its own worker; the event bus delivers this on app_task. Only
 * post the same GUI message the key/touch paths use, so waking from voice
 * follows the normal display-on flow. */
static void on_kws_wake(app_event_id_t id, const void *payload,
                        size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;

    gui_msg_t msg = { .event = GUI_EVENT_DISPLAY_ON };
    (void)gui_send_msg_to_server(&msg);
}

static void on_setting_changed(app_event_id_t id, const void *payload,
                               size_t len, void *user)
{
    (void)id;
    (void)user;

    if (payload == NULL || len != sizeof(uint8_t))
    {
        return;
    }

    switch (*(const uint8_t *)payload)
    {
    case APP_SETTING_ID_SCREEN_TIMEOUT:
        gui_set_keep_active_time((uint32_t)app_setting_get_screen_timeout() *
                                 1000u);
        break;
    case APP_SETTING_ID_BRIGHTNESS:
        gui_display_set_brightness(app_setting_get_brightness());
        break;
    default:
        break;
    }
}

static int app_display_init(void)
{
    gui_server_init();
    gui_set_keep_active_time((uint32_t)app_setting_get_screen_timeout() *
                             1000u);
    gui_display_set_brightness(app_setting_get_brightness());
    lcd_det_init();
    if (app_event_subscribe(EVT_KWS_WAKE, on_kws_wake, NULL) != 0)
    {
        APP_PRINT_ERROR0("display: KWS wake subscription failed");
    }
    if (app_event_subscribe(EVT_SETTING_CHANGED, on_setting_changed, NULL) != 0)
    {
        APP_PRINT_ERROR0("display: setting subscription failed");
    }
    return 0;
}

const app_module_t app_display_module =
{
    .name = "display",
    .init = app_display_init,
};

APP_MODULE_REGISTER(app_display_module, 140);
