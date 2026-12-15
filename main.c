/*
 * Wristband application entry.
 *
 * Brings up the app layer (event bus + module registry) on top of the SDK
 * ROM OS, then hands control to the scheduler.
 */
#include "trace.h"
#include "os_sched.h"
#include "otp.h"
#include "otp_config.h"
#include "version.h"

#include "app_core.h"

/* Debug probes readable through SWD while the board runs. */
volatile unsigned int g_boot_rc;

/*
 * The ROM initialises the log UART from the OTP RAM block before main() runs,
 * using the chip default pin (P0_3).  Re-apply the board setting from
 * otp_config.h and re-run the ROM init so the log goes out on LOG_PIN.
 */
static void log_uart_retarget(void)
{
    extern void LOGUARTDriverInit(void);

    OTP->logPin = LOG_PIN;
    OTP->logChannel = LOG_CHANNEL;
    LOGUARTDriverInit();
}

int main(void)
{
    log_uart_retarget();

    DBG_DIRECT("wristband: boot fw %s", VERSION_BUILD_STR);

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
