/**********************************************************************************************
 * @Copyright(c) 2025, Chengdu vcaresensor Microelectronics Corporation. All rights reserved.
 * @Author: Tse
 * @Date: 2026-04-27 17:49:58
 * @LastEditTime: 2026-06-23 13:57:38
 * @LastEditors: Tse
 * @Description: 
 **********************************************************************************************/
#ifndef __DRIVER_VC930x_WEAR_H__
#define __DRIVER_VC930x_WEAR_H__
#include "driver_vc930x_common.h"
/* 佩戴检测配置 */
#define VC930x_CFG_WEAR_IRS_HOLD_CNT (1)
#define VC930x_CFG_WEAR_IRS_DROP_CNT (3)

int driver_vc930x_wear_init( VC930xDriver *pdrv, const VC930xWearConfig *wear_config );
int driver_vc930x_wear_status( VC930xDriver *pdrv );



#endif // !__DRIVER_VC930x_WEAR_H__


