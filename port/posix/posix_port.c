/*
 * POSIX device bring-up for this product. Registering a port is cheap: the
 * drivers defer their hardware setup until the device is opened.
 */
#include <stdbool.h>

#include "posix_port.h"
#include "posix_port_internal.h"

static bool s_ports_ready;

int posix_port_init_all(void)
{
    if (s_ports_ready)
    {
        return 0;
    }

    posix_port_lock_init();
    posix_port_rtc_init();
    posix_port_adc_init();
    posix_port_spi_init();
    posix_port_i2c_init();
    posix_port_gpio_init();
    posix_port_pwm_init();
    posix_port_motor_init();
    posix_port_uart_init();

    s_ports_ready = true;
    return 0;
}
