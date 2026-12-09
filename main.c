/*
 * Minimal wristband application.
 *
 * Prints one line through the SDK log path (ROM log_direct) and then idles.
 */
#include "trace.h"

int main(void)
{
    DBG_DIRECT("wristband: hello from main.c");

    for (;;)
    {
    }
}
