/*
 * POSIX framework hooks for this OS: the device table is shared by several
 * tasks (BT, L2 dispatch, timers), so the core lock is a real mutex; the
 * defaults in posix_device.c are no-ops for bare-metal ports.
 */
#include <stdint.h>

#include "posix.h"
#include "posix_device.h"

#include <os_sync.h>

#include "posix_port_internal.h"

#define POSIX_WAIT_FOREVER  0xFFFFFFFFu

static void *s_posix_mutex;

void posix_port_lock_init(void)
{
    if (s_posix_mutex == NULL)
    {
        (void)os_mutex_create(&s_posix_mutex);
    }
}

void posix_lock(void)
{
    if (s_posix_mutex != NULL)
    {
        (void)os_mutex_take(s_posix_mutex, POSIX_WAIT_FOREVER);
    }
}

void posix_unlock(void)
{
    if (s_posix_mutex != NULL)
    {
        (void)os_mutex_give(s_posix_mutex);
    }
}

int posix_port_in_isr(void)
{
    return (__get_IPSR() != 0u) ? 1 : 0;
}
