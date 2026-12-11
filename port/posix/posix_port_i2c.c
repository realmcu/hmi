/*
 * POSIX I2C device (/dev/i2c0) on I2C0, master, 7-bit addressing.
 *
 * Pins follow the EVB sample: SCL=P4_0, SDA=P4_1 (the same pins SPI0 uses, so
 * only one of the two buses can be active at a time on this board).
 * Transfers are polled with bounded waits; there is no clock stretching from
 * a slave and no arbitration recovery.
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

#define I2C_DEV_PATH        "/dev/i2c0"
#define I2C_SCL_PIN         P4_0
#define I2C_SDA_PIN         P4_1
#define I2C_POLL_GUARD      400000u

static bool s_ready;
static posix_i2c_config_t s_cfg =
{
    .speed_hz  = POSIX_I2C_SPEED_STANDARD,
    .addr_bits = POSIX_I2C_ADDR_7BIT,
};

static void i2c_hw_init(void)
{
    if (s_ready)
    {
        return;
    }

    RCC_PeriphClockCmd(APBPeriph_I2C0, APBPeriph_I2C0_CLOCK, ENABLE);

    Pad_Config(I2C_SCL_PIN, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_ENABLE, PAD_OUT_HIGH);
    Pad_Config(I2C_SDA_PIN, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_ENABLE, PAD_OUT_HIGH);
    Pinmux_Config(I2C_SCL_PIN, I2C0_CLK);
    Pinmux_Config(I2C_SDA_PIN, I2C0_DAT);

    I2C_InitTypeDef init;
    I2C_StructInit(&init);
    init.I2C_ClockSpeed   = s_cfg.speed_hz ? s_cfg.speed_hz : POSIX_I2C_SPEED_STANDARD;
    init.I2C_DeviveMode   = I2C_DeviveMode_Master;
    init.I2C_AddressMode  = I2C_AddressMode_7BIT;
    init.I2C_SlaveAddress = 0x00u;
    init.I2C_Ack          = I2C_Ack_Enable;
    I2C_Init(I2C0, &init);
    I2C_Cmd(I2C0, ENABLE);

    s_ready = true;
}

static bool i2c_wait_flag(uint32_t flag)
{
    uint32_t guard = 0u;
    while (I2C_GetFlagState(I2C0, flag) == RESET)
    {
        if (++guard > I2C_POLL_GUARD)
        {
            return false;
        }
    }
    return true;
}

static int i2c_write_bytes(uint16_t addr, const uint8_t *buf, size_t len)
{
    if ((buf == NULL) || (len == 0u))
    {
        return POSIX_ERR_INVAL;
    }

    I2C_SetSlaveAddress(I2C0, addr);
    for (size_t i = 0u; i < len; i++)
    {
        if (!i2c_wait_flag(I2C_FLAG_TFNF))
        {
            return POSIX_ERR_TIMEOUT;
        }
        I2C_SendCmd(I2C0, I2C_WRITE_CMD, buf[i],
                    (i + 1u == len) ? I2C_STOP_ENABLE : I2C_STOP_DISABLE);
    }
    return POSIX_OK;
}

static int i2c_read_bytes(uint16_t addr, uint8_t *buf, size_t len)
{
    if ((buf == NULL) || (len == 0u))
    {
        return POSIX_ERR_INVAL;
    }

    I2C_SetSlaveAddress(I2C0, addr);
    for (size_t i = 0u; i < len; i++)
    {
        if (!i2c_wait_flag(I2C_FLAG_TFNF))
        {
            return POSIX_ERR_TIMEOUT;
        }
        I2C_SendCmd(I2C0, I2C_READ_CMD, 0u,
                    (i + 1u == len) ? I2C_STOP_ENABLE : I2C_STOP_DISABLE);
        if (!i2c_wait_flag(I2C_FLAG_RFNE))
        {
            return POSIX_ERR_TIMEOUT;
        }
        buf[i] = I2C_ReceiveData(I2C0);
    }
    return POSIX_OK;
}

/* Sub-address is sent MSB first; reg_len 0 means a raw transfer. */
static int i2c_send_reg(uint16_t reg, uint8_t reg_len)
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
        if (!i2c_wait_flag(I2C_FLAG_TFNF))
        {
            return POSIX_ERR_TIMEOUT;
        }
        I2C_SendCmd(I2C0, I2C_WRITE_CMD, bytes[i], I2C_STOP_DISABLE);
    }
    return POSIX_OK;
}

static void *i2c_open(void *drv_data, const char *path)
{
    (void)path;
    i2c_hw_init();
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
    (void)drv_data;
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
            s_cfg = *cfg;
            if (s_ready)
            {
                s_ready = false;
                i2c_hw_init();
            }
            return POSIX_OK;
        }

    case POSIX_I2C_IOCTL_GET_CONFIG:
        if (arg == NULL)
        {
            return POSIX_ERR_INVAL;
        }
        *(posix_i2c_config_t *)arg = s_cfg;
        return POSIX_OK;

    case POSIX_I2C_IOCTL_WRITE_REG:
        {
            const posix_i2c_msg_t *m = (const posix_i2c_msg_t *)arg;
            if (m == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            I2C_SetSlaveAddress(I2C0, m->addr);
            int rc = i2c_send_reg(m->reg, m->reg_len);
            if (rc != POSIX_OK)
            {
                return rc;
            }
            return i2c_write_bytes(m->addr, m->buf, m->len);
        }

    case POSIX_I2C_IOCTL_READ_REG:
        {
            const posix_i2c_msg_t *m = (const posix_i2c_msg_t *)arg;
            if (m == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            I2C_SetSlaveAddress(I2C0, m->addr);
            int rc = i2c_send_reg(m->reg, m->reg_len);
            if (rc != POSIX_OK)
            {
                return rc;
            }
            return i2c_read_bytes(m->addr, m->buf, m->len);
        }

    case POSIX_I2C_IOCTL_RAW_WRITE:
        {
            const posix_i2c_msg_t *m = (const posix_i2c_msg_t *)arg;
            if (m == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            I2C_SetSlaveAddress(I2C0, m->addr);
            return i2c_write_bytes(m->addr, m->buf, m->len);
        }

    case POSIX_I2C_IOCTL_RAW_READ:
        {
            const posix_i2c_msg_t *m = (const posix_i2c_msg_t *)arg;
            if (m == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            I2C_SetSlaveAddress(I2C0, m->addr);
            return i2c_read_bytes(m->addr, m->buf, m->len);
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

static char s_i2c_priv;
static bool s_registered;

void posix_port_i2c_init(void)
{
    if (s_registered)
    {
        return;
    }
    if (posix_device_register(I2C_DEV_PATH, &i2c_ops, &s_i2c_priv) != POSIX_OK)
    {
        APP_PRINT_ERROR0("posix: i2c device register failed");
        return;
    }
    s_registered = true;
}
