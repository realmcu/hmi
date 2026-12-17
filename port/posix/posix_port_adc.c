/*
 * POSIX ADC device (/dev/adc0) on the RTL8762D ADC peripheral.
 *
 * One-shot polling only: every READ_CHANNEL request re-programs the schedule
 * table for the requested channel and waits for the conversion-done flag.
 * Channels map to P2_0..P2_7, matching the EVB wiring.
 */
#include <stdbool.h>
#include <stdint.h>

#include <trace.h>

#include "posix.h"
#include "ioctls/posix_ioctl_adc.h"
#include "posix_port_adc.h"
#include "rtl876x_adc.h"
#include "rtl876x_pinmux.h"
#include "rtl876x_rcc.h"

#include "posix_port_internal.h"

#define ADC_DEV_PATH        "/dev/adc0"
#define ADC_CH_MAX          8
#define ADC_POLL_GUARD      2000000u

static const uint8_t s_adc_pin[ADC_CH_MAX] =
{
    P2_0, P2_1, P2_2, P2_3, P2_4, P2_5, P2_6, P2_7
};

static bool     s_ready;
static int      s_channel = -1;
static posix_adc_config_t s_cfg =
{
    .resolution     = 12u,
    .reference      = POSIX_ADC_REF_VDDA,
    .sample_rate_hz = 0u,
};

static void adc_hw_init(void)
{
    if (s_ready)
    {
        return;
    }

    RCC_PeriphClockCmd(APBPeriph_ADC, APBPeriph_ADC_CLOCK, ENABLE);
    if (!ADC_CalibrationInit())
    {
        APP_PRINT_WARN0("posix: ADC calibration failed");
    }
    s_ready = true;
}

static int adc_select(int channel)
{
    if ((channel < 0) || (channel >= ADC_CH_MAX))
    {
        return POSIX_ERR_INVAL;
    }
    if (channel == s_channel)
    {
        return POSIX_OK;
    }

    Pad_Config(s_adc_pin[channel], PAD_SW_MODE, PAD_IS_PWRON, PAD_PULL_NONE,
               PAD_OUT_DISABLE, PAD_OUT_LOW);

    ADC_InitTypeDef init;
    ADC_StructInit(&init);
    init.ADC_SampleTime = 255u;
    for (uint8_t i = 0u; i < 16u; i++)
    {
        init.ADC_SchIndex[i] = EXT_SINGLE_ENDED(channel);
    }
    init.ADC_Bitmap          = 0xFFFFu;
    init.ADC_PowerAlwaysOnEn = ADC_POWER_ALWAYS_ON_ENABLE;

    ADC_Init(ADC, &init);
    ADC_INTConfig(ADC, ADC_INT_ONE_SHOT_DONE, ENABLE);
    ADC_Cmd(ADC, ADC_ONE_SHOT_MODE, ENABLE);

    s_channel = channel;
    return POSIX_OK;
}

static int adc_read_raw(int channel, bool bypass, uint32_t *out)
{
    int rc = adc_select(channel);
    if (rc != POSIX_OK)
    {
        return rc;
    }

    ADC_BypassCmd((uint8_t)channel, bypass ? ENABLE : DISABLE);

    /* Re-arm the one-shot: disabling and enabling starts a fresh conversion. */
    ADC_ClearINTPendingBit(ADC, ADC_INT_ONE_SHOT_DONE);
    ADC_Cmd(ADC, ADC_ONE_SHOT_MODE, DISABLE);
    ADC_Cmd(ADC, ADC_ONE_SHOT_MODE, ENABLE);

    uint32_t guard = 0u;
    while (ADC_GetINTStatus(ADC, ADC_INT_ONE_SHOT_DONE) == RESET)
    {
        if (++guard > ADC_POLL_GUARD)
        {
            return POSIX_ERR_TIMEOUT;
        }
    }
    ADC_ClearINTPendingBit(ADC, ADC_INT_ONE_SHOT_DONE);

    *out = ADC_ReadRawData(ADC, 0u);
    if (bypass)
    {
        ADC_BypassCmd((uint8_t)channel, DISABLE);
    }
    return POSIX_OK;
}

static void *adc_open(void *drv_data, const char *path)
{
    (void)path;
    adc_hw_init();
    return drv_data;
}

static int adc_close(void *drv_data, void *file_priv)
{
    (void)drv_data;
    (void)file_priv;
    return POSIX_OK;
}

static int adc_ioctl(void *drv_data, void *file_priv, unsigned long cmd, void *arg)
{
    (void)drv_data;
    (void)file_priv;

    switch (cmd)
    {
    case POSIX_ADC_IOCTL_SET_CONFIG:
        {
            const posix_adc_config_t *cfg = (const posix_adc_config_t *)arg;
            if (cfg == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            s_cfg = *cfg;
            return POSIX_OK;
        }

    case POSIX_ADC_IOCTL_GET_CONFIG:
        {
            if (arg == NULL)
            {
                return POSIX_ERR_INVAL;
            }
            *(posix_adc_config_t *)arg = s_cfg;
            return POSIX_OK;
        }

    case POSIX_ADC_IOCTL_READ_CHANNEL:
    case POSIX_ADC_IOCTL_READ_CHANNEL_MV:
        {
            int *channel = (int *)arg;
            if (channel == NULL)
            {
                return POSIX_ERR_INVAL;
            }

            uint32_t raw = 0u;
            int rc = adc_read_raw(*channel, false, &raw);
            if (rc != POSIX_OK)
            {
                return rc;
            }

            if (cmd == POSIX_ADC_IOCTL_READ_CHANNEL)
            {
                *channel = (int)raw;
                return (int)raw;
            }

            ADC_ErrorStatus err = NO_ERROR;
            const float mv = ADC_GetVoltage(DIVIDE_SINGLE_MODE, (int32_t)raw, &err);
            if (err < 0)
            {
                return POSIX_ERR_INVAL;
            }
            *channel = (int)mv;
            return (int)mv;
        }

    case POSIX_ADC_IOCTL_READ_CHANNEL_BYPASS_MV:
        {
            int *channel = (int *)arg;
            if (channel == NULL)
            {
                return POSIX_ERR_INVAL;
            }

            uint32_t raw = 0u;
            int rc = adc_read_raw(*channel, true, &raw);
            if (rc != POSIX_OK)
            {
                return rc;
            }

            ADC_ErrorStatus err = NO_ERROR;
            const float mv = ADC_GetVoltage(BYPASS_SINGLE_MODE, (int32_t)raw, &err);
            if (err < 0)
            {
                return POSIX_ERR_INVAL;
            }
            *channel = (int)mv;
            return (int)mv;
        }

    default:
        return POSIX_ERR_NOSUPP;
    }
}

static const posix_driver_ops_t adc_ops =
{
    .open  = adc_open,
    .close = adc_close,
    .ioctl = adc_ioctl,
};

static char s_adc_priv;
static bool s_registered;

void posix_port_adc_init(void)
{
    if (s_registered)
    {
        return;
    }
    if (posix_device_register(ADC_DEV_PATH, &adc_ops, &s_adc_priv) != POSIX_OK)
    {
        APP_PRINT_ERROR0("posix: adc device register failed");
        return;
    }
    s_registered = true;
}
