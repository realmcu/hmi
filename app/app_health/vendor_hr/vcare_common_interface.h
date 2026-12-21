/**********************************************************************************************
 * @Copyright(c) 2025, Chengdu vcaresensor Microelectronics Corporation. All rights reserved.
 * @Author: Tse
 * @Date: 2026-04-27 17:49:58
 * @LastEditTime: 2026-07-29 16:34:11
 * @LastEditors: Tse
 * @Description: 
 **********************************************************************************************/
#ifndef __VCARE_COMMON_TYPEDEF_H__
#define __VCARE_COMMON_TYPEDEF_H__

#ifndef NULL
#define NULL ((void *)0)
#endif

#ifndef ALIGNED
#if defined(__GNUC__) || defined(__clang__)
  #define ALIGNED(N) __attribute__((aligned(N)))
#elif defined(__CC_ARM)
  #define ALIGNED(N) __align(N)
#elif defined(__ICCARM__)
  #define ALIGNED(N) _Pragma("data_alignment=N")
#else
  #pragma message("ALIGNED: unknown compiler, alignment disabled")
  #define ALIGNED(N)
#endif
#endif

#ifndef VCARE_STATIC_ASSERT
#define VCARE_STATIC_ASSERT_JOIN_(a, b) a##b
#define VCARE_STATIC_ASSERT_JOIN(a, b) VCARE_STATIC_ASSERT_JOIN_(a, b)

#if defined(__cplusplus) && (__cplusplus >= 201103L)
  #define VCARE_STATIC_ASSERT(cond, msg) static_assert(cond, msg)
#elif defined(__STDC_VERSION__) && (__STDC_VERSION__ >= 201112L)
  #define VCARE_STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#else
  #define VCARE_STATIC_ASSERT(cond, msg) \
      typedef char VCARE_STATIC_ASSERT_JOIN(vcare_static_assert_, __LINE__)[(cond) ? 1 : -1]
#endif
#endif

#ifndef ARRAY_SIZE
#define ARRAY_SIZE(ary) (sizeof(ary)/sizeof((ary)[0]))
#endif

#ifndef VCARE_ABS_MAX
#define VCARE_ABS_MAX(a, b, max) (((a) > (b)) ? ((a) - (b)) : (max + (a) - (b)))
#endif
#ifndef VCARE_ABS
#define VCARE_ABS(a, b) (((a) > (b)) ? ((a) - (b)) : ((b) - (a)))
#endif

#ifndef VCARE_BIT
#define VCARE_BIT(n) (1<<(n))
#endif
#ifndef VCARE_GET_BIT
#define VCARE_GET_BIT(data,n) ( ((data)>>(n))&0x01)
#endif

#ifndef VCARE_CONTAINER_OF
#define VCARE_OFFSETOF(type, member)  ((unsigned long)&(((type *)0)->member))
#define VCARE_CONTAINER_OF(ptr, type, member) ({              \
    const typeof(((type *)0)->member) *__mptr = (ptr);      \
    (type *)((char *)__mptr - VCARE_OFFSETOF(type, member));   \
})
#endif

void *VCARE_MEMSET(void *dest, int set, unsigned int n);
void *VCARE_MEMCPY(void *dest, void *src, unsigned int n);
unsigned int VCARE_GET_U32(unsigned char *buf, unsigned char numOfBytes);
unsigned int VCARE_TAKE_U32(unsigned char **pp, unsigned char numOfBytes);
int VCARE_TAKE_S32( unsigned char **pp, unsigned char numOfBytes);
void VCARE_PUT_U32(unsigned char **pp, unsigned int udata32, unsigned char numOfBytes);
/********************************异常对照信息*************************/
#define DRV_ERR_NONE (0)   /* 无异常 */
#define DRV_ERR_I2C (1)    /* IIC操作异常 */
#define DRV_ERR_STATUS (2) /* 状态异常 */
#define DRV_ERR_PARAM (3)  /* 参数异常 */
#define DRV_ERR_CALC (4)   /* 运算异常 */
#define DRV_ERR_FIFOCK (5) /* fifo数据获取异常 */
#define DRV_ERR_OVLD (6)   /* LED 过载异常 */
#define DRV_ERR_LIMIT (7)  /* 阈值异常 */
#define DRV_ERR_BIOTHH (8)  /* 阈值异常 */
#define DRV_ERR_MEMORY (9)  /* 内存溢出 */

#define VCARE_RET_INIT(err) (err << 0)
#define VCARE_RET_READ(err) (err << 4)
#define VCARE_RET_OSCC(err) (err << 8)
#define VCARE_RET_ADPT(err) (err << 12)
#define VCARE_RET_FIFO(err) (err << 16)
#define VCARE_RET_BIOC(err) (err << 20)
#define VCARE_RET_WEAR(err) (err << 24)

#define VCARE_RET_RSVD(err) (err << 28) /* 保留位：[28:31] */


typedef enum
{
    VCARE_PPGMODE_HR0=0,
    VCARE_PPGMODE_HR1,
    VCARE_PPGMODE_HRSPO2,
    VCARE_PPGMODE_HRV,
    VCARE_PPGMODE_WEAR,
    VCARE_PPGMODE_FAT,
}VCARE_PPGMODE;

typedef enum
{
    VCARE_ALGO_TYPE_HR=0,
    VCARE_ALGO_TYPE_SPO2,
    VCARE_ALGO_TYPE_HRV,
    VCARE_ALGO_TYPE_STRESS,
    VCARE_ALGO_TYPE_BREATH,
    VCARE_ALGO_TYPE_BLOODP,
    VCARE_ALGO_TYPE_ECG,
    VCARE_ALGO_NUMB_MAX,
}VCARE_ALGOTYPE;

typedef enum
{
    VCARE_WEAR_STATUS_NONE=0,
    VCARE_WEAR_STATUS_HOLD,
    VCARE_WEAR_STATUS_DROP,
}VCARE_WEAR;

typedef struct 
{
    unsigned char regAddr;
    unsigned char regData;
}VcareReg;

#define ALGO_SLOT_LEDGRN (1<<4)
#define ALGO_SLOT_LEDRED (1<<5)
#define ALGO_SLOT_LEDIRS (1<<6)
#define ALGO_SLOT_LEDxxx (1<<7)
#define ALGO_SLOT_SIGIDX(algSlot) ((algSlot)&0x0f)

#define ALGO_SLOTPPG_INDEX (0) /* slot ppg=0~3 */
#define ALGO_SLOTBIO_INDEX (4) /* slot bio=4~5 */
typedef struct 
{
    unsigned char  algoType; /* support algo type. ALGO_HR,ALGO_SPO2.... */
    unsigned char  algoChxN; /* need number of PPG channels */
    unsigned char  algoSlot[6]; /* [7:4]~led, [3:0]~slot_idx:::: support slot number max = 6, slot[0-3]=sigppg, slot[4-5]=sigbio */
}VcareAlgo;

typedef struct
{
    unsigned char mode;
    unsigned char chipId;
    unsigned char versId;

    const VcareReg  *reg_config;
    unsigned short   reg_length;
    const VcareAlgo *alg_config;
    unsigned short   alg_length;
    const unsigned char *drv_config;
    unsigned short   drv_length;

}VareConfig;

typedef struct
{
	short int x;
	short int y;
	short int z;
}GsensorData;



#endif // !__VCARE_COMMON_TYPEDEF_H__


