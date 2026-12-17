/*
 * POSIX I2C devices on the C18 wristband:
 *
 *   /dev/i2c0: I2C0, SCL=H_2, SDA=H_1   -> LSM6DSO 6-axis (addr 0x6B)
 *   /dev/i2c1: I2C1, SCL=P1_1, SDA=P1_0 -> VC930x heart rate (addr 0x33)
 *
 * Master, 7-bit addressing. Transfers are polled with bounded waits; there
 * is no clock stretching from a slave and no arbitration recovery.
 */
#include <stdbool.h>
#include <stdint.h>

#include <trace.h>

#include "posix.h"
#include "ioctls/posix_ioctl_i2c.h"
#include "rtl876x_i2c.h"
#include "rtl876x_pinmux.h"
#include "rtl876x_rcc.h"

#include "posix_port_internal.h"

#define I2C_POLL_GUARD      400000u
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
        .cfg        = { .speed_hz = POSIX_I2C_SPEED_FAST,
                        .addr_bits = POSIX_I2C_ADDR_7BIT },
    },
};

static void i2c_hw_init(i2c_bus_t *bus)
{
    if (bus->ready)
    {
        return;
    }

    RCC_PeriphClockCmd(bus->apb_periph, bus->apb_clock, ENABLE);

    Pad_Config(bus->scl_pin, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_ENABLE, PAD_OUT_HIGH);
    Pad_Config(bus->sda_pin, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_ENABLE, PAD_OUT_HIGH);
    Pinmux_Config(bus->scl_pin, bus->scl_func);
    Pinmux_Config(bus->sda_pin, bus->sda_func);

    I2C_InitTypeDef init;
    I2C_StructInit(&init);
    init.I2C_ClockSpeed   = bus->cfg.speed_hz ? bus->cfg.speed_hz : POSIX_I2C_SPEED_STANDARD;
    init.I2C_DeviveMode   = I2C_DeviveMode_Master;
    init.I2C_AddressMode  = I2C_AddressMode_7BIT;
    init.I2C_SlaveAddress = 0x00u;
    init.I2C_Ack          = I2C_Ack_Enable;
    I2C_Init(bus->i2c, &init);
    I2C_Cmd(bus->i2c, ENABLE);

    bus->ready = true;
}

static bool i2c_wait_flag(i2c_bus_t *bus, uint32_t flag)
{
    uint32_t guard = 0u;
    while (I2C_GetFlagState(bus->i2c, flag) == RESET)
    {
        if (++guard > I2C_POLL_GUARD)
        {
            return false;
        }
    }
    return true;
}

static int i2c_write_bytes(i2c_bus_t *bus, uint16_t addr,
                           const uint8_t *buf, size_t len)
{
    if ((buf == NULL) || (len == 0u))
    {
        return POSIX_ERR_INVAL;
    }

    I2C_SetSlaveAddress(bus->i2c, addr);
    for (size_t i = 0u; i < len; i++)
    {
        if (!i2c_wait_flag(bus, I2C_FLAG_TFNF))
        {
            return POSIX_ERR_TIMEOUT;
        }
        I2C_SendCmd(bus->i2c, I2C_WRITE_CMD, buf[i],
                    (i + 1u == len) ? I2C_STOP_ENABLE : I2C_STOP_DISABLE);
    }
    return POSIX_OK;
}

static int i2c_read_bytes(i2c_bus_t *bus, uint16_t addr,
                          uint8_t *buf, size_t len)
{
    if ((buf == NULL) || (len == 0u))
    {
        return POSIX_ERR_INVAL;
    }

    I2C_SetSlaveAddress(bus->i2c, addr);
    for (size_t i = 0u; i < len; i++)
    {
        if (!i2c_wait_flag(bus, I2C_FLAG_TFNF))
        {
            return POSIX_ERR_TIMEOUT;
        }
        I2C_SendCmd(bus->i2c, I2C_READ_CMD, 0u,
                    (i + 1u == len) ? I2C_STOP_ENABLE : I2C_STOP_DISABLE);
        if (!i2c_wait_flag(bus, I2C_FLAG_RFNE))
        {
            return POSIX_ERR_TIMEOUT;
        }
        buf[i] = I2C_ReceiveData(bus->i2c);
    }
    return POSIX_OK;
}

/* Sub-address is sent MSB first; reg_len 0 means a raw transfer. */
static int i2c_send_reg(i2c_bus_t *bus, uint16_t reg, uint8_t reg_len)
{
    uint8_t bytes[2];
    if (reg_len == 1u)
    {
        bytes[0] = (uint8_t)reg;
    }
    else if (reg_len == 2u)
    {
        bytes[0] = (uint8_t)(reg >> 8);
        bytes[1] = (uint8_t)reg;
    }
    else
    {
        return POSIX_OK;
    }

    for (uint8_t i = 0u; i < reg_len; i++)
    {
        if (!i2c_wait_flag(bus, I2C_FLAG_TFNF))
        {
            return POSIX_ERR_TIMEOUT;
        }
        I2C_SendCmd(bus->i2c, I2C_WRITE_CMD, bytes[i], I2C_STOP_DISABLE);
    }
    return POSIX_OK;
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
            if (m == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            I2C_SetSlaveAddress(bus->i2c, m->addr);
            int rc = i2c_send_reg(bus, m->reg, m->reg_len);
            if (rc != POSIX_OK)
            {
                return rc;
            }
            return i2c_write_bytes(bus, m->addr, m->buf, m->len);
        }

    case POSIX_I2C_IOCTL_READ_REG:
        {
            const posix_i2c_msg_t *m = (const posix_i2c_msg_t *)arg;
            if (m == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            I2C_SetSlaveAddress(bus->i2c, m->addr);
            int rc = i2c_send_reg(bus, m->reg, m->reg_len);
            if (rc != POSIX_OK)
            {
                return rc;
            }
            return i2c_read_bytes(bus, m->addr, m->buf, m->len);
        }

    case POSIX_I2C_IOCTL_RAW_WRITE:
        {
            const posix_i2c_msg_t *m = (const posix_i2c_msg_t *)arg;
            if (m == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            I2C_SetSlaveAddress(bus->i2c, m->addr);
            return i2c_write_bytes(bus, m->addr, m->buf, m->len);
        }

    case POSIX_I2C_IOCTL_RAW_READ:
        {
            const posix_i2c_msg_t *m = (const posix_i2c_msg_t *)arg;
            if (m == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            I2C_SetSlaveAddress(bus->i2c, m->addr);
            return i2c_read_bytes(bus, m->addr, m->buf, m->len);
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
