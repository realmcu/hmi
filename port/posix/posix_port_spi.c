/*
 * POSIX SPI device (/dev/spi0) on SPI0, master, full duplex.
 *
 * Pins follow the EVB sample: SCK=P4_0, MOSI=P4_1, MISO=P4_2, CS=P4_3. The CS
 * line is driven as a GPIO so the caller can hold it across transfers
 * (POSIX_SPI_IOCTL_CS_TAKE/RELEASE); a board with a different layout changes
 * the four defines below.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include <trace.h>

#include "posix.h"
#include "ioctls/posix_ioctl_spi.h"
#include "rtl876x_spi.h"
#include "rtl876x_gpio.h"
#include "rtl876x_pinmux.h"
#include "rtl876x_rcc.h"

#include "posix_port_internal.h"

#define SPI_DEV_PATH        "/dev/spi0"
#define SPI_SCK_PIN         P4_0
#define SPI_MOSI_PIN        P4_1
#define SPI_MISO_PIN        P4_2
#define SPI_CS_PIN          P4_3

#define SPI_SRC_HZ          40000000u   /* SPI peripheral clock */
#define SPI_POLL_GUARD      2000000u

static bool s_ready;
static posix_spi_config_t s_cfg =
{
    .freq_hz       = 1000000u,
    .mode          = POSIX_SPI_MODE_0,
    .bits_per_word = 8u,
    .cs_pin        = -1,
};

static void spi_cs_gpio_init(void)
{
    Pad_Config(SPI_CS_PIN, PAD_SW_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_ENABLE, PAD_OUT_HIGH);

    GPIO_InitTypeDef gpio;
    GPIO_StructInit(&gpio);
    gpio.GPIO_Pin     = GPIO_GetPin(SPI_CS_PIN);
    gpio.GPIO_Mode    = GPIO_Mode_OUT;
    gpio.GPIO_ITCmd   = DISABLE;
    GPIO_Init(&gpio);
    GPIO_SetBits(GPIO_GetPin(SPI_CS_PIN));
}

static void spi_hw_init(void)
{
    if (s_ready)
    {
        return;
    }

    RCC_PeriphClockCmd(APBPeriph_SPI0, APBPeriph_SPI0_CLOCK, ENABLE);

    Pad_Config(SPI_SCK_PIN, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_ENABLE, PAD_OUT_HIGH);
    Pad_Config(SPI_MOSI_PIN, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_ENABLE, PAD_OUT_HIGH);
    Pad_Config(SPI_MISO_PIN, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_ENABLE, PAD_OUT_HIGH);

    Pinmux_Config(SPI_SCK_PIN, SPI0_CLK_MASTER);
    Pinmux_Config(SPI_MOSI_PIN, SPI0_MO_MASTER);
    Pinmux_Config(SPI_MISO_PIN, SPI0_MI_MASTER);

    spi_cs_gpio_init();

    uint32_t div = SPI_SRC_HZ / (s_cfg.freq_hz ? s_cfg.freq_hz : 1000000u);
    if (div < 2u)
    {
        div = 2u;
    }

    SPI_InitTypeDef init;
    SPI_StructInit(&init);
    init.SPI_Direction      = SPI_Direction_FullDuplex;
    init.SPI_Mode           = SPI_Mode_Master;
    init.SPI_DataSize       = SPI_DataSize_8b;
    init.SPI_CPOL           = (s_cfg.mode & 0x2u) ? SPI_CPOL_High : SPI_CPOL_Low;
    init.SPI_CPHA           = (s_cfg.mode & 0x1u) ? SPI_CPHA_2Edge : SPI_CPHA_1Edge;
    init.SPI_BaudRatePrescaler = div;
    init.SPI_FrameFormat    = SPI_Frame_Motorola;

    SPI_Init(SPI0, &init);
    SPI_Cmd(SPI0, ENABLE);

    s_ready = true;
}

static int spi_transfer(const posix_spi_transfer_t *t)
{
    if ((t == NULL) || ((t->tx_buf == NULL) && (t->rx_buf == NULL)) || (t->len == 0u))
    {
        return POSIX_ERR_INVAL;
    }

    const uint8_t *tx = (const uint8_t *)t->tx_buf;
    uint8_t *rx = (uint8_t *)t->rx_buf;
    size_t sent = 0u;
    uint8_t dummy[16];

    while (sent < t->len)
    {
        size_t n = t->len - sent;
        if (n > sizeof(dummy))
        {
            n = sizeof(dummy);
        }

        if (tx != NULL)
        {
            SPI_SendBuffer(SPI0, (uint8_t *)(tx + sent), (uint16_t)n);
        }
        else
        {
            memset(dummy, 0xFF, n);
            SPI_SendBuffer(SPI0, dummy, (uint16_t)n);
        }

        if (rx != NULL)
        {
            for (size_t i = 0u; i < n; i++)
            {
                uint32_t guard = 0u;
                while (SPI_GetFlagState(SPI0, SPI_FLAG_RFNE) == RESET)
                {
                    if (++guard > SPI_POLL_GUARD)
                    {
                        return POSIX_ERR_TIMEOUT;
                    }
                }
                rx[sent + i] = (uint8_t)SPI_ReceiveData(SPI0);
            }
        }

        sent += n;
    }
    return POSIX_OK;
}

static void *spi_open(void *drv_data, const char *path)
{
    (void)path;
    spi_hw_init();
    return drv_data;
}

static int spi_close(void *drv_data, void *file_priv)
{
    (void)drv_data;
    (void)file_priv;
    return POSIX_OK;
}

static int spi_ioctl(void *drv_data, void *file_priv, unsigned long cmd, void *arg)
{
    (void)drv_data;
    (void)file_priv;

    switch (cmd)
    {
    case POSIX_SPI_IOCTL_SET_CONFIG:
        {
            if (arg == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            const posix_spi_config_t *cfg = (const posix_spi_config_t *)arg;
            if (cfg->bits_per_word != 8u)
            {
                return POSIX_ERR_NOSUPP;   /* the SDK driver is byte oriented */
            }
            s_cfg = *cfg;
            if (s_ready)
            {
                s_ready = false;           /* re-init with the new clock/mode */
                spi_hw_init();
            }
            return POSIX_OK;
        }

    case POSIX_SPI_IOCTL_GET_CONFIG:
        if (arg == NULL)
        {
            return POSIX_ERR_INVAL;
        }
        *(posix_spi_config_t *)arg = s_cfg;
        return POSIX_OK;

    case POSIX_SPI_IOCTL_TRANSFER:
        return spi_transfer((const posix_spi_transfer_t *)arg);

    case POSIX_SPI_IOCTL_CS_TAKE:
        GPIO_ResetBits(GPIO_GetPin(SPI_CS_PIN));
        return POSIX_OK;

    case POSIX_SPI_IOCTL_CS_RELEASE:
        GPIO_SetBits(GPIO_GetPin(SPI_CS_PIN));
        return POSIX_OK;

    default:
        return POSIX_ERR_NOSUPP;
    }
}

static const posix_driver_ops_t spi_ops =
{
    .open  = spi_open,
    .close = spi_close,
    .ioctl = spi_ioctl,
};

static char s_spi_priv;
static bool s_registered;

void posix_port_spi_init(void)
{
    if (s_registered)
    {
        return;
    }
    if (posix_device_register(SPI_DEV_PATH, &spi_ops, &s_spi_priv) != POSIX_OK)
    {
        APP_PRINT_ERROR0("posix: spi device register failed");
        return;
    }
    s_registered = true;
}
