#ifndef POSIX_PORT_INTERNAL_H
#define POSIX_PORT_INTERNAL_H

/* Each device port registers its own /dev node; posix_port_init_all() walks
 * them from port/posix/posix_port.c. */
void posix_port_rtc_init(void);
void posix_port_adc_init(void);
void posix_port_spi_init(void);
void posix_port_i2c_init(void);

#endif /* POSIX_PORT_INTERNAL_H */
