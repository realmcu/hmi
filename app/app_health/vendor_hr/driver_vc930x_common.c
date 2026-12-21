/**********************************************************************************************
 * @Copyright(c) 2026, Chengdu vcaresensor Microelectronics Corporation. All rights reserved.
 * @Author: Tse
 * @Date: 2026-04-28 11:06:28
 * @LastEditTime: 2026-10-22 09:34:26
 * @LastEditors: Tse
 * @Description: 
 **********************************************************************************************/

#include "driver_vc930x_common.h"
#include "driver_vc930x_wear.h"
#include "driver_vc930x_config.h"
#include "driver_vc930x_debug.h"

static const VareConfig *ptr_vc930x_config=NULL;
static VC930xDriver vc930x_driver_information;
static unsigned int vc930x_sig_buffer[VC930x_SIG_BUFFER_SIZE]; /* ppg 频率下的采样存储空间 */
static unsigned int vc930x_sta_buffer[VC930x_STA_BUFFER_SIZE]; /* sta 频率下的采样存储空间 */
#if VC930x_ADAPT_PPI_EN
static unsigned char vc930x_ppi_buffer[VC930x_PPI_BUFFER_SIZE]; /* ppg-point-information 存储空间 */
#endif

int (*g_vc930xPrintf)(const char *, ...) = NULL;
int (*g_vc930xSnPrintf)(char *str, unsigned int size, const char *format, ...) = NULL;
int (*g_vc930xPutString)(char *str ) = NULL;

int (*g_vc930xWrite)( unsigned char reg_addr, unsigned char *pdata, unsigned short size) = NULL;
int (*g_vc930xRead)( unsigned char reg_addr, unsigned char *pdata, unsigned short size) = NULL;
unsigned int (*g_vc930x_get_cputick)(void) = NULL;
extern unsigned int VC930x_USER_API_CPUTICK_MAX;
extern unsigned int VC930x_USER_API_CPUTICK_FRQ;

/************************************************************************
 * 驱动内部会调用hook函数，实现校准/配平后对数据进行的保存
*************************************************************************/
extern void vc930x_user_driver_param_save( VC930xDriver *driver_hd );
extern void vc930x_user_driver_param_load( VC930xDriver *driver_hd );
int driver_vc930x_clk_param_save_hook( void )
{
    vc930x_driver_information.clock.clk_param_valid =1;
    vc930x_user_driver_param_save( &vc930x_driver_information );
    return 0;
}
int driver_vc930x_bio_config_save_hook( void )
{
    vc930x_user_driver_param_save( &vc930x_driver_information );
    return 0;
}
int driver_vc930x_bio_wear_abs_save_hook( void )
{
    if( vc930x_driver_information.bioslot[0].config_valid_flag ) vc930x_driver_information.bioslot[0].wearabs_valid_flag=1;
    if( vc930x_driver_information.bioslot[1].config_valid_flag ) vc930x_driver_information.bioslot[1].wearabs_valid_flag=1;
    vc930x_user_driver_param_save( &vc930x_driver_information );
    return 0;
}
int driver_vc930x_param_load_check( void )
{
    vc930x_user_driver_param_load( &vc930x_driver_information );
    return 0;
}

/************************************************************************
 * 读取配置,并且打印核心配置
*************************************************************************/
int driver_vc930x_printf_config( void )
{
    unsigned char buffer[16]={0};
    VC930x_Read( 0x40, buffer, 10 );
    DRV_VC930x_LOG("[0x40]0x%02x,0x%02x,0x%02x,0x%02x, 0x%02x,0x%02x,0x%02x,0x%02x-0x%02x,0x%02x\n",
    buffer[0], buffer[1], buffer[2], buffer[3], buffer[4], buffer[5], buffer[6], buffer[7], buffer[8], buffer[9] );
    for( unsigned char i=0; i<4; i++ )
    {
        VC930x_Read( 0x4D+12*i, buffer, 12 );
        DRV_VC930x_LOG("[0x%x]0x%02x,0x%02x,0x%02x,0x%02x, 0x%02x,0x%02x,0x%02x,0x%02x-0x%02x,0x%02x,0x%02x,0x%02x\n", 0x4D+12*i,
        buffer[0], buffer[1], buffer[2], buffer[3], buffer[4], buffer[5], buffer[6], buffer[7], 
        buffer[8], buffer[9], buffer[10], buffer[11] );
    }
    VC930x_Read( 0x7D, buffer, 8 );
    DRV_VC930x_LOG("[0x7D]0x%02x,0x%02x,0x%02x,0x%02x, 0x%02x,0x%02x,0x%02x,0x%02x\n",
    buffer[0], buffer[1], buffer[2], buffer[3], buffer[4], buffer[5], buffer[6], buffer[7] );

    VC930x_Read( 0x85, buffer, 8 );
    DRV_VC930x_LOG("[0x85]0x%02x,0x%02x,0x%02x,0x%02x, 0x%02x,0x%02x,0x%02x,0x%02x\n",
    buffer[0], buffer[1], buffer[2], buffer[3], buffer[4], buffer[5], buffer[6], buffer[7] );
    return 0;
}

/************************************************************************
 * 驱动功能接口
*************************************************************************/
int driver_vc930x_information_init( void )
{
    vc930x_driver_information.fifo_read_addr = 0;
    vc930x_driver_information.fifo_offset = 0;
    kernel_vc930x_driver_fifoinfo_clean( &vc930x_driver_information, 1 ); /* 清空fifo中断缓存数据 */
    vc930x_driver_information.fifo_valid = 0;
    return 0;
}

int driver_vc930x_version( char version[64] )
{
    char *kern_ver, *drv_ver;
    unsigned int i;

    if( !version )
        return -1;
    kern_ver = kernel_vc930x_version();
    if( !kern_ver )
        return -1;
        
    drv_ver = VC930x_VERSION;
    i = 0;
    while( i < 63 && *kern_ver != '\0' )
        version[i++] = *kern_ver++;
    while( i < 63 && *drv_ver != '\0' )
        version[i++] = *drv_ver++;
    version[i] = '\0';

    return 0;
}

int driver_vc930x_init( const VareConfig *pconfig )
{
    int ret = 0;
    VC930xDriver *pdriver = &vc930x_driver_information;
    DRV_VC930x_LOG("ver info:%s, %s\n", kernel_vc930x_version(), VC930x_VERSION ); /* 注意版本前面的大版本号需要对应的才能适配，比如2.xx的kernel需要适配2.xx的driver */
    unsigned char devId[2]={0};
    if( NULL==g_vc930xWrite || NULL==g_vc930xRead )
    {
        DRV_VC930x_ERR("please register api\n");
        return -1;
    }
    if( !pconfig )
    {
        DRV_VC930x_ERR("config-null");
        return -1;
    }
    VC930x_Read(0x00, devId, 2);
    if( devId[0]!=pconfig->chipId || devId[1]!=pconfig->versId )
    {
        DRV_VC930x_ERR("hardware-id");
        return -1;
    }
    ptr_vc930x_config = pconfig;
    kernel_vc930x_workcmd_stop();
    kernel_vc930x_workcmd_reset();
    /* init driver,config register. */
    driver_vc930x_information_init();
    VCARE_MEMSET( vc930x_sig_buffer, 0, sizeof(vc930x_sig_buffer) );
    VCARE_MEMSET( vc930x_sta_buffer, 0, sizeof(vc930x_sta_buffer) );
    pdriver->mode = pconfig->mode;
    pdriver->bytimer = VC930x_TRIGGER_BY_TIMER;
    pdriver->sig_buffer = vc930x_sig_buffer;
    pdriver->sta_buffer = vc930x_sta_buffer;
    pdriver->sig_buffer_size = VC930x_SIG_BUFFER_SIZE;
    pdriver->sta_buffer_size = VC930x_STA_BUFFER_SIZE;
    #if VC930x_ADAPT_PPI_EN
    VCARE_MEMSET( vc930x_ppi_buffer, 0, sizeof(vc930x_ppi_buffer) );
    pdriver->ppi_buffer = vc930x_ppi_buffer;
    pdriver->ppi_buffer_size = VC930x_PPI_BUFFER_SIZE;
    pdriver->fifo_adapt_ppi_en = 1;
    #else
    pdriver->ppi_buffer = NULL;
    pdriver->ppi_buffer_size = 0;
    pdriver->fifo_adapt_ppi_en = 0;
    #endif
    pdriver->fifo_limit_size_en = VC930x_LIMIT_FIFO_EN;
    pdriver->fifo_limit_size = VC930x_LIMIT_MAX_SIZE;
    /* 加载flash参数 */
    driver_vc930x_param_load_check();
    /* 初始化寄存器及其配置参数 */
    ret |= kernel_vc930x_config( pconfig, pdriver );
    VC930xAdaptConfig *adapt_config = (VC930xAdaptConfig *)vc930x_match_driver_config( pconfig, VC930x_DRV_ADAPT_CONFIG );
    if( adapt_config )
    {
        ret |= kernel_vc930x_adapt_init( pdriver, adapt_config );
    }
    else
    {
        DRV_VC930x_ERR("adapt_config is NULL\n");
        return -1;
    }
    VC930xWearConfig *wear_config = (VC930xWearConfig *)vc930x_match_driver_config( pconfig, VC930x_DRV_WEAR_CONFIG );
    if( wear_config )
    {
        ret |= driver_vc930x_wear_init( pdriver, wear_config );
    }
    else
    {
        DRV_VC930x_ERR("wear_config is NULL\n");
        return -1;
    }    
    /* 初始化驱动参数 */
    ret |= kernel_vc930x_driver_init( pdriver );
    /* 启动工作 */
    ret |= kernel_vc930x_workcmd_start();
    /* 时钟修正 */
#if VC930x_RCOSC_MANUAL_EN
    if( pdriver->clock.clk_param_valid )
    {
        kernel_vc930x_manual_calc_clock_init( pdriver );
    }
    else
    {
        kernel_vc930x_manual_calc_clock_reset( pdriver, 
        VC930x_USER_API_CPUTICK_MAX, VC930x_USER_API_CPUTICK_FRQ,
        VC930x_RCOSC_MANUAL_AIMFREQ_MAX, VC930x_RCOSC_MANUAL_AIMFREQ_MIN, 
        VC930x_RCOSC_MANUAL_DEVIATION );
    }
#else
    kernel_vc930x_auto_calc_clock_init( pdriver );
    #if VC930x_RCOSC_AUTO_CHECK_EN
    kernel_vc930x_auto_only_calc_clock_init( pdriver, 
        VC930x_USER_API_CPUTICK_MAX, VC930x_USER_API_CPUTICK_FRQ,
        VC930x_RCOSC_MANUAL_AIMFREQ_MAX, VC930x_RCOSC_MANUAL_AIMFREQ_MIN, 
        VC930x_RCOSC_MANUAL_DEVIATION  );
    #endif
#endif
    /* DEBUG */
    driver_vc930x_printf_config();
    DRV_VC930x_LOG("drv930x init=0x%08x\n", ret);
	return ret;
}

int driver_vc930x_fifoframe_waterlvl( unsigned char frame_ppgnum )
{
    return kernel_vc930x_reconfig_ppg_waterlvl( &vc930x_driver_information, frame_ppgnum );
}

int driver_vc930x_start( void )
{
    return kernel_vc930x_workcmd_start();
}

int driver_vc930x_stop( void )
{
    return kernel_vc930x_workcmd_stop();
}

int driver_vc930x_deinit( void )
{
    VC930xDriver *pdriver = &vc930x_driver_information;
    kernel_vc930x_workcmd_reset();
    kernel_vc930x_workcmd_stop();
    VCARE_MEMSET( pdriver, 0, sizeof(vc930x_driver_information) );
	return 0;
}

int driver_vc930x_interrupt( void )
{
    int ret = 0;
    VC930xDriver *pdriver = &vc930x_driver_information;
    /* 中断事件处理 */
    ret |= kernel_vc930x_read_data( pdriver );
    /* 手动时钟校验 */
#if VC930x_RCOSC_MANUAL_EN
    ret |= kernel_vc930x_manual_calc_clock( pdriver );
#else
    #if VC930x_RCOSC_AUTO_CHECK_EN
    kernel_vc930x_auto_only_calc_clock( pdriver );
    #endif
#endif
    //1.判断执行调整
    ret |= kernel_vc930x_adapt_func( pdriver );
    ret |= kernel_vc930x_adapt_sigbio_dync_config( pdriver );
    if( VCARE_PPGMODE_FAT==pdriver->mode )
    {
        kernel_vc930x_adapt_bio_calibration( pdriver );
    }
    //2.读取fifo数据
    ret |= kernel_vc930x_read_fifo( pdriver );
    if( 0==pdriver->clock.clk_param_valid )
    {
        kernel_vc930x_driver_fifoinfo_clean( pdriver, 1 ); /* 时钟无效时，清空fifo中断缓存数据 */
    }
    //3.佩戴检测调用
    ret |= driver_vc930x_wear_status( pdriver );
    /* fifo-ppi处理 */
    ret |= kernel_vc930x_adapt_ppi_improve( pdriver );
    /* 需要重新初始化：wear状态改变 */
    if( pdriver->wear_info.wear_need_reinit )
    {
        pdriver->fifo_need_reinit = 0;
        pdriver->wear_info.wear_need_reinit = 0;
        ret |= driver_vc930x_init( ptr_vc930x_config );
    }
    DRV_VC930x_LOG("drv930x interrupt=0x%08x\n", ret);
    #if 0
    driver_vc930x_printf_config();
    #endif
	return ret;
}

/* 处理结束后，调用为下一次中断准备，不放在中断开始，可以提高中断响应的及时性 */
int driver_vc930x_interrupt_sync_complete( void )
{
    /* clean memory */
    VC930xDriver *pdriver = &vc930x_driver_information;
    /* ppi的填充，避免下一次为空 */
    kernel_vc930x_adapt_complete( pdriver );
    /* 清空fifo相关的缓存数据 */
    kernel_vc930x_driver_fifoinfo_clean( pdriver, 0 );
	return 0;
}

int driver_vc930x_fat_biocalc( void )
{
    VC930xDriver *pdriver = &vc930x_driver_information;
    if( VCARE_PPGMODE_FAT==pdriver->mode ) //只有在FAT模式下才允许bio对空校准
    {
        kernel_vc930x_adapt_bio_calibration_reset( pdriver );
    }
	return 0;
}
int driver_vc930x_manual_clkcalc( void )
{
    #if VC930x_RCOSC_MANUAL_EN
    VC930xDriver *pdriver = &vc930x_driver_information;
    kernel_vc930x_manual_calc_clock_reset( pdriver, 
    VC930x_USER_API_CPUTICK_MAX, VC930x_USER_API_CPUTICK_FRQ,
    VC930x_RCOSC_MANUAL_AIMFREQ_MAX, VC930x_RCOSC_MANUAL_AIMFREQ_MIN, 
    VC930x_RCOSC_MANUAL_DEVIATION );
    #endif
    return 0;
}

/* 获取sig-ppg */
unsigned int driver_vc930x_get_sigppg( unsigned char slot_index, unsigned char data_index )
{
    VC930xDriver *pdriver = &vc930x_driver_information;
    if( slot_index<VC930x_PPGSLOT_MAX && pdriver->sigppg_slot_map & VCARE_BIT(slot_index) && data_index<pdriver->ppgslot[slot_index].ppg_num )
    {
        pdriver->ppgslot[slot_index].ppg_fifo_data = pdriver->ppgslot[slot_index].data_addr[data_index];
        return pdriver->ppgslot[slot_index].data_addr[data_index];
    }
    return 0;
}

/* 获取sig-bio */
unsigned int driver_vc930x_get_sigbio( unsigned char slot_index, unsigned char data_index )
{
    VC930xDriver *pdriver = &vc930x_driver_information;
    if( slot_index<VC930x_BIOSLOT_MAX && pdriver->sigbio_slot_map & VCARE_BIT(slot_index) && data_index<pdriver->bioslot[slot_index].bio_num )
    {
        pdriver->bioslot[slot_index].bio_fifo_data = pdriver->bioslot[slot_index].data_addr[data_index];
        return pdriver->bioslot[slot_index].data_addr[data_index];
    }
    return 0;
}

/* 获取sigppg ppi-res/cur */
unsigned int driver_vc930x_get_ppi( unsigned char slot_index, unsigned char data_index, unsigned char *pres, unsigned char *pcur )
{
    VC930xDriver *pdriver = &vc930x_driver_information;
    if( slot_index<VC930x_PPGSLOT_MAX && pdriver->fifo_adapt_ppi_en && pdriver->sigppg_slot_map & VCARE_BIT(slot_index) && data_index<pdriver->ppgslot[slot_index].fifo_ppi_size )
    {
        *pcur = VC930x_ADAPT_PPI_GET( pdriver->ppgslot[slot_index].fifo_cur_buff[data_index] );
        *pres = VC930x_ADAPT_PPI_GET( pdriver->ppgslot[slot_index].fifo_res_buff[data_index] );
    }
    return 0;
}

/* 用户基本不会用到，只是将数据更新到drv->wear_info中 */
unsigned int driver_vc930x_updata_stasample( unsigned char data_index )
{
    VC930xDriver *pdriver = &vc930x_driver_information;
    kernel_vc930x_updata_stadata_from_buffer( pdriver, data_index );
    return 0;
}

VC930xDriver *driver_vc930x_get_hdl(void)
{
    return &vc930x_driver_information;
}

void driver_vc930x_updata_algo_wear_status( unsigned char algo_wear_drop )
{
    VC930xDriver *pdriver = &vc930x_driver_information;
    if( algo_wear_drop )
    {
        pdriver->wear_info.wear_alg_status = VCARE_WEAR_STATUS_DROP;
    }
}

#define DRIVER_VC930x_ACTIVE_ABS(dat) (((dat)<0)?(-(dat)):(dat))
void driver_vc930x_updata_acce_wear_status( int x, int y, int z )
{ 
    static int last_vector_sum = 0;
    int now_vector_sum = 0;
    VC930xDriver *pdriver = &vc930x_driver_information;
    if( NULL==pdriver->wear_config )
    {
        return;
    }
    now_vector_sum = DRIVER_VC930x_ACTIVE_ABS(x) + DRIVER_VC930x_ACTIVE_ABS(y) + DRIVER_VC930x_ACTIVE_ABS(z);
    if( now_vector_sum && last_vector_sum )
    {
        if( VCARE_ABS( now_vector_sum, last_vector_sum ) >= pdriver->wear_config->acc_actv_thh )
        {
            //set acc active status
            pdriver->wear_info.wear_acc_status = VCARE_WEAR_STATUS_HOLD;
            pdriver->wear_info.wear_alg_status = VCARE_WEAR_STATUS_HOLD;
            DRV_VC930x_LOG("acc active >acc/algo hold\n");
        }
        else
        {
            pdriver->wear_info.wear_acc_status = VCARE_WEAR_STATUS_NONE;
        }
    }
    last_vector_sum = now_vector_sum;
}

/************************************************************************
 * API 注册接口
*************************************************************************/
void driver_vc930x_register_communication(
    int (*read_cb)(unsigned char, unsigned char *, unsigned short),
    int (*write_cb)(unsigned char, unsigned char *, unsigned short),
    unsigned int (*get_tick_cb)(void)
)
{
    if( write_cb && read_cb )
    {
        g_vc930xRead = read_cb;
        g_vc930xWrite = write_cb;
    }
    if( get_tick_cb )
    {
        g_vc930x_get_cputick = get_tick_cb;
    }
    return;
}

void driver_vc930x_register_debug( 
    int (*printf_cb)(const char *, ...),
    int (*snprintf_cb)(char *, unsigned int, const char *, ...),
    int (*putstring_cb)(char * )
)
{
    if( printf_cb ) 
    {
        g_vc930xPrintf = printf_cb;
    }
    if( snprintf_cb && putstring_cb ) 
    {
        g_vc930xSnPrintf = snprintf_cb;
        g_vc930xPutString = putstring_cb;
    }
    return;
}










