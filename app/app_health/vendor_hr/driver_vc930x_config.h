/**********************************************************************************************
 * @Copyright(c) 2026, Chengdu vcaresensor Microelectronics Corporation. All rights reserved.
 * @Author: Tse
 * @Date: 2026-04-27 17:56:40
 * @LastEditTime: 2026-10-22 10:00:46
 * @LastEditors: Tse
 * @Description: 
 **********************************************************************************************/
#ifndef __DRIVER_VC930x_CONFIG_H__
#define __DRIVER_VC930x_CONFIG_H__

#define VC930x_VERSION "drv930xV1.14 "

#define VC930x_MAJOR_CHIPID (0x2B)
#define VC930x_MINOR_CHIPID (0x30)


/* 修改配置前，需要确认实际应用中fifo中断间隔，通道采样信息，采样频率，来评估分配的空间是否够用，避免丢失数据 */
#define VC930x_SIGSAMPLE_NUM (150) /* 所有的sig采样存储个数：sig_ppg+sig_bio */
#define VC930x_STASAMPLE_NUM (50)  /* 所有的sta采样存储个数：sta_ppg+sta_bio */
#define VC930x_SIG_BUFFER_SIZE (VC930x_SIGSAMPLE_NUM)
#define VC930x_STA_BUFFER_SIZE (VC930x_STASAMPLE_NUM)
#define VC930x_PPI_BUFFER_SIZE (VC930x_SIGSAMPLE_NUM*2) /* slot-res/cur=2bytes */

#define VC930x_LIMIT_FIFO_EN  (0)
#define VC930x_LIMIT_MAX_SIZE (16)

#define VC930x_TRIGGER_BY_TIMER (0)

/* 时钟手动配置 */
#define VC930x_RCOSC_MANUAL_EN (0)
#define VC930x_RCOSC_MANUAL_AIMFREQ_MAX (20050)
#define VC930x_RCOSC_MANUAL_AIMFREQ_MIN (19950)
#define VC930x_RCOSC_MANUAL_DEVIATION   (5)
/* 自动时钟时校验tick准确性，VC930x_RCOSC_MANUAL_EN==0,且需要提供cputick */
#define VC930x_RCOSC_AUTO_CHECK_EN (1)

#define VC930x_ADAPT_PPI_EN (1)

/* 默认佩戴状态，首次上电或者驱动数据中状态未知时状态 */
#define VC930x_WEAR_INIT_STATUS ( VCARE_WEAR_STATUS_HOLD )
#define VC930x_WEAR_ALGO_ENABLE (1)



#endif // !__DRIVER_VC930x_CONFIG_H__




