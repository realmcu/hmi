#ifndef POSIX_PORT_ADC_H
#define POSIX_PORT_ADC_H

#include "posix_ioctl.h"
#include "posix_device.h"

/* Port-specific ioctl: read an external channel with the high-impedance
 * bypass input enabled.  The C18 battery sense sits behind an external
 * divider and must use bypass mode (pin <= 0.9 V); the regular
 * READ_CHANNEL_MV conversion assumes the internal divider.
 *
 * arg: int *channel in, pin millivolts out; returns millivolts.
 */
#define POSIX_ADC_IOCTL_READ_CHANNEL_BYPASS_MV  POSIX_IOC(POSIX_DEVICE_MAGIC_ADC, 8)

#endif /* POSIX_PORT_ADC_H */
