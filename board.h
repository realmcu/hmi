/**
*********************************************************************************************************
*               Copyright(c) 2015, Realtek Semiconductor Corporation. All rights reserved.
*********************************************************************************************************
* @file      board.h
* @brief
* @details
* @author
* @date
* @version
* *********************************************************************************************************
*/


#ifndef _BOARD_H_
#define _BOARD_H_

#ifdef __cplusplus
extern "C" {
#endif

#include "rtl876x_pinmux.h"

#define CONFIG_DLPS_EN                          1
#define FEATURE_GSENSOR                         1
#define FEATURE_DISPLAY                         1
#define FEATURE_INTERACTION                     1
#define FEATURE_BATTERY_DETECT                  1
#define FEATURE_MOTOR                           1
#define FEATURE_CHARGER                         1
#define FEATURE_INPUT                           1
#define FEATURE_HEART_RATE_SENSOR               1
#define FEATURE_GSENSOR_ALGORITHM               1
#define FEATURE_AIRSYNC                         0
#define FEATURE_HID                             0
#define FEATURE_VOICE                           0
#define SUPPORT_SILENT_OTA                      1
#define TOUCH_GESTURE                           1
#define FEATURE_8763BF                          1
/*to be merge with button interaction*/
#define SERVICE_NUM                             4
#define APP_PRIVACY_EN                          1
#define FEATURE_PSRAM                           1

#define BLE_AUTO_TEST                           0
/*============================================================================*
 *                              OTA Config
 *============================================================================*/
#define SUPPORT_NORMAL_OTA                          1
#define ENABLE_AUTO_BANK_SWITCH                     0 //for qc test
#define ENABLE_BANK_SWITCH_COPY_APP_DATA            1
#define ENABLE_SLAVE_REQUEST_UPDATE_COON_PARA       0
#define F_BT_LE_5_0_SET_PHY_SUPPORT                 1
#define SUPPORT_OTA_PROTOCOL_TYPE_CHARACTERISTIC    1

extern uint8_t g_ota_mode;
#define DFU_TEMP_BUFFER_SIZE                        2048
#define DFU_BUFFER_CHECK_ENABLE                     0x1//(g_ota_mode & 0x1)


#if (ENABLE_SLAVE_REQUEST_UPDATE_COON_PARA ==1)
/*interval 1.25ms/step,    supervision_timeout 10ms/step*/
#define CONNECT_INTERVAL_MIN                        0x6  /* (7.5ms) */
#define CONNECT_INTERVAL_MAX                        0x6  /* (7.5ms) */
#define CONNECT_LATENCY                             0x0
#define SUPERVISION_TIMEOUT                         1000 /* (10s) */
#endif
/*============================================================================*/


/* if use user define dlps enter/dlps exit callback function */
#define USE_USER_DEFINE_DLPS_EXIT_CB      1
#define USE_USER_DEFINE_DLPS_ENTER_CB     1

/* if use any peripherals below, #define it 1 */

#define USE_I2C0_DLPS               0
#define USE_I2C1_DLPS               1
#define USE_TIM_DLPS                1
#define USE_QDECODER_DLPS           0
#define USE_IR_DLPS                 0
#define USE_RTC_DLPS                1
#define USE_ADC_DLPS                1
#define USE_SPI0_DLPS               0
#define USE_SPI1_DLPS               1
#define USE_SPI2W_DLPS              0
#define USE_KEYSCAN_DLPS            0
#define USE_DMIC_DLPS               0
#define USE_GPIO_DLPS               1
#define USE_PWM0_DLPS               0
#define USE_PWM1_DLPS               0
#define USE_PWM2_DLPS               1
#define USE_PWM3_DLPS               0
#define USE_IF8080_DLPS             1
#define USE_UART0_DLPS              1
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

#endif  /* _BOARD_H_ */

