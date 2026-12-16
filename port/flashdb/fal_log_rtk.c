/*
 * FAL log backend for the RTL8762D build.
 *
 * FlashDB's FAL port defaults FAL_PRINTF to printf(), which pulls in newlib's
 * reentrant allocator (_malloc_r -> _sbrk).  libnosys' _sbrk heap starts at
 * the RTL8762D RTOS heap base, so a FAL log line (the partition table print in
 * fal_partition_init) would corrupt RTOS objects.  Route FAL_PRINTF to the
 * SDK trace port instead.
 */
#include <stdarg.h>
#include <stdio.h>

#include "trace.h"
#include "fal_cfg.h"

int fal_rtk_printf(const char *fmt, ...)
{
    char line[128];
    va_list ap;

    va_start(ap, fmt);
    int n = vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);

    if (n < 0)
    {
        return n;
    }
    DBG_DIRECT("%s", line);
    return n;
}
