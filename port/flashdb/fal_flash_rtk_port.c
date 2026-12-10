/*
 * FAL port for the RTL8762D internal flash.
 *
 * The FAL ops offset is relative to fal_flash_dev.addr, so the physical
 * address is RTK_FLASH_START_ADDR + offset. Reads/writes go through the SDK's
 * flash_*_locked() helpers, which also serialize against DFU/OTA access.
 *
 * Program granularity on this part is a 256-byte page, while FlashDB writes
 * small blobs at arbitrary offsets. write() therefore merges each touched
 * page: read the page, overlay the new bytes, program the whole page. That is
 * safe on NOR because the page was erased first (0xFF) and programming keeps
 * every already-written bit unchanged.
 */
#include <string.h>

#include <fal_def.h>
#include <flash_device.h>
#include <trace.h>

#include "fal_cfg.h"

#define FLASH_PROG_PAGE     256u

static int rtk_flash_init(void)
{
    /* The ROM takes flash_sem with portMAX_DELAY inside flash_lock(); this
     * port is only used from the L2 dispatch task, where that blocking take
     * is not legal (assert in xQueueSemaphoreTake). Dropping the handle makes
     * flash_lock() skip the semaphore (it guards flash_sem != NULL). */
    flash_sem = NULL;
    return 0;
}

static int rtk_flash_read(long offset, uint8_t *buf, size_t size)
{
    const uint32_t abs_addr = RTK_FLASH_START_ADDR + (uint32_t)offset;

    if (!flash_read_locked(abs_addr, (uint32_t)size, buf))
    {
        log_e("flash read failed at 0x%08x (%u)", abs_addr, (unsigned)size);
        return -1;
    }
    return (int)size;
}

static int rtk_flash_write(long offset, const uint8_t *buf, size_t size)
{
    uint32_t abs_addr = RTK_FLASH_START_ADDR + (uint32_t)offset;
    uint8_t  page[FLASH_PROG_PAGE];
    size_t   pos = 0u;

    while (pos < size)
    {
        const uint32_t addr = abs_addr + (uint32_t)pos;
        const uint32_t page_start = addr & ~(FLASH_PROG_PAGE - 1u);
        const uint32_t page_off = addr - page_start;
        size_t n = FLASH_PROG_PAGE - page_off;
        if (n > size - pos)
        {
            n = size - pos;
        }

        if ((page_off == 0u) && (n == FLASH_PROG_PAGE))
        {
            if (!flash_write_locked(addr, FLASH_PROG_PAGE, (uint8_t *)buf + pos))
            {
                log_e("flash write failed at 0x%08x (%u)", addr, FLASH_PROG_PAGE);
                return -1;
            }
        }
        else
        {
            if (!flash_read_locked(page_start, FLASH_PROG_PAGE, page))
            {
                log_e("flash read-modify-write read failed at 0x%08x", page_start);
                return -1;
            }
            memcpy(page + page_off, buf + pos, n);
            if (!flash_write_locked(page_start, FLASH_PROG_PAGE, page))
            {
                log_e("flash write failed at 0x%08x (%u)", page_start, FLASH_PROG_PAGE);
                return -1;
            }
        }
        pos += n;
    }
    return (int)size;
}

static int rtk_flash_erase(long offset, size_t size)
{
    uint32_t addr = RTK_FLASH_START_ADDR + (uint32_t)offset;
    const uint32_t end = addr + (uint32_t)size;

    for (; addr < end; addr += RTK_FLASH_BLOCK_SIZE)
    {
        if (!flash_erase_locked(FLASH_ERASE_SECTOR, addr))
        {
            log_e("flash erase failed at 0x%08x", addr);
            return -1;
        }
    }
    return (int)size;
}

const struct fal_flash_dev rtk_onchip_flash =
{
    .name       = RTK_ONCHIP_FLASH_DEV_NAME,
    .addr       = RTK_FLASH_START_ADDR,
    .len        = RTK_FLASH_SIZE,
    .blk_size   = RTK_FLASH_BLOCK_SIZE,
    .ops        =
    {
        .init   = rtk_flash_init,
        .read   = rtk_flash_read,
        .write  = rtk_flash_write,
        .erase  = rtk_flash_erase,
    },
    .write_gran = RTK_FLASH_WRITE_GRAN,
};
