/*
 * Vendor (Vcare) SpO2 algorithm API, copied from health-algo/spo2Algo_16bit.h
 * (lib_spo2_VC30FS_int_limit_ed01_KeilM4_NA_01.lib, "VC30FS int limit ed01").
 * Renamed on import so the generic file name cannot shadow another header.
 * Only health_hrm.c includes this header.
 */
#ifndef __VC_SPO2_ALGO_H__
#define __VC_SPO2_ALGO_H__

#include <stdint.h>

void spo2AlgoInit_16bit(void);
int32_t spo2Algo_16bit(int32_t r_ppg, int32_t ir_ppg, int32_t mode);
void spo2_algo_content_init_16bit(void);
char *spo2Version_info_16bit(void);

#endif /* __VC_SPO2_ALGO_H__ */
