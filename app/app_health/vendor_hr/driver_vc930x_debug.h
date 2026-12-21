/**********************************************************************************************
 * @Copyright(c) 2026, Chengdu vcaresensor Microelectronics Corporation. All rights reserved.
 * @Author: Tse
 * @Date: 2026-04-28 11:06:28
 * @LastEditTime: 2026-10-17 15:33:28
 * @LastEditors: Tse
 * @Description: 
 **********************************************************************************************/
#ifndef __DRIVER_VC930x_DEBUG__H__
#define __DRIVER_VC930x_DEBUG__H__

extern int (*g_vc930xPrintf)(const char *, ...);
extern int (*g_vc930xSnPrintf)(char *str, unsigned int size, const char *format, ...);
extern int (*g_vc930xPutString)(char *str );
/***************************************************************************
 * DEBUG CONFIG 
****************************************************************************/
/* Log System Selection */
#define VCARE_DEBUG_NONE (0)
#define VCARE_DEBUG_STD_PRINTF (1)  /* printf */
#define VCARE_DEBUG_NON_STDLOG (2)  /* snprintf + put_string */
#define VCARE_DEMO_DEBUG_SEL ( VCARE_DEBUG_STD_PRINTF )
/******************************************************************************* 
 * DEBUG CONFIG INFORMATION
********************************************************************************/
#if (VCARE_DEBUG_NONE==VCARE_DEMO_DEBUG_SEL)
#define DRV_VC930x_LOG(...)
#define DRV_VC930x_ERR(...)
#elif (VCARE_DEBUG_STD_PRINTF==VCARE_DEMO_DEBUG_SEL || VCARE_DEBUG_NON_STDLOG==VCARE_DEMO_DEBUG_SEL)
#define VC930x_DRV_LOG_MAX (128)
#define DRV_VC930x_LOG(...)  do{\
                                if( g_vc930xSnPrintf && g_vc930xPutString )\
                                {\
                                    char drv_log[VC930x_DRV_LOG_MAX] = {0};\
                                    g_vc930xSnPrintf(drv_log, VC930x_DRV_LOG_MAX, "[DRV930x_LOG]:"__VA_ARGS__);\
                                    g_vc930xPutString( drv_log );\
                                }\
                                if( g_vc930xPrintf ) g_vc930xPrintf("[DRV930x_LOG]:"__VA_ARGS__);\
                            } while(0)
#define DRV_VC930x_ERR(...)  do{\
                                if( g_vc930xSnPrintf && g_vc930xPutString )\
                                {\
                                    char drv_log[VC930x_DRV_LOG_MAX] = {0};\
                                    g_vc930xSnPrintf(drv_log, VC930x_DRV_LOG_MAX, "[DRV930x_ERR]:"__VA_ARGS__);\
                                    g_vc930xPutString( drv_log );\
                                }\
                                if( g_vc930xPrintf ) g_vc930xPrintf("[DRV930x_ERR]:"__VA_ARGS__);\
                            } while(0)
#endif

#endif // !__DRIVER_VC930x_DEBUG__H__

