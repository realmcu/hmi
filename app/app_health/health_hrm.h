#ifndef __HEALTH_HRM_H__
#define __HEALTH_HRM_H__

#include <stdbool.h>
#include <stdint.h>

#include "app_health_types.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    bool sensor_present;
    bool probed;           /* probe has run at least once */
    bool suspended;
    bool hr_measuring;
    bool hr_valid;
    uint8_t bpm;
    uint8_t hr_status;     /* app_health_reading_status_t */
    uint32_t hr_sample_ms; /* OS tick of the sample in bpm */
    bool wear_known;       /* worn is meaningful only while this is set */
    bool worn;
    bool spo2_measuring;
    uint8_t spo2_status;   /* app_health_reading_status_t */
    bool spo2_raw_valid;
    uint16_t spo2_red;
    uint16_t spo2_ir;
    bool spo2_valid;
    uint8_t spo2_pct;
    uint8_t spo2_max_pct;
    uint8_t spo2_min_pct;
    int last_error;
} app_health_hrm_state_t;

int health_hrm_start(void);
void health_hrm_set_suspended(bool suspended);
void health_hrm_set_wall_sec(uint32_t sec);

void health_hrm_start_heart_rate(void);
void health_hrm_stop_heart_rate(void);
void health_hrm_start_spo2(void);
void health_hrm_stop_spo2(void);

void health_hrm_get_state(app_health_hrm_state_t *out);

/* Take the newest heart-rate reading. False when there was none since the last
 * call. */
bool health_hrm_take_reading(uint8_t *bpm);
/* Latest settled wear reading, kept after the measurement that made it. Loose
 * contact counts as worn. False before the first one. */
bool health_hrm_get_wear_hint(bool *worn, uint32_t *age_ms);

#ifdef __cplusplus
}
#endif

#endif /* __HEALTH_HRM_H__ */
