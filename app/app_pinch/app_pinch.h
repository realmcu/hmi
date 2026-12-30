#ifndef __APP_PINCH_H__
#define __APP_PINCH_H__

#include "app_module.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

extern const app_module_t app_pinch_module;

/* 104 Hz LSM6DSO pair (accel 512 LSB/g, gyro 8.75 mdps/LSB). */
void app_pinch_feed_imu(const int16_t accel[3], const int16_t gyro[3],
                        uint32_t sample_ms);

/* VC930x PPG sample (sigppg raw count, 25 Hz). */
void app_pinch_feed_ppg(uint32_t ppg_raw, uint32_t sample_ms);

/* Last window probability (percent) and number of detected pinch events. */
uint8_t app_pinch_last_percent(void);
uint32_t app_pinch_event_count(void);

#ifdef __cplusplus
}
#endif

#endif /* __APP_PINCH_H__ */
