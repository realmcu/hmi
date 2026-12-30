/*
 * POSIX I2C devices on the C18 wristband:
 *
 *   /dev/i2c0: I2C0, SCL=H_2, SDA=H_1   -> LSM6DSO 6-axis (addr 0x6B)
 *   /dev/i2c1: I2C1, SCL=P1_1, SDA=P1_0 -> VC930x heart rate (addr 0x33)
 *
 * Master, 7-bit addressing. Transactions use the SDK I2C primitives, which
 * poll their FIFOs with bounded waits. If a slave is holding SDA low after a
 * previous interrupted transfer, the bus is recovered with nine SCL clocks
 * and a STOP before the controller is enabled.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <trace.h>
#include <platform_utils.h>

#include "posix.h"
#include "ioctls/posix_ioctl_i2c.h"
#include "rtl876x_i2c.h"
#include "rtl876x_pinmux.h"
#include "rtl876x_rcc.h"
#include "rtl876x_gpio.h"

#include "posix_port_internal.h"

#define I2C_BUS_COUNT       2u

typedef struct
{
    const char        *path;
    I2C_TypeDef       *i2c;
    uint8_t            scl_pin;
    uint8_t            sda_pin;
    uint8_t            scl_func;
    uint8_t            sda_func;
    uint32_t           apb_periph;
    uint32_t           apb_clock;
    bool               ready;
    uint8_t            cur_slave;
    posix_i2c_config_t cfg;
} i2c_bus_t;

static i2c_bus_t s_buses[I2C_BUS_COUNT] =
{
    {
        .path       = "/dev/i2c0",
        .i2c        = I2C0,
        .scl_pin    = H_2,
        .sda_pin    = H_1,
        .scl_func   = I2C0_CLK,
        .sda_func   = I2C0_DAT,
        .apb_periph = APBPeriph_I2C0,
        .apb_clock  = APBPeriph_I2C0_CLOCK,
        .cur_slave  = 0xFFu,
        .cfg        = { .speed_hz = POSIX_I2C_SPEED_FAST,
                        .addr_bits = POSIX_I2C_ADDR_7BIT },
    },
    {
        .path       = "/dev/i2c1",
        .i2c        = I2C1,
        .scl_pin    = P1_1,
        .sda_pin    = P1_0,
        .scl_func   = I2C1_CLK,
        .sda_func   = I2C1_DAT,
        .apb_periph = APBPeriph_I2C1,
        .apb_clock  = APBPeriph_I2C1_CLOCK,
        .cur_slave  = 0xFFu,
        .cfg        = { .speed_hz = POSIX_I2C_SPEED_FAST,
                        .addr_bits = POSIX_I2C_ADDR_7BIT },
    },
};

static bool i2c_sda_is_low(const i2c_bus_t *bus)
{
    RCC_PeriphClockCmd(APBPeriph_GPIO, APBPeriph_GPIO_CLOCK, ENABLE);
    Pad_Config(bus->sda_pin, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_DISABLE, PAD_OUT_LOW);
    Pinmux_Config(bus->sda_pin, DWGPIO);

    GPIO_InitTypeDef gpio;
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin = GPIO_GetPin(bus->sda_pin);
    gpio.GPIO_Mode = GPIO_Mode_IN;
    gpio.GPIO_ITCmd = DISABLE;
    GPIO_Init(&gpio);
    return GPIO_ReadInputDataBit(GPIO_GetPin(bus->sda_pin)) == 0u;
}

static void i2c_bus_recover(const i2c_bus_t *bus)
{
    RCC_PeriphClockCmd(APBPeriph_GPIO, APBPeriph_GPIO_CLOCK, ENABLE);

    /* Clock SCL through the GPIO output path: the AON PAD_SW_MODE toggling
     * does not actually drive SCL on these pins, so the slave never saw the
     * recovery clocks. */
    Pinmux_Config(bus->scl_pin, DWGPIO);
    Pinmux_Config(bus->sda_pin, DWGPIO);
    Pad_Config(bus->scl_pin, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_DISABLE, PAD_OUT_HIGH);
    Pad_Config(bus->sda_pin, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_DISABLE, PAD_OUT_HIGH);

    GPIO_InitTypeDef gpio;
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin = GPIO_GetPin(bus->scl_pin);
    gpio.GPIO_Mode = GPIO_Mode_OUT;
    gpio.GPIO_ControlMode = GPIO_SOFTWARE_MODE;
    GPIO_Init(&gpio);
    GPIO_SetBits(GPIO_GetPin(bus->scl_pin));
    platform_delay_us(20);

    /* SDA stays an input with pull-up so the slave can release it. */
    gpio.GPIO_Pin = GPIO_GetPin(bus->sda_pin);
    gpio.GPIO_Mode = GPIO_Mode_IN;
    GPIO_Init(&gpio);

    for (uint8_t round = 0u; round < 3u; round++)
    {
        for (uint8_t i = 0u; i < 9u; i++)
        {
            GPIO_ResetBits(GPIO_GetPin(bus->scl_pin));
            platform_delay_us(20);
            GPIO_SetBits(GPIO_GetPin(bus->scl_pin));
            platform_delay_us(20);
        }
        if (GPIO_ReadInputDataBit(GPIO_GetPin(bus->sda_pin)) != 0u)
        {
            break;
        }
    }

    /* STOP: SDA low while SCL is high, then release SDA high. */
    gpio.GPIO_Pin = GPIO_GetPin(bus->sda_pin);
    gpio.GPIO_Mode = GPIO_Mode_OUT;
    gpio.GPIO_ControlMode = GPIO_SOFTWARE_MODE;
    GPIO_Init(&gpio);
    GPIO_ResetBits(GPIO_GetPin(bus->sda_pin));
    platform_delay_us(20);
    GPIO_SetBits(GPIO_GetPin(bus->scl_pin));
    platform_delay_us(20);

    gpio.GPIO_Pin = GPIO_GetPin(bus->sda_pin);
    gpio.GPIO_Mode = GPIO_Mode_IN;
    GPIO_Init(&gpio);
    platform_delay_us(20);
}

static void i2c_hw_init(i2c_bus_t *bus)
{
    if (bus->ready)
    {
        return;
    }

    RCC_PeriphClockCmd(bus->apb_periph, bus->apb_clock, ENABLE);
    RCC_I2CClkDivConfig(bus->i2c, I2C_CLOCK_DIV_1);

    if (i2c_sda_is_low(bus))
    {
        DBG_DIRECT("i2c: recovering stuck SDA");
        i2c_bus_recover(bus);
    }

    Pad_Config(bus->scl_pin, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_DISABLE, PAD_OUT_HIGH);
    Pad_Config(bus->sda_pin, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_DISABLE, PAD_OUT_HIGH);
    Pinmux_Config(bus->scl_pin, bus->scl_func);
    Pinmux_Config(bus->sda_pin, bus->sda_func);

    I2C_InitTypeDef init;
    I2C_StructInit(&init);
    init.I2C_Clock        = 40000000u;
    init.I2C_ClockSpeed   = bus->cfg.speed_hz ? bus->cfg.speed_hz : POSIX_I2C_SPEED_STANDARD;
    init.I2C_DeviveMode   = I2C_DeviveMode_Master;
    init.I2C_AddressMode  = I2C_AddressMode_7BIT;
    init.I2C_SlaveAddress = 0x00u;
    init.I2C_Ack          = I2C_Ack_Enable;
    I2C_Init(bus->i2c, &init);
    I2C_Cmd(bus->i2c, ENABLE);

    bus->cur_slave = 0xFFu;
    bus->ready = true;
}

static int i2c_status_to_posix(const i2c_bus_t *bus, I2C_Status status)
{
    if (status != I2C_Success)
    {
        DBG_DIRECT("i2c: status=%d", (int)status);
        return POSIX_ERR_IO;
    }
    return POSIX_OK;
}

static void i2c_select_slave(i2c_bus_t *bus, uint16_t addr)
{
    if (bus->cur_slave != addr)
    {
        I2C_SetSlaveAddress(bus->i2c, addr);
        bus->cur_slave = (uint8_t)addr;
    }
}

/* Sub-address is sent MSB first; reg_len 0 means a raw transfer. */
static int i2c_build_subaddr(const posix_i2c_msg_t *m, uint8_t out[2])
{
    if (m->reg_len == 0u)
    {
        return 0;
    }
    if (m->reg_len == 1u)
    {
        out[0] = (uint8_t)m->reg;
        return 1;
    }
    if (m->reg_len == 2u)
    {
        out[0] = (uint8_t)(m->reg >> 8);
        out[1] = (uint8_t)m->reg;
        return 2;
    }
    return -1;
}

static void *i2c_open(void *drv_data, const char *path)
{
    i2c_bus_t *bus = (i2c_bus_t *)drv_data;
    (void)path;
    i2c_hw_init(bus);
    return drv_data;
}

static int i2c_close(void *drv_data, void *file_priv)
{
    (void)drv_data;
    (void)file_priv;
    return POSIX_OK;
}

static int i2c_ioctl(void *drv_data, void *file_priv, unsigned long cmd, void *arg)
{
    i2c_bus_t *bus = (i2c_bus_t *)drv_data;
    (void)file_priv;

    switch (cmd)
    {
    case POSIX_I2C_IOCTL_SET_CONFIG:
        {
            if (arg == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            const posix_i2c_config_t *cfg = (const posix_i2c_config_t *)arg;
            if (cfg->addr_bits != POSIX_I2C_ADDR_7BIT)
            {
                return POSIX_ERR_NOSUPP;
            }
            bus->cfg = *cfg;
            if (bus->ready)
            {
                bus->ready = false;
                i2c_hw_init(bus);
            }
            return POSIX_OK;
        }

    case POSIX_I2C_IOCTL_GET_CONFIG:
        if (arg == NULL)
        {
            return POSIX_ERR_INVAL;
        }
        *(posix_i2c_config_t *)arg = bus->cfg;
        return POSIX_OK;

    case POSIX_I2C_IOCTL_WRITE_REG:
        {
            const posix_i2c_msg_t *m = (const posix_i2c_msg_t *)arg;
            if (m == NULL || m->buf == NULL || m->len == 0u)
            {
                return POSIX_ERR_INVAL;
            }
            uint8_t stack[32];
            uint8_t sub[2];
            const int slen = i2c_build_subaddr(m, sub);
            if (slen < 0)
            {
                return POSIX_ERR_INVAL;
            }
            const size_t total = (size_t)slen + m->len;
            if (total > sizeof(stack))
            {
                return POSIX_ERR_NOMEM;
            }
            if (slen > 0)
            {
                memcpy(stack, sub, (size_t)slen);
            }
            memcpy(stack + slen, m->buf, m->len);
            i2c_select_slave(bus, m->addr);
            return i2c_status_to_posix(bus,
                I2C_MasterWrite(bus->i2c, stack, (uint16_t)total));
        }

    case POSIX_I2C_IOCTL_READ_REG:
        {
            const posix_i2c_msg_t *m = (const posix_i2c_msg_t *)arg;
            if (m == NULL || m->buf == NULL || m->len == 0u)
            {
                return POSIX_ERR_INVAL;
            }
            uint8_t sub[2];
            const int slen = i2c_build_subaddr(m, sub);
            if (slen < 0)
            {
                return POSIX_ERR_INVAL;
            }
            i2c_select_slave(bus, m->addr);
            if (slen == 0)
            {
                return i2c_status_to_posix(bus,
                    I2C_MasterRead(bus->i2c, m->buf, (uint16_t)m->len));
            }
            return i2c_status_to_posix(bus,
                I2C_RepeatRead(bus->i2c, sub, (uint16_t)slen,
                               m->buf, (uint16_t)m->len));
        }

    case POSIX_I2C_IOCTL_RAW_WRITE:
        {
            const posix_i2c_msg_t *m = (const posix_i2c_msg_t *)arg;
            if (m == NULL || m->buf == NULL || m->len == 0u)
            {
                return POSIX_ERR_INVAL;
            }
            i2c_select_slave(bus, m->addr);
            return i2c_status_to_posix(bus,
                I2C_MasterWrite(bus->i2c, m->buf, (uint16_t)m->len));
        }

    case POSIX_I2C_IOCTL_RAW_READ:
        {
            const posix_i2c_msg_t *m = (const posix_i2c_msg_t *)arg;
            if (m == NULL || m->buf == NULL || m->len == 0u)
            {
                return POSIX_ERR_INVAL;
            }
            i2c_select_slave(bus, m->addr);
            return i2c_status_to_posix(bus,
                I2C_MasterRead(bus->i2c, m->buf, (uint16_t)m->len));
        }

    default:
        return POSIX_ERR_NOSUPP;
    }
}

static const posix_driver_ops_t i2c_ops =
{
    .open  = i2c_open,
    .close = i2c_close,
    .ioctl = i2c_ioctl,
};

static bool s_registered;

void posix_port_i2c_init(void)
{
    if (s_registered)
    {
        return;
    }
    for (size_t i = 0u; i < I2C_BUS_COUNT; i++)
    {
        if (posix_device_register(s_buses[i].path, &i2c_ops, &s_buses[i]) != POSIX_OK)
        {
            APP_PRINT_ERROR0("posix: i2c device register failed");
            return;
        }
    }
    s_registered = true;
}
