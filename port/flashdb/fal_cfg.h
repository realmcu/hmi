/*
 * Copyright (c) 2024, Realtek Semiconductor Corporation.
 * SPDX-License-Identifier: Apache-2.0
 *
 * FAL Configuration File — eBadge Platform
 * Defines Flash device table and partition table. This file is maintained by the application project.
 *
 * Partition layout (base USER_DATA3_ADDR = 0x70F80000, total 512K):
 *   offset 0x00000 size 0x04000 (16K)  kvdb       (env + BF directory)
 *   offset 0x04000 size 0x10000 (64K)  fdb_pedo   (pedometer history)
 *   offset 0x14000 size 0x08000 (32K)  fdb_sleep  (sleep history)
 *   offset 0x1C000 size 0x28000 (160K) fdb_hr     (heart-rate history)
 *   offset 0x44000 size 0x28000 (160K) fdb_spo2   (SpO2 history)
 *   offset 0x6C000 size 0x14000 (80K)  bf_data    (BF large file data area)
 * All offset/size are 4K aligned (Flash sector boundary).
 */

#ifndef _FAL_CFG_H_
#define _FAL_CFG_H_

#include "flash_map.h"

/* Flash device name, must match fal_flash_rtk_port.c */
#define RTK_ONCHIP_FLASH_DEV_NAME  "onchip_flash"

/* Flash physical parameters, referenced by fal_flash_rtk_port.c to eliminate duplicate definitions */
#define RTK_FLASH_START_ADDR  0x70000000UL  /* NOR Flash XIP physical base address */
#define RTK_FLASH_SIZE        0x01000000UL  /* 16 MB */
#define RTK_FLASH_BLOCK_SIZE  0x1000        /* 4 KB sector */
#define RTK_FLASH_WRITE_GRAN  1             /* NOR Flash bit write granularity */

/* ===================== FAL Flash Device Table ===================== */
extern const struct fal_flash_dev rtk_onchip_flash;

#define FAL_FLASH_DEV_TABLE  \
    {                            \
        &rtk_onchip_flash,       \
    }

/* ===================== FAL Partition Table (Static Config Mode) ===================== */
/* Define this macro to tell fal_partition.c to use the static partition table below instead of dynamic partition table */
#define FAL_PART_HAS_TABLE_CFG

/* Offsets are relative to the Flash device start address (RTK_FLASH_START_ADDR).
 * FlashDB is temporarily hosted in USER_DATA3 (512K). */
#define _FDB_SEC_BASE_OFFSET   (USER_DATA3_ADDR - RTK_FLASH_START_ADDR)

#define KVDB_PART_OFFSET       (_FDB_SEC_BASE_OFFSET + 0x00000)
#define KVDB_PART_SIZE         0x04000   /* 16K */

#define PEDO_PART_OFFSET       (_FDB_SEC_BASE_OFFSET + 0x04000)
#define PEDO_PART_SIZE         0x10000   /* 64K */

#define SLEEP_PART_OFFSET      (_FDB_SEC_BASE_OFFSET + 0x14000)
#define SLEEP_PART_SIZE        0x08000   /* 32K */

#define HR_PART_OFFSET         (_FDB_SEC_BASE_OFFSET + 0x1C000)
#define HR_PART_SIZE           0x28000   /* 160K */

#define SPO2_PART_OFFSET       (_FDB_SEC_BASE_OFFSET + 0x44000)
#define SPO2_PART_SIZE         0x28000   /* 160K */

#define BF_DATA_PART_OFFSET    (_FDB_SEC_BASE_OFFSET + 0x6C000)
#define BF_DATA_PART_SIZE      0x14000   /* 80K */

#define FAL_PART_TABLE                                                                                  \
    {                                                                                                   \
        {FAL_PART_MAGIC_WORD, "kvdb",      RTK_ONCHIP_FLASH_DEV_NAME, KVDB_PART_OFFSET,    KVDB_PART_SIZE,    0}, \
        {FAL_PART_MAGIC_WORD, "fdb_pedo",  RTK_ONCHIP_FLASH_DEV_NAME, PEDO_PART_OFFSET,    PEDO_PART_SIZE,    0}, \
        {FAL_PART_MAGIC_WORD, "fdb_sleep", RTK_ONCHIP_FLASH_DEV_NAME, SLEEP_PART_OFFSET,   SLEEP_PART_SIZE,   0}, \
        {FAL_PART_MAGIC_WORD, "fdb_hr",    RTK_ONCHIP_FLASH_DEV_NAME, HR_PART_OFFSET,      HR_PART_SIZE,      0}, \
        {FAL_PART_MAGIC_WORD, "fdb_spo2",  RTK_ONCHIP_FLASH_DEV_NAME, SPO2_PART_OFFSET,    SPO2_PART_SIZE,    0}, \
        {FAL_PART_MAGIC_WORD, "bf_data",   RTK_ONCHIP_FLASH_DEV_NAME, BF_DATA_PART_OFFSET, BF_DATA_PART_SIZE, 0}, \
    }

#endif /* _FAL_CFG_H_ */
