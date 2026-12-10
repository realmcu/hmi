/*
 * Stubs for the watch OTA API used by app_protocol.
 *
 * The real implementation lives in app_ota (watch only, RTL87x3G). For the
 * RTL8762D bring-up the version table simply reports no images.
 */
#include <stdint.h>
#include <string.h>

#include "ota_ext.h"

void app_ota_get_img_version(uint8_t *p_data, uint8_t bank)
{
    (void)bank;
    if (p_data != NULL)
    {
        p_data[0] = 0u;     /* number of image records */
    }
}
