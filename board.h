/**
*********************************************************************************************************
*               Copyright(c) 2015, Realtek Semiconductor Corporation. All rights reserved.
*********************************************************************************************************
* @file      board.h
* @brief     Board and product configuration of the C18 screenless wristband.
*
* The RTL8762D SDK sources include this file directly.  This product has no
* display, no buttons and no touch input; the 6-axis sensor, battery gauge,
* charger and heart-rate sensor are the hardware on the board.
* *********************************************************************************************************
*/

#ifndef _BOARD_H_
#define _BOARD_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "rtl876x_pinmux.h"

/*============================================================================*
 *                        Product hardware profile
 *============================================================================*/
#define CONFIG_DLPS_EN                          1

#define FEATURE_GSENSOR                         1
#define FEATURE_BATTERY_DETECT                  1
#define FEATURE_MOTOR                           1
#define FEATURE_CHARGER                         1
#define FEATURE_HEART_RATE_SENSOR               1

#define FEATURE_DISPLAY                         0   /* screenless band */
#define FEATURE_INPUT                           0   /* no buttons */
#define TOUCH_GESTURE                           0   /* no touch */

/*============================================================================*
 *                              OTA Config
 *============================================================================*/
#define SUPPORT_NORMAL_OTA                          1
#define ENABLE_AUTO_BANK_SWITCH                     0
#define ENABLE_BANK_SWITCH_COPY_APP_DATA            1
#define F_BT_LE_5_0_SET_PHY_SUPPORT                 1
#define DFU_TEMP_BUFFER_SIZE                        2048
#define DFU_BUFFER_CHECK_ENABLE                     0x1
#define APP_PRIVACY_EN                              1

/*============================================================================*
 *                              DLPS Config
 *============================================================================*/
/* if use user define dlps enter/dlps exit callback function */
#define USE_USER_DEFINE_DLPS_EXIT_CB                1
#define USE_USER_DEFINE_DLPS_ENTER_CB               1

/* if use any peripherals below, #define it 1 */

#define USE_I2C0_DLPS               1   /* LSM6DSO 6-axis */
#define USE_I2C1_DLPS               1   /* VC930x heart rate */
#define USE_TIM_DLPS                1
#define USE_QDECODER_DLPS           0
#define USE_IR_DLPS                 0
#define USE_RTC_DLPS                1
#define USE_ADC_DLPS                1   /* battery gauge / charger detect */
#define USE_SPI0_DLPS               1
#define USE_SPI1_DLPS               1
#define USE_SPI2W_DLPS              0
#define USE_KEYSCAN_DLPS            0
#define USE_DMIC_DLPS               0
#define USE_GPIO_DLPS               1
#define USE_PWM0_DLPS               0
#define USE_PWM1_DLPS               0
#define USE_PWM2_DLPS               1   /* motor PWM */
#define USE_PWM3_DLPS               0
#define USE_IF8080_DLPS             0   /* screenless band */
#define USE_LCD_DLPS                0   /* screenless band */
#define USE_UART0_DLPS              1   /* LOG + UART download (P3_0) */
#define USE_UART1_DLPS              1
#define USE_LOG_UART2_DLPS          0

#define USE_GDMACHANNEL0_DLPS       0
#define USE_GDMACHANNEL1_DLPS       0
#define USE_GDMACHANNEL2_DLPS       0
#define USE_GDMACHANNEL3_DLPS       0
#define USE_GDMACHANNEL4_DLPS       0
#define USE_GDMACHANNEL5_DLPS       0
#define USE_GDMACHANNEL6_DLPS       0
#define USE_GDMA_DLPS               (USE_GDMACHANNEL0_DLPS | USE_GDMACHANNEL1_DLPS | USE_GDMACHANNEL2_DLPS\
                                     | USE_GDMACHANNEL3_DLPS | USE_GDMACHANNEL4_DLPS | USE_GDMACHANNEL5_DLPS\
                                     | USE_GDMACHANNEL6_DLPS)

/* do not modify USE_IO_DRIVER_DLPS macro */
#define USE_IO_DRIVER_DLPS          (USE_ADC_DLPS | USE_DMIC_DLPS | USE_GPIO_DLPS\
                                     | USE_I2C0_DLPS | USE_I2C1_DLPS | USE_IR_DLPS\
                                     | USE_KEYSCAN_DLPS| USE_PWM0_DLPS | USE_PWM1_DLPS\
                                     | USE_PWM2_DLPS | USE_PWM3_DLPS | USE_QDECODER_DLPS\
                                     | USE_RTC_DLPS | USE_SPI0_DLPS | USE_SPI1_DLPS\
                                     | USE_SPI2W_DLPS | USE_TIM_DLPS | USE_UART0_DLPS\
                                     | USE_UART1_DLPS | USE_LOG_UART2_DLPS | USE_GDMA_DLPS\
                                     |USE_USER_DEFINE_DLPS_ENTER_CB\
                                     |USE_USER_DEFINE_DLPS_EXIT_CB\
                                     |USE_LCD_DLPS)

#ifdef __cplusplus
}
#endif

#endif /* _BOARD_H_ */
