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

#include <stdbool.h>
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
 * Other health history domains.
 *
 * Each domain lives in its own FlashDB TSDB and has its own persisted
 * read watermark; the wire layouts mirror HoneyProtocol 0x05 data records.
 * -------------------------------------------------------------- */

typedef struct
{
    uint32_t ts;        /* state-entry wall clock seconds */
    uint8_t  state;     /* 0=unworn 1=deep 2=light 3=awake 4=REM */
    uint8_t  flags;     /* bit0 = time backfilled */
    uint16_t reserved;
} __attribute__((packed)) health_sleep_record_t;

_Static_assert(sizeof(health_sleep_record_t) == 8,
               "health_sleep_record_t must stay 8 bytes");

typedef struct
{
    uint32_t ts;
    uint8_t  bpm;
} __attribute__((packed)) health_hr_record_t;

_Static_assert(sizeof(health_hr_record_t) == 5,
               "health_hr_record_t must stay 5 bytes");

typedef struct
{
    uint32_t ts;
    uint8_t  current_pct;
    uint8_t  max_pct;
    uint8_t  min_pct;   /* 0xFF when unavailable */
} __attribute__((packed)) health_spo2_record_t;

_Static_assert(sizeof(health_spo2_record_t) == 7,
               "health_spo2_record_t must stay 7 bytes");

#define HEALTH_SLEEP_STATE_UNWORN  0x00u
#define HEALTH_SLEEP_STATE_DEEP    0x01u
#define HEALTH_SLEEP_STATE_LIGHT   0x02u
#define HEALTH_SLEEP_STATE_AWAKE   0x03u
#define HEALTH_SLEEP_STATE_REM     0x04u
#define HEALTH_SLEEP_FLAG_BACKFILL (1u << 0)
/* Set on the wake that ends a night recorded without a gap. Sleep may still
 * resume after it; that night then ends at a later wake with its own flag. The
 * sync overview reads it from the newest record. */
#define HEALTH_SLEEP_FLAG_WHOLE_NIGHT_COMPLETE (1u << 1)

#define HEALTH_SPO2_INVALID_PCT    0xFFu

/* History domain identifiers; values match HoneyProtocol 0x05 sync keys. */
typedef enum
{
    APP_HEALTH_DOMAIN_PEDO  = 0x01,
    APP_HEALTH_DOMAIN_SLEEP = 0x02,
    APP_HEALTH_DOMAIN_HR    = 0x03,
    APP_HEALTH_DOMAIN_SPO2  = 0x05,
    APP_HEALTH_DOMAIN_WORKOUT = 0x0A, /* KV log, not a TSDB */
} app_health_domain_t;

/* Read-only per-domain view backing the sync overview. All timestamps are
 * wall-clock seconds; 0 means none/unavailable. */
typedef struct
{
    uint32_t retained_first_ts; /* earliest record in the domain TSDB */
    uint32_t retained_last_ts;  /* latest record in the domain TSDB */
    uint32_t confirmed_ts;      /* persisted sync watermark */
    uint32_t first_pending_ts;  /* first unconfirmed record (resume point) */
    uint32_t pending_count;     /* records newer than confirmed_ts */
    uint32_t last_success_ts;   /* wall time of the last successful commit */
    bool     whole_night_complete; /* sleep: newest record has the whole-night flag */
} health_domain_overview_t;

/* --------------------------------------------------------------
 * Aggregated view of "today so far", rendered on demand from
 * health_worker's RAM accumulator. Never persisted.
 * -------------------------------------------------------------- */
typedef struct
{
    uint32_t steps;
    uint32_t distance_m;
    uint32_t calories_dkcal;
    uint16_t active_minutes; /* minutes with >= HEALTH_ACTIVE_MINUTE_STEPS steps */
    uint8_t  hr_bpm;         /* latest valid HR today, HEALTH_ROLLUP_HR_NONE if none */
    uint32_t hr_ts;          /* wall-clock seconds of that HR, HEALTH_ROLLUP_HR_TS_NONE if none */
} health_daily_rollup_t;

/* Activity summed over part of one local day. */
typedef struct
{
    uint32_t steps;
    uint32_t distance_m;
    uint32_t calories_dkcal;
    uint16_t buckets;   /* sampled 15-minute buckets, 0 = no data */
    int16_t  first_min; /* start of the earliest one, minutes since midnight;
                         * -1 when there is none */
} health_activity_span_t;

/* What is known about one night. */
typedef enum
{
    APP_HEALTH_NIGHT_NONE      = 0,
    APP_HEALTH_NIGHT_ANALYZING = 1, /* asleep now; the figures are not final */
    APP_HEALTH_NIGHT_GAP       = 2, /* part of the sleep was not recorded */
    APP_HEALTH_NIGHT_COMPLETE  = 3,
} app_health_night_state_t;

/* One night's sleep. Times are wall-clock seconds, 0 when there is none; an
 * unrecorded stretch counts in no total. */
typedef struct
{
    uint32_t start;
    uint32_t end;
    uint16_t deep_min;
    uint16_t light_min;
    uint16_t rem_min;
    uint16_t awake_min; /* between falling asleep and the final wake */
    uint16_t stages;
    uint8_t  state;     /* app_health_night_state_t */
} health_night_t;

/* A stage lasts until the next one starts, the last until the night ends. */
typedef struct
{
    uint32_t start;
    uint8_t  state; /* HEALTH_SLEEP_STATE_*; UNWORN = not recorded */
} app_health_sleep_stage_t;

/* Sensor assembly / runtime state, exposed as sensor/<name>/state (int). */
typedef enum
{
    APP_HEALTH_SENSOR_UNSUPPORTED = 0,
    APP_HEALTH_SENSOR_NOT_STARTED = 1,
    APP_HEALTH_SENSOR_ACQUIRING   = 2,
    APP_HEALTH_SENSOR_SUSPENDED   = 3,
    APP_HEALTH_SENSOR_FAULT       = 4,
} app_health_sensor_state_t;

/* Why the latest reading exists or not, exposed as
 * health/heart_rate/status and health/spo2/status (int). */
typedef enum
{
    APP_HEALTH_READING_NONE        = 0,
    APP_HEALTH_READING_PENDING     = 1, /* measuring, no value yet */
    APP_HEALTH_READING_VALID       = 2,
    APP_HEALTH_READING_NOT_WORN    = 3,
    APP_HEALTH_READING_BAD_CONTACT = 4,
    APP_HEALTH_READING_TIMEOUT     = 5,
    APP_HEALTH_READING_FAULT       = 6,
    APP_HEALTH_READING_SUSPENDED   = 7,
    APP_HEALTH_READING_UNSUPPORTED = 8, /* SpO2 wear ok, no % algorithm yet */
} app_health_reading_status_t;

#define HEALTH_ROLLUP_HR_NONE      0xFFu
#define HEALTH_ROLLUP_HR_TS_NONE   UINT32_MAX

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
