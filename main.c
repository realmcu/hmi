/*
 * Wristband application entry.
 *
 * Brings up the app layer (event bus + module registry) on top of the SDK
 * ROM OS, then hands control to the scheduler.
 */
#include "trace.h"
#include "os_sched.h"

#include "app_core.h"

int main(void)
{
    DBG_DIRECT("wristband: boot");

    if (app_core_init() != 0)
    {
        DBG_DIRECT("wristband: app_core_init failed");
        for (;;)
        {
        }
    }

    app_core_start();
    os_sched_start();

    return 0;
}
