/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#ifndef WIFI_UPDATE_FIRMWARE_H_
#define WIFI_UPDATE_FIRMWARE_H_

#include <stdint.h>

/* The z2plus Wi-Fi firmware image is stored at the start of the 8783's
 * partition_userdata1 (flash offset 0x4D1000, 3 MB). */
#define WIFI_FW_IMAGE_ADDR   0x704D1000U
#define WIFI_FW_IMAGE_MAX    (3U * 1024U * 1024U)

/* Header prepended to the raw z2plus image (see scripts/pack-wifi-firmware.py). */
struct wifi_fw_image_hdr
{
    uint8_t  magic[8];      /* "WIFIFW01" */
    uint32_t length;        /* payload size in bytes */
    uint32_t flash_offset;  /* z2plus flash offset of the payload */
    uint32_t crc32;         /* CRC-32 of the payload (0 = skip check) */
    uint32_t reserved[3];
};

#define WIFI_FW_IMAGE_HDR_SIZE   sizeof(struct wifi_fw_image_hdr)

/* Power cycle the z2plus module through WL_PWEN (P6_4). */
void wifi_power_cycle(void);

/* Update the z2plus Wi-Fi firmware stored in the 8783 flash over uart3.
 *
 * Keeps Z2 GPIO_0 (P5_6, TEST_MODE_SEL) high across a power cycle to enter
 * the ROM UART download mode, then runs the Ameba PG protocol: ping, disable
 * watchdog, bump uart to 1 Mbaud, load the ROM flash loader, write the image
 * with XMODEM, and finally power cycle the z2plus back into normal boot.
 *
 * Returns 0 on success, a negative errno otherwise. */
int wifi_update_firmware(void);

#endif /* WIFI_UPDATE_FIRMWARE_H_ */
