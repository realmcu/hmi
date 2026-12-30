#ifndef APP_PRODUCT_H
#define APP_PRODUCT_H

/* 16-bit product type reported to the phone, both in the BLE advertising
 * manufacturer data and as the model field of the L2 device info response.
 * High byte: category (0x01 wristband, 0x02 watch). Low byte: generation.
 * 0x0001 is reserved: earlier wristband and watch firmware both reported it,
 * so it does not identify a product. Never reuse a released value. */
#define APP_PRODUCT_TYPE_WRISTBAND_GEN1    0x0101u
#define APP_PRODUCT_TYPE_WRISTBAND_GEN2    0x0102u
#define APP_PRODUCT_TYPE_WATCH_GEN1        0x0201u
#define APP_PRODUCT_TYPE_WATCH_GEN2        0x0202u

/* The product this firmware is built for. */
#define APP_PRODUCT_TYPE                   APP_PRODUCT_TYPE_WATCH_GEN2

#endif /* APP_PRODUCT_H */
