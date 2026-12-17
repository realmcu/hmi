#ifndef __APP_HEALTH_H__
#define __APP_HEALTH_H__

#include "app_module.h"
#include "app_health_types.h"

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file  app_health.h
 * @brief Health module: six-axis sensor (LSM6DSO) sampling and tap detection.
 */
extern const app_module_t app_health_module;

/** Latest accelerometer sample, 512 LSB = 1 g (+/-4 g full scale). */
bool app_health_get_accel(int16_t xyz[3]);

/** Latest gyroscope sample, 8.75 mdps/LSB (+/-250 dps full scale). */
bool app_health_get_gyro(int16_t xyz[3]);

#ifdef __cplusplus
}
#endif

#endif /* __APP_HEALTH_H__ */
