#ifndef __APP_POWER_H__
#define __APP_POWER_H__

#include "app_module.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @file  app_power.h
 * @brief Battery gauge and charging state.
 */
extern const app_module_t app_power_module;

/** Copy the latest battery percentage. False until the charger reports one. */
bool app_power_get_battery(uint8_t *percent);

/** Copy the latest charger state as a boolean. False until first report. */
bool app_power_get_charging(bool *charging);

/* Charger state values used by the L2 status reply. */
#define APP_POWER_CHG_NONE       0u
#define APP_POWER_CHG_CHARGING   1u
#define APP_POWER_CHG_FULL       2u

/** Copy the latest charger state as 0 (none), 1 (charging) or 2 (full). */
bool app_power_get_charger_state(uint8_t *state);

/** Copy the latest internal VBAT measurement in millivolts. */
bool app_power_get_voltage_mv(int16_t *millivolts);

#ifdef __cplusplus
}
#endif

#endif /* __APP_POWER_H__ */
