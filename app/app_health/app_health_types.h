#ifndef __APP_HEALTH_TYPES_H__
#define __APP_HEALTH_TYPES_H__

/*
 * app_health_types.h
 *
 * Value types shared between app_health and the modules that consume its
 * data (the L2 protocol encoder, in particular). Keeping the types here
 * lets consumers depend on the data layout without depending on the
 * app_health module API.
 */

#include <stdint.h>
#include <stddef.h>
#include "app_event_defs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* --------------------------------------------------------------
 * On-flash record layout (18 B).
 *
 * The exact byte layout is part of the storage ABI: TSDB records already
 * on the device from a previous firmware version must still parse.
 * -------------------------------------------------------------- */
typedef struct
{
    uint32_t ts;            /* natural 15-minute bucket start, wall seconds */
    uint16_t steps;         /* clipped to 0xFFFF                            */
    uint16_t distance_m;    /* metres, clipped to 0xFFFF                    */
    uint16_t calories_dkcal; /* 0.1 kcal units, clipped to 0xFFFF           */
    uint8_t  hr_avg;        /* bpm - 0 when hr not implemented yet          */
    uint8_t  bucket_min;    /* always HEALTH_BUCKET_MIN today, kept for     */
    /*  forward-compat if product ever changes it   */
    uint8_t  mode;          /* 0=walk 1=run 2=invalid (gsa_pedo_info.mode)  */
    uint8_t  flags;         /* HEALTH_RECORD_FLAG_*                         */
    uint32_t reserved;      /* pad to 18 bytes; future field growth room    */
} __attribute__((packed)) health_pedo_record_t;

#define HEALTH_RECORD_FLAG_HAS_HR          (1u << 0)
#define HEALTH_RECORD_FLAG_PARTIAL_BUCKET  (1u << 1)

_Static_assert(sizeof(health_pedo_record_t) == 18,
               "health_pedo_record_t must stay 18 bytes; flash layout depends on it");

/* --------------------------------------------------------------
 * Aggregated view of "today so far", rendered on demand from
 * health_worker's RAM accumulator. Never persisted.
 * -------------------------------------------------------------- */
typedef struct
{
    uint32_t steps;
    uint32_t distance_m;
    uint32_t calories_dkcal;
} health_daily_rollup_t;

/* EVT_HEALTH_MEASURE_REQ value. */
#define APP_HEALTH_REQ_HR_START  EVT_HEALTH_REQ_HR_START
#define APP_HEALTH_REQ_HR_STOP   EVT_HEALTH_REQ_HR_STOP

/* EVT_HEALTH_DATA_REQ.op. */
#define APP_HEALTH_OP_RESET      EVT_HEALTH_OP_RESET
#define APP_HEALTH_OP_COUNT      EVT_HEALTH_OP_COUNT
#define APP_HEALTH_OP_NEXT       EVT_HEALTH_OP_NEXT
#define APP_HEALTH_OP_COMMIT     EVT_HEALTH_OP_COMMIT
#define APP_HEALTH_OP_TODAY      EVT_HEALTH_OP_TODAY

#ifdef __cplusplus
}
#endif

#endif /* __APP_HEALTH_TYPES_H__ */
