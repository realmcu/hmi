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
#include "rtl876x.h"
#include "rtl876x_wdg.h"
#include "rtl876x_lib_platform.h"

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

    const uint32_t clk_before = get_cpu_clock();
    const bool clk_100 = set_system_clock(SYSTEM_100MHZ);
    log_uart_retarget();

    DBG_DIRECT("wristband: boot fw %s", VERSION_BUILD_STR);
    DBG_DIRECT("wristband: cpuclk %u -> %u MHz (set100=%d)",
               (unsigned)(clk_before / 1000000u),
               (unsigned)(get_cpu_clock() / 1000000u),
               (int)clk_100);

    /* The core watchdog is left armed after reset with its power-on default
     * timeout (~524 s) even though otp_config.h sets ROM_WATCH_DOG_ENABLE=0.
     * Switch it off explicitly so it does not reset the device periodically. */
    WDG_Disable();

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
