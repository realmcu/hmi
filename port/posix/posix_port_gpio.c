/*
 * POSIX GPIO device (/dev/gpio0).
 *
 * The pin is selected by the open path suffix or by posix_gpio_config_t.pin,
 * using the SDK pin numbers (the Px_y constants). Direction/pull changes
 * re-program the pad and pinmux; value ioctls only touch the GPIO block.
 * Interrupt configuration is not implemented yet.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <trace.h>

#include "posix.h"
#include "ioctls/posix_ioctl_gpio.h"
#include "rtl876x_gpio.h"
#include "rtl876x_pinmux.h"

#include "posix_port_internal.h"

#define GPIO_DEV_PATH   "/dev/gpio0"
#define GPIO_FD_MAX     4

typedef struct
{
    int     pin;
    uint8_t direction;
    uint8_t pull;
} gpio_fd_t;

static gpio_fd_t s_fds[GPIO_FD_MAX];
static bool     s_used[GPIO_FD_MAX];
static char     s_priv;

static int parse_pin(const char *path)
{
    const char *p = strstr(path, "/pin");
    if (p == NULL)
    {
        return -1;
    }
    return atoi(p + 4);
}

static PAD_Pull_Mode pad_pull(uint8_t pull)
{
    switch (pull)
    {
    case POSIX_GPIO_PULL_UP:
        return PAD_PULL_UP;
    case POSIX_GPIO_PULL_DOWN:
        return PAD_PULL_DOWN;
    default:
        return PAD_PULL_NONE;
    }
}

static void gpio_program(const gpio_fd_t *fd)
{
    const bool output = (fd->direction != POSIX_GPIO_DIR_INPUT);

    Pad_Config((uint8_t)fd->pin, PAD_PINMUX_MODE, PAD_IS_PWRON, pad_pull(fd->pull),
               output ? PAD_OUT_ENABLE : PAD_OUT_DISABLE, PAD_OUT_LOW);
    Pinmux_Config((uint8_t)fd->pin, DWGPIO);

    GPIO_InitTypeDef init;
    GPIO_StructInit(&init);
    init.GPIO_Pin   = GPIO_GetPin((uint8_t)fd->pin);
    init.GPIO_Mode  = output ? GPIO_Mode_OUT : GPIO_Mode_IN;
    init.GPIO_ITCmd = DISABLE;
    GPIO_Init(&init);
}

static int resolve_pin(const gpio_fd_t *fd, int pin_arg)
{
    int pin = (pin_arg > 0) ? pin_arg : fd->pin;
    return (pin > 0) ? pin : -1;
}

static void *gpio_open(void *drv_data, const char *path)
{
    (void)drv_data;

    for (int i = 0; i < GPIO_FD_MAX; i++)
    {
        if (!s_used[i])
        {
            s_fds[i].pin       = parse_pin(path);
            s_fds[i].direction = POSIX_GPIO_DIR_INPUT;
            s_fds[i].pull      = POSIX_GPIO_PULL_NONE;
            s_used[i]          = true;
            return &s_fds[i];
        }
    }
    return POSIX_OPEN_ERR;
}

static int gpio_close(void *drv_data, void *file_priv)
{
    (void)drv_data;
    gpio_fd_t *fd = (gpio_fd_t *)file_priv;
    for (int i = 0; i < GPIO_FD_MAX; i++)
    {
        if (&s_fds[i] == fd)
        {
            s_used[i] = false;
            break;
        }
    }
    return POSIX_OK;
}

static int gpio_ioctl(void *drv_data, void *file_priv, unsigned long cmd, void *arg)
{
    (void)drv_data;
    gpio_fd_t *fd = (gpio_fd_t *)file_priv;
    if (fd == NULL)
    {
        return POSIX_ERR_INVAL;
    }

    switch (cmd)
    {
    case POSIX_GPIO_IOCTL_SET_DIR:
        {
            const posix_gpio_config_t *cfg = (const posix_gpio_config_t *)arg;
            if (cfg == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            int pin = resolve_pin(fd, cfg->pin);
            if (pin < 0)
            {
                return POSIX_ERR_INVAL;
            }
            fd->pin       = pin;
            fd->direction = cfg->direction;
            fd->pull      = cfg->pull;
            gpio_program(fd);
            if (cfg->direction != POSIX_GPIO_DIR_INPUT)
            {
                GPIO_WriteBit(GPIO_GetPin((uint8_t)pin),
                              cfg->initial_value ? Bit_SET : Bit_RESET);
            }
            return POSIX_OK;
        }

    case POSIX_GPIO_IOCTL_SET_PULL:
        {
            const posix_gpio_config_t *cfg = (const posix_gpio_config_t *)arg;
            if (cfg == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            int pin = resolve_pin(fd, cfg->pin);
            if (pin < 0)
            {
                return POSIX_ERR_INVAL;
            }
            fd->pin  = pin;
            fd->pull = cfg->pull;
            gpio_program(fd);
            return POSIX_OK;
        }

    case POSIX_GPIO_IOCTL_SET_VALUE:
        {
            const posix_gpio_value_t *v = (const posix_gpio_value_t *)arg;
            int pin = (v != NULL) ? resolve_pin(fd, v->pin) : resolve_pin(fd, 0);
            if (pin < 0)
            {
                return POSIX_ERR_INVAL;
            }
            GPIO_WriteBit(GPIO_GetPin((uint8_t)pin), v->value ? Bit_SET : Bit_RESET);
            return POSIX_OK;
        }

    case POSIX_GPIO_IOCTL_GET_VALUE:
        {
            posix_gpio_value_t *v = (posix_gpio_value_t *)arg;
            int pin = (v != NULL) ? resolve_pin(fd, v->pin) : resolve_pin(fd, 0);
            if ((pin < 0) || (v == NULL))
            {
                return POSIX_ERR_INVAL;
            }
            v->value = GPIO_ReadInputDataBit(GPIO_GetPin((uint8_t)pin)) ? 1 : 0;
            v->pin   = pin;
            return POSIX_OK;
        }

    default:
        return POSIX_ERR_NOSUPP;
    }
}

static const posix_driver_ops_t gpio_ops =
{
    .open  = gpio_open,
    .close = gpio_close,
    .ioctl = gpio_ioctl,
};

static bool s_registered;

void posix_port_gpio_init(void)
{
    if (s_registered)
    {
        return;
    }
    if (posix_device_register(GPIO_DEV_PATH, &gpio_ops, &s_priv) != POSIX_OK)
    {
        APP_PRINT_ERROR0("posix: gpio device register failed");
        return;
    }
    s_registered = true;
}
