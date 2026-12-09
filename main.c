/*
 * Wristband application entry.
 *
 * Brings up the app layer (event bus + module registry) on top of the SDK
 * ROM OS, then hands control to the scheduler.
 */
#include "trace.h"
#include "os_sched.h"

#include "app_core.h"

/* Debug probes readable through SWD while the board runs. */
volatile unsigned int g_boot_rc;

int main(void)
{
    DBG_DIRECT("wristband: boot");

    int boot_rc = app_core_boot();
    g_boot_rc = (unsigned int)boot_rc;
    if (boot_rc != 0)
    {
        DBG_DIRECT("wristband: app_core_boot failed");
        for (;;)
        {
        }
    }

    os_sched_start();

    return 0;
}
