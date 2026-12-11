/*
 * POSIX UART device (/dev/uart0) for application data.
 *
 * Uses UART1 so the SDK log UART (UART0) keeps working; pins follow the EVB
 * sample (TX=P3_0, RX=P3_1). Only the TX path is wired up: SET_CONFIG,
 * posix_write and TX_FLUSH. RX callbacks and RX flush return POSIX_ERR_NOSUPP
 * until a real consumer needs them.
 */
#include <stdbool.h>
#include <stdint.h>

#include <trace.h>

#include "posix.h"
#include "ioctls/posix_ioctl_uart.h"
#include "rtl876x_uart.h"
#include "rtl876x_pinmux.h"
#include "rtl876x_rcc.h"

#include "posix_port_internal.h"

/* rtl876x_alias.h maps legacy short field names (div/ovsr/parity/...), which
 * collide with the posix_uart_config_t members used below. */
#undef div
#undef ovsr
#undef parity
#undef stopBits
#undef wordLen

#define UART_DEV_PATH   "/dev/uart0"
#define UART_INST       UART1
#define UART_TX_PIN     P3_0
#define UART_RX_PIN     P3_1

typedef struct
{
    uint16_t div;
    uint16_t ovsr;
    uint16_t adj;
} uart_baud_t;

typedef struct
{
    uint32_t     hz;
    uart_baud_t  reg;
} uart_baud_entry_t;

/* From the SDK UART sample; the peripheral takes pre-divided register values. */
static const uart_baud_entry_t s_baud_table[] =
{
    {   9600u, {463u, 4u, 0u}    },
    {  19200u, {347u, 1u, 0u}    },
    { 115200u, { 29u, 7u, 0u}    },
    { 230400u, { 29u, 1u, 0u}    },
    { 256000u, { 11u, 9u, 0x084u}},
    { 384000u, {  7u, 9u, 0x3EFu}},
    { 460800u, {  6u, 9u, 0x0AAu}},
    { 921600u, {  3u, 9u, 0x0AAu}},
    {1000000u, {  4u, 5u, 0u}    },
    {2000000u, {  2u, 5u, 0u}    },
    {3000000u, {  1u, 8u, 0x292u}},
};

static bool s_ready;
static posix_uart_config_t s_cfg =
{
    .baudrate     = 115200u,
    .data_bits    = 8u,
    .parity       = 0u,
    .stop_bits    = 1u,
    .flow_control = 0u,
};

static const uart_baud_t *baud_lookup(uint32_t hz)
{
    for (size_t i = 0; i < sizeof(s_baud_table) / sizeof(s_baud_table[0]); i++)
    {
        if (s_baud_table[i].hz == hz)
        {
            return &s_baud_table[i].reg;
        }
    }
    return NULL;
}

static void uart_hw_init(void)
{
    if (s_ready)
    {
        return;
    }

    RCC_PeriphClockCmd(APBPeriph_UART1, APBPeriph_UART1_CLOCK, ENABLE);

    Pad_Config(UART_TX_PIN, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_DISABLE, PAD_OUT_HIGH);
    Pad_Config(UART_RX_PIN, PAD_PINMUX_MODE, PAD_IS_PWRON, PAD_PULL_UP,
               PAD_OUT_DISABLE, PAD_OUT_HIGH);
    Pinmux_Config(UART_TX_PIN, UART1_TX);
    Pinmux_Config(UART_RX_PIN, UART1_RX);

    const uart_baud_t *reg = baud_lookup(s_cfg.baudrate);
    if (reg == NULL)
    {
        reg = baud_lookup(115200u);
    }

    UART_InitTypeDef init;
    UART_StructInit(&init);
    init.UART_Div         = reg->div;
    init.UART_Ovsr        = reg->ovsr;
    init.UART_OvsrAdj     = reg->adj;
    init.UART_WordLen     = UART_WORD_LENGTH_8BIT;
    init.UART_StopBits    = UART_STOP_BITS_1;
    init.UART_Parity      = UART_PARITY_NO_PARTY;
    init.UART_HardwareFlowControl = UART_HW_FLOW_CTRL_DISABLE;
    init.UART_DmaEn       = UART_DMA_DISABLE;
    init.UART_TxDmaEn     = UART_DMA_DISABLE;
    init.UART_RxDmaEn     = UART_DMA_DISABLE;

    UART_Init(UART_INST, &init);

    s_ready = true;
}

static void *uart_open(void *drv_data, const char *path)
{
    (void)path;
    uart_hw_init();
    return drv_data;
}

static int uart_close(void *drv_data, void *file_priv)
{
    (void)drv_data;
    (void)file_priv;
    return POSIX_OK;
}

static posix_ssize_t uart_write(void *drv_data, void *file_priv,
                                const void *buf, size_t count)
{
    (void)drv_data;
    (void)file_priv;

    if ((buf == NULL) || (count == 0u))
    {
        return POSIX_ERR_INVAL;
    }
    UART_SendData(UART_INST, (const uint8_t *)buf, (uint16_t)count);
    return (posix_ssize_t)count;
}

static int uart_ioctl(void *drv_data, void *file_priv, unsigned long cmd, void *arg)
{
    (void)drv_data;
    (void)file_priv;

    switch (cmd)
    {
    case POSIX_UART_IOCTL_SET_CONFIG:
        {
            if (arg == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            const posix_uart_config_t *cfg = (const posix_uart_config_t *)arg;
            if ((cfg->data_bits != 8u) || (baud_lookup(cfg->baudrate) == NULL))
            {
                return POSIX_ERR_NOSUPP;
            }
            s_cfg = *cfg;
            if (s_ready)
            {
                UART_DeInit(UART_INST);
                s_ready = false;
                uart_hw_init();
            }
            return POSIX_OK;
        }

    case POSIX_UART_IOCTL_GET_CONFIG:
        if (arg == NULL)
        {
            return POSIX_ERR_INVAL;
        }
        *(posix_uart_config_t *)arg = s_cfg;
        return POSIX_OK;

    case POSIX_UART_IOCTL_TX_FLUSH:
        return POSIX_OK;   /* UART_SendData is blocking on this driver */

    default:
        return POSIX_ERR_NOSUPP;
    }
}

static const posix_driver_ops_t uart_ops =
{
    .open  = uart_open,
    .close = uart_close,
    .write = uart_write,
    .ioctl = uart_ioctl,
};

static char s_priv;
static bool s_registered;

void posix_port_uart_init(void)
{
    if (s_registered)
    {
        return;
    }
    if (posix_device_register(UART_DEV_PATH, &uart_ops, &s_priv) != POSIX_OK)
    {
        APP_PRINT_ERROR0("posix: uart device register failed");
        return;
    }
    s_registered = true;
}
