/**********************************************************************************************
 * @Copyright(c) 2025, Chengdu vcaresensor Microelectronics Corporation. All rights reserved.
 * @Author: Tse
 * @Date: 2026-04-27 17:49:58
 * @LastEditTime: 2026-09-28 19:07:53
 * @LastEditors: Tse
 * @Description: 
 **********************************************************************************************/
//该文件对外开放，提供给FAE和用户针对性的开发
#include "vcare_common_interface.h"
#include "driver_vc930x_wear.h"
#include "driver_vc930x_common.h"
#include "driver_vc930x_config.h"
#include "driver_vc930x_debug.h"

//有irs, 但是没存fifo
//有多个irs通道
//判定标准：全部佩戴的时候才算irs佩戴。
static inline VCARE_WEAR vc930x_wear_irs_status( unsigned int data, unsigned int dropthh, unsigned int holdthh  )
{
	DRV_VC930x_LOG("irs(%d)-Thh(%d,%d)\n", data, dropthh, holdthh );
	if( data >= holdthh )
	{
		return VCARE_WEAR_STATUS_HOLD;
	}
	else if( data <= dropthh )
	{
		return VCARE_WEAR_STATUS_DROP;
	}
	return VCARE_WEAR_STATUS_NONE;
}

/* 所有irs的通道都遍历判断 */
/* (有fifo)fifo中的stappg(irs)是否满足佩戴  || (无fifo)roppg(irs)是否满足佩戴*/
//各个通道中IRS，只要有一个是摘下的，那么就直接摘下。都是佩戴则判为佩戴，其他状态不变
static int vc930x_wear_irs_status_updata( VC930xDriver *pdrv )
{
	unsigned char i=0;
	unsigned char hold_num=0, drop_num=0;
	const VC930xWearConfig *config =pdrv->wear_config;
	VC930xWear *pwear_info = &pdrv->wear_info;
	if( 0==(pdrv->stappg_ififo_slot_num+pdrv->stappg_ufifo_slot_num) )
	{
		pwear_info->wear_irs_status = VCARE_WEAR_STATUS_HOLD;
		return VCARE_RET_WEAR(DRV_ERR_PARAM);
	}
	if( pdrv->stappg_ififo_slot_num )
	{
		for(i=0; i<VC930x_PPGSLOT_MAX; i++)
		{
			if( pdrv->stappg_ififo_slot_map & VCARE_BIT(i) )
			{
				switch( vc930x_wear_irs_status( pwear_info->stappg_data[i], config->irs_drop_thh, config->irs_hold_thh ) )
				{
					case VCARE_WEAR_STATUS_DROP:
						drop_num++;
						break;
					case VCARE_WEAR_STATUS_HOLD:
						hold_num++;
						break;
					default:break;
				}
			}
		}
		DRV_VC930x_LOG("irs-if[%d]=hold%d+drop%d\n", pdrv->stappg_ififo_slot_num, hold_num, drop_num );
		if( hold_num==pdrv->stappg_ififo_slot_num )
		{
			pwear_info->wear_irs_status = VCARE_WEAR_STATUS_HOLD;
		}
		else if( drop_num  )
		{
			pwear_info->wear_irs_status = VCARE_WEAR_STATUS_DROP;
		}
	}
	else /* 无存fifo的irs,直接使用ro数据 */
	{
		for(i=0; i<VC930x_PPGSLOT_MAX; i++)
		{
			if( pdrv->stappg_ufifo_slot_map & VCARE_BIT(i) )
			{
				switch( vc930x_wear_irs_status( pwear_info->stappg_data[i], config->irs_drop_thh, config->irs_hold_thh ) )
				{
					case VCARE_WEAR_STATUS_DROP:
						drop_num++;
						break;
					case VCARE_WEAR_STATUS_HOLD:
						hold_num++;
						break;
					default:break;
				}
			}
		}
		DRV_VC930x_LOG("irs=uf[%d]=hold%d+drop%d\n", pdrv->stappg_ufifo_slot_num, hold_num, drop_num );
		if( hold_num==pdrv->stappg_ufifo_slot_num )
		{
			pwear_info->wear_irs_status = VCARE_WEAR_STATUS_HOLD;
		}
		else if( drop_num  )
		{
			pwear_info->wear_irs_status = VCARE_WEAR_STATUS_DROP;
		}
	}
	return 0;
}

static inline VCARE_WEAR vc930x_wear_bio_status( unsigned int bio_data, unsigned int bio_base, unsigned int bioabs_dropthh, unsigned int bioabs_holdthh )
{
	unsigned int bio_abs = VCARE_ABS( bio_data, bio_base );
	DRV_VC930x_LOG( "bio_abs=%d=abs(%d,%d),thh(%d,%d)\n", bio_abs, bio_data, bio_base, bioabs_dropthh, bioabs_holdthh );
	if( bio_abs >= bioabs_holdthh )
	{
		return VCARE_WEAR_STATUS_HOLD;
	}
	else if( bio_abs <= bioabs_dropthh )
	{
		return VCARE_WEAR_STATUS_DROP;
	}
	return VCARE_WEAR_STATUS_NONE;
}

/* 所有bio的通道都遍历判断 */
//各个通道中BIO，只要有一个是佩戴的，那么就佩戴。都是摘下才判为摘下，其他状态不变
static int vc930x_wear_bio_status_updata( VC930xDriver *pdrv )
{
	unsigned char i=0;
	unsigned char hold_num=0, drop_num=0;
	unsigned int  calc_hold_thh=0, calc_drop_thh=0;
	const VC930xWearConfig *config =pdrv->wear_config;
	VC930xWear *pwear_info = &pdrv->wear_info;
	if( 0==(pdrv->stabio_ififo_slot_num+pdrv->stabio_ufifo_slot_num) )
	{
		pwear_info->wear_bio_status = VCARE_WEAR_STATUS_NONE;
		return VCARE_RET_WEAR(DRV_ERR_PARAM);
	}
	if( pdrv->stabio_ififo_slot_num )
	{
		for(i=0; i<VC930x_BIOSLOT_MAX; i++)
		{
			if( (pdrv->stabio_ififo_slot_map&VCARE_BIT(i)) && pdrv->bioslot[i].config_valid_flag && pdrv->bioslot[i].wearabs_valid_flag )
			{
				calc_drop_thh = (unsigned long long)config->bio_drop_thh*pdrv->bioslot[i].best_bio_abs/100;
				calc_hold_thh = (unsigned long long)config->bio_hold_thh*pdrv->bioslot[i].best_bio_abs/100;
				DRV_VC930x_LOG("best_bio_abs=%d(%d%%,%d%%)~(%d,%d)\n", pdrv->bioslot[i].best_bio_abs, config->bio_drop_thh, config->bio_hold_thh, calc_drop_thh, calc_hold_thh );
				switch( vc930x_wear_bio_status( pwear_info->stabio_data[i], pdrv->bioslot[i].best_bio_val, calc_drop_thh, calc_hold_thh ) )
				{
					case VCARE_WEAR_STATUS_DROP:
						drop_num++;
						break;
					case VCARE_WEAR_STATUS_HOLD:
						hold_num++;	
						break;
					default:break;
				}
			}
		}
		DRV_VC930x_LOG("bio-if[%d]=hold%d+drop%d\n", pdrv->stabio_ififo_slot_num, hold_num, drop_num );
		if( drop_num==pdrv->stabio_ififo_slot_num )
		{
			pwear_info->wear_bio_status = VCARE_WEAR_STATUS_DROP;
		}
		else if( hold_num  )
		{
			pwear_info->wear_bio_status = VCARE_WEAR_STATUS_HOLD;
		}
	}
	else /* 无存fifo的bio,直接使用ro数据 */
	{
		for(i=0; i<VC930x_BIOSLOT_MAX; i++)
		{
			if( (pdrv->stabio_ufifo_slot_map&VCARE_BIT(i)) && pdrv->bioslot[i].config_valid_flag && pdrv->bioslot[i].wearabs_valid_flag )
			{
				calc_drop_thh = (unsigned long long)config->bio_drop_thh*pdrv->bioslot[i].best_bio_abs/100;
				calc_hold_thh = (unsigned long long)config->bio_hold_thh*pdrv->bioslot[i].best_bio_abs/100;
				switch( vc930x_wear_bio_status( pwear_info->stabio_data[i], pdrv->bioslot[i].best_bio_val, calc_drop_thh, calc_hold_thh ) )
				{
					case VCARE_WEAR_STATUS_DROP:
						drop_num++;
						break;
					case VCARE_WEAR_STATUS_HOLD:
						hold_num++;	
						break;
					default:break;
				}
			}
		}
		DRV_VC930x_LOG("bio-uf[%d]=hold%d+drop%d\n", pdrv->stabio_ufifo_slot_map, hold_num, drop_num );
		if( drop_num==pdrv->stabio_ufifo_slot_map )
		{
			pwear_info->wear_bio_status = VCARE_WEAR_STATUS_DROP;
		}
		else if( hold_num  )
		{
			pwear_info->wear_bio_status = VCARE_WEAR_STATUS_HOLD;
		}
	}
	return 0;
}

//////////////////////////////////
static int vc930x_wear_status_drop_to_hold( VC930xWear *pwear )
{
	int allow_hold = 0;
	if ((VCARE_WEAR_STATUS_HOLD==pwear->wear_irs_status) &&
		((VCARE_WEAR_STATUS_HOLD==pwear->wear_bio_status)||(VCARE_WEAR_STATUS_NONE==pwear->wear_bio_status)) &&
		(VCARE_WEAR_STATUS_HOLD==pwear->wear_acc_status) &&
		(VCARE_WEAR_STATUS_HOLD==pwear->wear_alg_status) )
	{
		DRV_VC930x_LOG(">hold_cnt=%d\n", pwear->irs_hold_cnt);
		if (--pwear->irs_hold_cnt <= 0)
		{
			allow_hold = 1;
		}
	}
	else
	{
		pwear->irs_hold_cnt = VC930x_CFG_WEAR_IRS_HOLD_CNT;
	}
	/* 判断为佩戴 */
	if (allow_hold)
	{
		pwear->irs_hold_cnt = VC930x_CFG_WEAR_IRS_HOLD_CNT;
		pwear->irs_drop_cnt = VC930x_CFG_WEAR_IRS_DROP_CNT;
		pwear->wear_status = VCARE_WEAR_STATUS_HOLD;
		pwear->wear_status_last = VCARE_WEAR_STATUS_HOLD;
	}
	return allow_hold;
}

static int vc930x_wear_status_hold_to_drop( VC930xWear *pwear )
{
	int allow_drop = 0;
	/* IRS 满足摘下的次数时，摘下 */
	if ( VCARE_WEAR_STATUS_DROP==pwear->wear_irs_status )
	{
		DRV_VC930x_LOG(">drop_cnt=%d\n", pwear->irs_drop_cnt);
		if (--pwear->irs_drop_cnt <= 0)
		{
			allow_drop = 1;
		}
	}
	else
	{
		pwear->irs_drop_cnt = VC930x_CFG_WEAR_IRS_DROP_CNT;
	}
	/* IRS 和 BIO 同时摘下时，摘下 */
	if (VCARE_WEAR_STATUS_DROP==pwear->wear_bio_status && VCARE_WEAR_STATUS_DROP==pwear->wear_irs_status )
	{
		allow_drop = 1;
	}
	/* ALGO 摘下时，摘下 */
	if ( VCARE_WEAR_STATUS_DROP==pwear->wear_alg_status )
	{
		allow_drop = 1;
	}
	if (allow_drop)
	{
		pwear->irs_hold_cnt = VC930x_CFG_WEAR_IRS_HOLD_CNT;
		pwear->irs_drop_cnt = VC930x_CFG_WEAR_IRS_DROP_CNT;
		pwear->wear_status = VCARE_WEAR_STATUS_DROP;
		pwear->wear_status_last = VCARE_WEAR_STATUS_DROP;
	}
	return allow_drop;
}

static int vc930x_wear_status_identify( VC930xDriver *pdrv )
{
	int ret = 0;
	/* 根据是否存入fifo对参数进行取值 和 采样次数进行判断 */
	unsigned char data_index = 0;
	unsigned char sample_num = 1;
	const VC930xWearConfig *config =pdrv->wear_config;
	VC930xWear *pwear_info = &pdrv->wear_info;
	pwear_info->wear_need_reinit = 0;
	if( pdrv->stappg_ififo_slot_num>=1 || pdrv->stabio_ififo_slot_num>=1 )
	{
		sample_num = pdrv->fifo_staframe_num;
	}
	DRV_VC930x_LOG("wear frameN=%d\n", sample_num);
	/* 采样数量循环 */
	for (data_index = 0; data_index < sample_num; data_index++)
	{
		//更新数据到wear_info,供后面的判断
		kernel_vc930x_updata_stadata_from_buffer( pdrv, data_index );
		if( config->allow_wear_irs )
		{
			ret |= vc930x_wear_irs_status_updata( pdrv );
		}
		else
		{
			pwear_info->wear_irs_status = VCARE_WEAR_STATUS_HOLD;
		}
		if( config->allow_wear_bio )
		{
			ret |= vc930x_wear_bio_status_updata( pdrv );
		}
		else
		{
			pwear_info->wear_bio_status = VCARE_WEAR_STATUS_HOLD;
		}
		if( 0==config->allow_wear_acc )
		{
			pwear_info->wear_acc_status = VCARE_WEAR_STATUS_HOLD;
		}
		if( 0==config->allow_wear_alg )
		{
			pwear_info->wear_alg_status = VCARE_WEAR_STATUS_HOLD;
		}
		DRV_VC930x_LOG("status[%d](irs=%d,bio=%d,acc=%d,alg=%d)\n", pwear_info->wear_status, \
					  pwear_info->wear_irs_status, pwear_info->wear_bio_status, pwear_info->wear_acc_status, pwear_info->wear_alg_status );
		switch (pwear_info->wear_status)
		{
		case VCARE_WEAR_STATUS_DROP:
			if (vc930x_wear_status_drop_to_hold(pwear_info))
			{
				pwear_info->wear_need_reinit = 1;
			}
			break;
		case VCARE_WEAR_STATUS_HOLD:
			if (vc930x_wear_status_hold_to_drop(pwear_info))
			{
				pwear_info->wear_need_reinit = 1;
			}
			break;
		default:
			break;
		}
	}
	return ret;
}

int driver_vc930x_wear_init( VC930xDriver *pdrv, const VC930xWearConfig *wear_config )
{
	if( !pdrv || !wear_config ) 
	{
		return VCARE_RET_INIT(DRV_ERR_PARAM);
	}
	pdrv->wear_config = wear_config;
	DRV_VC930x_LOG("wear_config drop_div=%d,switch(%d)=IBAG(%d,%d,%d,%d)\n", 
	wear_config->drop_fifo_div, wear_config->allow_wear_switch, 
	wear_config->allow_wear_irs, wear_config->allow_wear_bio, wear_config->allow_wear_alg, wear_config->allow_wear_acc );
	
	DRV_VC930x_LOG("wear_config irsHD(0x%x,0x%x)\n", wear_config->irs_hold_thh, wear_config->irs_drop_thh );
	DRV_VC930x_LOG("wear_config bioHD(0x%x,0x%x)\n", wear_config->bio_hold_thh, wear_config->bio_drop_thh );
	DRV_VC930x_LOG("wear_config accTh(%d)\n", wear_config->acc_actv_thh );
	/* 参数初始化 */
	pdrv->wear_info.irs_hold_cnt = VC930x_CFG_WEAR_IRS_HOLD_CNT;
	pdrv->wear_info.irs_drop_cnt = VC930x_CFG_WEAR_IRS_DROP_CNT;
	if( VCARE_WEAR_STATUS_NONE==pdrv->wear_info.wear_status_last || wear_config->allow_wear_switch==0 )
	{
		pdrv->wear_info.wear_status = VC930x_WEAR_INIT_STATUS;
		pdrv->wear_info.wear_status_last = VC930x_WEAR_INIT_STATUS;
	}
	if( 0==wear_config->allow_wear_irs )
	{
		pdrv->wear_info.wear_status = VCARE_WEAR_STATUS_HOLD;
		pdrv->wear_info.wear_status_last = VCARE_WEAR_STATUS_HOLD;
	}
	/* 没有配置佩戴检测通道 */
	if( 0==(pdrv->stappg_ififo_slot_num+pdrv->stappg_ufifo_slot_num) )
	{
		pdrv->wear_info.wear_status = VCARE_WEAR_STATUS_HOLD;
		pdrv->wear_info.wear_status_last = VCARE_WEAR_STATUS_HOLD;
	}

	pdrv->wear_info.wear_acc_status = VCARE_WEAR_STATUS_HOLD;
	pdrv->wear_info.wear_alg_status = VCARE_WEAR_STATUS_HOLD;
	return 0;
}

int driver_vc930x_wear_status( VC930xDriver *pdrv )
{
	const VC930xWearConfig *config = NULL;
	if( !pdrv || !pdrv->wear_config )
	{
		return VCARE_RET_WEAR(DRV_ERR_PARAM);
	}
	config =pdrv->wear_config;
	if( 0==config->allow_wear_switch )
	{
		pdrv->wear_info.wear_status = VCARE_WEAR_STATUS_NONE;
		pdrv->wear_info.wear_status_last = VCARE_WEAR_STATUS_NONE;
		return VCARE_RET_WEAR(DRV_ERR_NONE);
	}
	return vc930x_wear_status_identify( pdrv );
}




