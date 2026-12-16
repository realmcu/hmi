#ifndef _FAL_CFG_H_
#define _FAL_CFG_H_

#include <stdint.h>

/*
 * FAL configuration for the RTL8762D internal flash.
 *
 * The C18 400K layout has no APP data1; the application data area is the
 * C18 BANK1_SPORT region (0x008FA000, 128 KB). The three FlashDB partitions
 * use its first 64 KB.
 * Offsets below are relative to the FAL device base (RTK_FLASH_START_ADDR).
 */
#define FAL_PART_MAGIC_WORD     0x45503130

#define RTK_FLASH_START_ADDR    0x00800000UL
#define RTK_FLASH_SIZE          0x00800000UL
#define RTK_FLASH_BLOCK_SIZE    0x1000u        /* 4 KB sector */
#define RTK_FLASH_WRITE_GRAN    1u

#define APP_DATA_ADDR           0x008FA000UL   /* flash_map.h: C18 BANK1_SPORT_ADDR */
#define APP_DATA_SIZE           (128u * 1024u)

#define RTK_ONCHIP_FLASH_DEV_NAME   "onchip_flash"

extern const struct fal_flash_dev rtk_onchip_flash;

/* FAL_PRINTF backend, see fal_log_rtk.c (SDK trace port instead of printf). */
int fal_rtk_printf(const char *fmt, ...);

#define FAL_FLASH_DEV_TABLE \
    {                       \
        &rtk_onchip_flash,  \
    }

#define FAL_PART_HAS_TABLE_CFG

#define FAL_PART_OFFSET(addr)   ((addr) - RTK_FLASH_START_ADDR)

#define FAL_PART_TABLE                                                              \
    {                                                                               \
        {FAL_PART_MAGIC_WORD, "env",       RTK_ONCHIP_FLASH_DEV_NAME,               \
         FAL_PART_OFFSET(APP_DATA_ADDR),               16u * 1024u, 0},             \
        {FAL_PART_MAGIC_WORD, "fdb_tsdb1", RTK_ONCHIP_FLASH_DEV_NAME,               \
         FAL_PART_OFFSET(APP_DATA_ADDR) + 16u * 1024u, 16u * 1024u, 0},             \
        {FAL_PART_MAGIC_WORD, "bf_data",   RTK_ONCHIP_FLASH_DEV_NAME,               \
         FAL_PART_OFFSET(APP_DATA_ADDR) + 32u * 1024u, 32u * 1024u, 0},             \
    }

#endif /* _FAL_CFG_H_ */
