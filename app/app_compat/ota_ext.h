#ifndef OTA_EXT_H
#define OTA_EXT_H

#include <stdint.h>

/* Image ids reported by app_ota_get_img_version(). */
#define IMG_MCUAPP      0x0001u
#define IMG_UPPERSTACK  0x0002u
#define IMG_PATCH       0x0003u

void app_ota_get_img_version(uint8_t *p_data, uint8_t bank);

#endif /* OTA_EXT_H */
