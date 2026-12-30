#ifndef __HEALTH_HRM_H__
#define __HEALTH_HRM_H__

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    bool sensor_present;
    bool hr_measuring;
    bool hr_valid;
    uint8_t bpm;
    uint32_t hr_sample_ms; /* OS tick of the sample in bpm */
    bool wear_known;       /* worn is meaningful only while this is set */
    bool worn;
    int last_error;
} app_health_hrm_state_t;

/* Create/start the VC930x heart-rate task. Called once during health init. */
int health_hrm_start(void);

/* Suspend/resume HR acquisition (low battery). */
void health_hrm_set_suspended(bool suspended);

/* Keep the VC930x running continuously (PPG feed for pinch inference). */
void health_hrm_set_continuous(bool continuous);

/* On-demand start/stop (EVT_HEALTH_MEASURE_REQ). */
void health_hrm_start_heart_rate(void);
void health_hrm_stop_heart_rate(void);

/* Thread-safe snapshot of the latest HR state. */
void health_hrm_get_state(app_health_hrm_state_t *out);

#ifdef __cplusplus
}
#endif

#endif /* __HEALTH_HRM_H__ */
