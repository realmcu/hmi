/**********************************************************************************************
 * @Copyright(c) 2026, Chengdu vcaresensor Microelectronics Corporation. All rights reserved.
 * @Author: Tse
 * @Date: 2026-04-28 11:06:28
 * @LastEditTime: 2026-09-22 16:10:21
 * @LastEditors: Tse
 * @Description: 
 **********************************************************************************************/
#ifndef __DRIVER_VC930x_COMMON_H__
#define __DRIVER_VC930x_COMMON_H__

#include "vcare_common_interface.h"

/* 固定参数 */
#define VC930x_PPGSLOT_MAX (4)
#define VC930x_BIOSLOT_MAX (2)

/* ppg point information */
#define VC930x_ADAPT_PPI_SET(data)  (0x80|(data))
#define VC930x_ADAPT_PPI_GET(data)  (0x7F&(data))

extern int (*g_vc930xPrintf)(const char *, ...);
extern int (*g_vc930xSnPrintf)(char *str, unsigned int size, const char *format, ...);
extern int (*g_vc930xPutString)(char *str );

extern int (*g_vc930xWrite)( unsigned char reg_addr, unsigned char *pdata, unsigned short size);
extern int (*g_vc930xRead)( unsigned char reg_addr, unsigned char *pdata, unsigned short size);
extern unsigned int (*g_vc930x_get_cputick)(void);

#define VC930x_Get_CpuTick() if(g_vc930x_get_cputick)g_vc930x_get_cputick()
#define VC930x_Write(reg, pdata, size) g_vc930xWrite( reg, pdata, size )
#define VC930x_Read(reg, pdata, size) g_vc930xRead( reg, pdata, size )

/////////////////////////////////////
//驱动参数数据解析
#define VC930x_DRV_ADAPT_CONFIG (0x01)
#define VC930x_DRV_WEAR_CONFIG  (0x02)

typedef struct
{
    unsigned int  config_type;
    /* 初始阈值-窄阈值 */
    unsigned char env_init_thH:4;
    unsigned char env_init_thL:4;
    unsigned char ppg_init_thH:4;
    unsigned char ppg_init_thL:4;
    unsigned char ppg_deenv_init_thH:4;
    unsigned char ppg_deenv_init_thL:4;
    /* 动态阈值-宽阈值 */
    unsigned char env_dync_thH:4;
    unsigned char env_dync_thL:4;
    unsigned char ppg_dync_thH:4;
    unsigned char ppg_dync_thL:4;
    unsigned char ppg_deenv_dync_thH:4;
    unsigned char ppg_deenv_dync_thL:4;

    /* slot_idx ~ bit_idx */
    unsigned char allow_res; //这几个按位修改
    unsigned char allow_cur;
    unsigned char allow_snr;
    /* 统一的上下限阈值，不允许在范围外 */
    unsigned char res_max;
    unsigned char res_min;
    unsigned char cur_max;
    unsigned char cur_min;
    unsigned char curstep_max; /* 电流最大步长 */
    unsigned char curstep_min; /* 电流最小步长 */
    unsigned char curstep_dft; /* 电流默认步长 */
    unsigned char resstep_dft; /* 电阻调整步长 */
    unsigned char ressync_flg[4]; /* 电阻同步信息, 0无效 */
    unsigned char snrkeep_res[4]; /* snr触发限制电阻 */    

}VC930xAdaptConfig;

typedef struct
{
    unsigned int  config_type;

    unsigned char drop_fifo_div;
    /* wear switch */
    unsigned char allow_wear_irs:1;
    unsigned char allow_wear_bio:1;
    unsigned char allow_wear_acc:1;
    unsigned char allow_wear_alg:1;
    unsigned char reserved:3;
    unsigned char allow_wear_switch:1; /* 总开关 */

    unsigned char acc_actv_thh;
    unsigned char bio_drop_thh;
    unsigned char bio_hold_thh;
    unsigned int  irs_drop_thh;
    unsigned int  irs_hold_thh;

}VC930xWearConfig;

typedef struct
{
    unsigned char status;
    unsigned char reason;
    unsigned char slotReason[VC930x_PPGSLOT_MAX];

    unsigned short fifoWrIdx;
    unsigned short fifoIdx1;
    unsigned short fifoIdx2;

    unsigned short oscCalVal;
    unsigned short oscTick1;
    unsigned short oscTick2;
    
}VC930xStatusInfo;

typedef struct
{
    unsigned char clk_param_valid;
    /* init param */
    unsigned char deviation; /* allow rcosc  */
    unsigned short clk_calc_gap;
    unsigned int cputick_max;
    unsigned int cputick_freq;
    unsigned int osc_freq_max;
    unsigned int osc_freq_min;
    /*  */
    unsigned int   osc_tick[6];
    unsigned int   cpu_tick[6];
    unsigned short calc_freq;  /* calc real frequency */
    unsigned char  calc_count;
    unsigned char  calc_rcosc; /* calc finished result rcosc config */
    unsigned char  calc_osc_min;
    unsigned char  calc_osc_mid;
    unsigned char  calc_osc_max;
    unsigned char  calc_status; /* calc frequency status */
    unsigned char  calc_finished;/* calc finished flag */
    
}VC930xWorkClk;

typedef struct
{
    /* 工作参数 */
    unsigned char roType:2;
    unsigned char fifoType:2;
    unsigned char reserved:1;
    unsigned char infifo:1;
    unsigned char fws:1; //
    unsigned char en:1;

    unsigned char cur;
    unsigned char res;
    unsigned char ovsp;
    unsigned short env_cancel;
    unsigned short dc_cancel;
    unsigned short krf;
    /* 增益系统参数 */
    /* 0/1/2-rsh/rct/csh */
    unsigned char rxlmode; //低增益模式 
    unsigned char rshtime; //低增益时间,只有在rsh模式下才会生效

    /* 调整相关参数 */
    unsigned char adapt_status; /* 通道是否调整完成，退保和 */
    unsigned char run_status;   /* 本次处理执行状态 */
    unsigned char allow_cur; /* 通道是否支持调整 */
    unsigned char allow_res;
    unsigned char allow_snr;
    unsigned char snr_keep_res;
    
    unsigned char cur_step; /* 调整步长 */
    unsigned char res_step;
    unsigned char res_max;  /* 调整限制 */
    unsigned char res_min;
    unsigned char cur_max;
    unsigned char cur_min;

    unsigned char res_sync; /* 多通道同步标识 */
    unsigned char snr_ovsp; /* 初始ovsp,snr时使用 */
    unsigned char snr_flag; /* 本次执行flag */
    unsigned char adapt_dir;
    unsigned char adapt_dir_last;
    
    /* 点采样参数 */
    unsigned char fifo_ppi_size;
    unsigned char *fifo_cur_buff;
    unsigned char *fifo_res_buff;

    unsigned int *data_addr; /* 分配的存储空间起始地址,读取fifo之前，需要更新 */
    unsigned char buf_size;  /* memsize = buf_size*sizeof(unsigned int) */
    unsigned char buf_base;   /* 整体存储空间中的的起始偏移 */
    unsigned char buf_indx;   //
    unsigned char ppg_num;

    unsigned char ppg_adjdir;
    unsigned char ppg_adjval;
    unsigned int ppg_adapt_data; /* adapt fifo data */
    unsigned int ppg_read_data;  /* readonly data */
    unsigned int ppg_fifo_data;  /* last fifo data */

}VC930xPPGSlot;

typedef struct
{
    /* config */
    unsigned char en:1;
    unsigned char fws:1;
    unsigned char infifo:1;
    /* flag.mark */
    unsigned char need_adapt_flag:1;
    unsigned char finished_flag:1;
    unsigned char config_valid_flag:1;
    unsigned char wearabs_valid_flag:1;
    unsigned char reserved_flag:1;
    
    unsigned char bit_num; /* bit_num=9+N, 注意：该参数只用于RO_BIO数据的计算，RO数据中高位对齐24bit */
    /* 适配数据 */
    unsigned char  set_capdir;
    unsigned short set_capval;
    unsigned short set_cap_max;
    unsigned short set_cap_min;

    /* 测试记录得到最合适得值 */
    unsigned int   set_aimbio; /* 目标基值 */
    unsigned char  best_end_flg; /* 记录结束状态，0-正在查找，1-二分法max值，2-二分法min值, 3-查找完成， 4-数据已保存 */
    unsigned char  best_cap_dir;
    unsigned short best_cap_val;
    unsigned int   best_bio_dif;
    unsigned int   best_bio_val; /* 最佳值，也就是基值,其中保存的是22位对齐 */
    unsigned int   best_bio_abs;

    unsigned int *data_addr;
    unsigned char buf_size;
    unsigned char buf_base;
    unsigned char buf_indx;
    unsigned char bio_num;
    unsigned int bio_read_data;
    unsigned int bio_fifo_data; /* last fifo data */
    /* ABS=abs(best_bio_val-bio_read_data) */
    unsigned int   bio_abs_data;

}VC930xBIOSlot;

typedef struct
{
    unsigned char wear_need_reinit;
    unsigned char wear_status;
    unsigned char wear_status_last;
    unsigned char irs_hold_cnt;
    unsigned char irs_drop_cnt;

    unsigned char wear_irs_status;
    unsigned char wear_bio_status;
    unsigned char wear_acc_status;
    unsigned char wear_alg_status;
    
    unsigned int stappg_data[VC930x_PPGSLOT_MAX];
    unsigned int stabio_data[VC930x_BIOSLOT_MAX];
    
}VC930xWear;

typedef struct
{
    unsigned char mode;
    unsigned char bytimer;
    VC930xStatusInfo    information;

    unsigned char  osc_type;
    unsigned char  osc_manual;
    unsigned char  osc_LPM;
    unsigned char  osc_value; /* result */
    VC930xWorkClk     clock;

    unsigned char event;
    unsigned short ppg_div;
    unsigned char  wear_div;
    unsigned char  fifo_div;

    /* sig_thh */
    unsigned char thh_status; /* 0-initThh, 1-dyncThh */
    unsigned char env_thH:4;
    unsigned char env_thL:4;
    unsigned char ppg_thH:4;
    unsigned char ppg_thL:4;
    unsigned char ppg_deenv_thH:4;
    unsigned char ppg_deenv_thL:4;
    const VC930xAdaptConfig *adapt_config;
    /* wear info */
    VC930xWear wear_info;
    const VC930xWearConfig *wear_config;

    unsigned short fifo_read_addr;
    unsigned short fifo_store_len;
    unsigned char  fifo_offset;
    unsigned char  fifo_valid;
    unsigned char  fifo_sigframe_num; /* 解析到的sigframe数量 */
    unsigned char  fifo_staframe_num; /* 解析到的staframe数量 */
    unsigned char  fifo_adapt_ppi_en;
    unsigned char  fifo_need_reinit;
    unsigned char  fifo_limit_size_en; /* fifo 读写限制使能 */
    unsigned char  fifo_limit_size;    /* 平台读写限制大小 */
    unsigned char  fifo_error_flag;    /* fifo 丢包标识=FIFO(DRV_ERR_CALC,DRV_ERR_FIFOCK,DRV_ERR_MEMORY) */
    unsigned char  fifo_error_size;    /* fifo 丢包数量 */
    unsigned short fifo_error_lose;    /* fifo 丢失字节 */

    /* init config */
    unsigned char sigppg_slot_num; /* sig：infifo */
    unsigned char sigppg_slot_map;
    unsigned char sigbio_slot_num;
    unsigned char sigbio_slot_map;
    unsigned char stappg_ififo_slot_num; /* sta: infifo + freq2 */
    unsigned char stappg_ififo_slot_map;
    unsigned char stabio_ififo_slot_num;
    unsigned char stabio_ififo_slot_map;
    unsigned char stappg_ufifo_slot_num; /* sta: unfifo + freq2 */
    unsigned char stappg_ufifo_slot_map;
    unsigned char stabio_ufifo_slot_num;
    unsigned char stabio_ufifo_slot_map;

    VC930xPPGSlot ppgslot[VC930x_PPGSLOT_MAX];
    VC930xBIOSlot bioslot[VC930x_BIOSLOT_MAX];

    unsigned short sig_buffer_size; /* ppg 频率分配的空间 */
    unsigned short sta_buffer_size; /* sta 频率分配的空间 */
    unsigned short ppi_buffer_size; /* ppg point information */
    unsigned int *sig_buffer; /* ppg 频率分配的起始地址 */
    unsigned int *sta_buffer; /* sta 频率分配的起始地址 */
    unsigned char *ppi_buffer; /* ppi 存储分配的起始地址 */
    
}VC930xDriver;

/***************************************************************
 * kernel系列的函数，不允许修改调用
***************************************************************/
/* kernel driver */
int kernel_vc930x_config( const VareConfig *pconfig, VC930xDriver *pdriver );
int kernel_vc930x_driver_init( VC930xDriver *pdriver );
//intModeDir:(0-PP_UpEdge, 1-PP_DownEdge , 2-OD_DownEdge ),  intLen: [0~6]~[50us~3200us], [7]~脉冲保持到下次采样开始
int kernel_vc930x_reconfig_interrupt_pin( unsigned char intModeDir, unsigned char intLen );
int kernel_vc930x_reconfig_interrupt_event( unsigned char enEvent );
int kernel_vc930x_reconfig_ppgslot_enable( unsigned char slotindex, unsigned char en ); 
int kernel_vc930x_reconfig_ppgslot_res( unsigned char slotindex, unsigned char res );
int kernel_vc930x_reconfig_ppgslot_cur( unsigned char slotindex, unsigned char cur );
int kernel_vc930x_reconfig_ppgslot_rxmode_reslvl( unsigned char slotindex, unsigned char reslvl, unsigned char rxlmode, unsigned char rshtime );
int kernel_vc930x_reconfig_ppgslot_ovset( unsigned char slotindex, unsigned char ovset );
int kernel_vc930x_reconfig_ppgslot_cancel( unsigned char slotindex, unsigned short env_cancel_20na, unsigned short dc_cancel_na );
int kernel_vc930x_reconfig_ppgthh( unsigned char envthHL, unsigned char ppgthHL, unsigned char ppgenvthHL );
int kernel_vc930x_reconfig_bioslot(  unsigned char slotindex, unsigned char capdir, unsigned short capval );
int kernel_vc930x_reconfig_ppg_waterlvl( VC930xDriver *pdriver, unsigned char fifo_waterlvl );
/* read data */
int kernel_vc930x_read_data( VC930xDriver *pdriver );
int kernel_vc930x_read_fifo( VC930xDriver *pdriver );
int kernel_vc930x_read_fifo_data_offset( VC930xDriver *pdriver, unsigned char *padapt_index );
int kernel_vc930x_updata_stadata_from_buffer( VC930xDriver *pdriver, unsigned char data_index );
int kernel_vc930x_driver_fifoinfo_clean( VC930xDriver *pdrv, unsigned char manual_clean );
/* adapt */
int kernel_vc930x_adapt_init( VC930xDriver *pdrv, VC930xAdaptConfig *adapt_config );
int kernel_vc930x_adapt_func( VC930xDriver *pdrv );
int kernel_vc930x_adapt_ppi_improve( VC930xDriver *pdrv );
int kernel_vc930x_adapt_complete( VC930xDriver *pdrv );
int kernel_vc930x_adapt_bio_calibration( VC930xDriver *pdriver );
int kernel_vc930x_adapt_bio_calibration_reset( VC930xDriver *pdriver );
int kernel_vc930x_adapt_sigbio_dync_config( VC930xDriver *pdriver );
/* clock */
int kernel_vc930x_manual_calc_clock_init( VC930xDriver *pdriver );
int kernel_vc930x_manual_calc_clock_reset( VC930xDriver *pdriver, unsigned int cputick_max, unsigned int cputick_freq, unsigned int aimfreq_max, unsigned int aimfreq_min, unsigned char deviation );
int kernel_vc930x_manual_calc_clock( VC930xDriver *pdriver );
int kernel_vc930x_auto_calc_clock_init( VC930xDriver *pdriver );
int kernel_vc930x_auto_only_calc_clock_init( VC930xDriver *pdriver, unsigned int cputick_max, unsigned int cputick_freq, unsigned int aimfreq_max, unsigned int aimfreq_min, unsigned char deviation );
int kernel_vc930x_auto_only_calc_clock( VC930xDriver *pdriver );
/* cmd ctrl */
int kernel_vc930x_workcmd_start( void );
int kernel_vc930x_workcmd_reset( void );
int kernel_vc930x_workcmd_stop( void );
/* version */
char* kernel_vc930x_version( void );

/***************************************************************
 * driver 对外接口
***************************************************************/
/* kernel -> driver(hook) */
int driver_vc930x_clk_param_save_hook( void );
int driver_vc930x_bio_config_save_hook( void );
int driver_vc930x_bio_wear_abs_save_hook( void );
/* vc930x driver common api */
int driver_vc930x_init( const VareConfig *pconfig );
int driver_vc930x_fifoframe_waterlvl( unsigned char frame_ppgnum );
int driver_vc930x_deinit( void );
int driver_vc930x_start( void );
int driver_vc930x_stop( void );
int driver_vc930x_interrupt( void );

int driver_vc930x_fat_biocalc( void );
int driver_vc930x_manual_clkcalc( void );

void driver_vc930x_updata_algo_wear_status( unsigned char algo_wear_drop );
void driver_vc930x_updata_acce_wear_status( int x, int y, int z );

/* 处理结束后，调用为下一次中断准备，不放在中断开始，可以提高中断响应的及时性 */
int driver_vc930x_interrupt_sync_complete( void );
/* 获取sig-ppg */
unsigned int driver_vc930x_get_sigppg( unsigned char slot_index, unsigned char data_index );
/* 获取sig-bio */
unsigned int driver_vc930x_get_sigbio( unsigned char slot_index, unsigned char data_index );
/* 获取sigppg ppi-res/cur */
unsigned int driver_vc930x_get_ppi( unsigned char slot_index, unsigned char data_index, unsigned char *pres, unsigned char *pcur );
unsigned int driver_vc930x_updata_stasample( unsigned char data_index );
/* 获取版本号 */
int driver_vc930x_version( char version[64] );

VC930xDriver *driver_vc930x_get_hdl(void);


/* 功能函数注册 */
void driver_vc930x_register_communication(
    int (*read_cb)(unsigned char, unsigned char *, unsigned short),
    int (*write_cb)(unsigned char, unsigned char *, unsigned short),
    unsigned int (*get_tick_cb)(void) );
void driver_vc930x_register_debug( 
    int (*printf_cb)(const char *, ...),
    int (*snprintf_cb)(char *, unsigned int, const char *, ...),
    int (*putstring_cb)(char * ) );
		
		
const VareConfig *vc930x_match_mode_config( unsigned char mode );
const void *vc930x_match_driver_config( const VareConfig *vc930x_config, unsigned char type );

#endif // !__DRIVER_VC930x_COMMON_H__

