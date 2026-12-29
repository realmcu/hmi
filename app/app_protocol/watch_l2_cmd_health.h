#ifndef _WATCH_L2_CMD_HEALTH_H_
#define _WATCH_L2_CMD_HEALTH_H_

#include "watch_l2_cmd_ids.h"
#include "app_workout.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* CMD 0x05, L2 version 1. Wire authority: HoneyProtocol
 * docs/protocol/0x05-data.rst. */
#define WATCH_L2_HEALTH_VER             0x10u

#define WATCH_L2_HEALTH_KEY_REQUEST_ALL  0x00u
#define WATCH_L2_HEALTH_KEY_ACTIVITY_REQ 0x01u
#define WATCH_L2_HEALTH_KEY_SLEEP_REQ    0x02u
#define WATCH_L2_HEALTH_KEY_HR_REQ       0x03u
#define WATCH_L2_HEALTH_KEY_SPO2_REQ     0x05u
#define WATCH_L2_HEALTH_KEY_WORKOUT_REQ  0x0Au
#define WATCH_L2_HEALTH_KEY_DEVICE_INFO_REQ 0x0Bu
#define WATCH_L2_HEALTH_KEY_ACTIVITY     0x21u
#define WATCH_L2_HEALTH_KEY_SLEEP        0x22u
#define WATCH_L2_HEALTH_KEY_HR           0x23u
#define WATCH_L2_HEALTH_KEY_SPO2         0x25u
#define WATCH_L2_HEALTH_KEY_WORKOUT      0x2Au
#define WATCH_L2_HEALTH_KEY_DEVICE_INFO  0x2Bu
#define WATCH_L2_HEALTH_KEY_SYNC_START   0x40u
#define WATCH_L2_HEALTH_KEY_SYNC_END     0x41u
#define WATCH_L2_HEALTH_KEY_SYNC_ACK     0x42u
#define WATCH_L2_HEALTH_KEY_TODAY_REQ    0x60u
#define WATCH_L2_HEALTH_KEY_TODAY_DATA   0x61u
#define WATCH_L2_HEALTH_KEY_TODAY_POLICY_REQ 0x62u
#define WATCH_L2_HEALTH_KEY_TODAY_POLICY_RSP 0x63u

#define WATCH_L2_HEALTH_TODAY_POLICY_LEN 7u

#define WATCH_L2_HEALTH_REC_SIZE        18u
#define WATCH_L2_HEALTH_RECS_MAX        8u

void watch_l2_health_register(void);
bool watch_l2_health_sync_is_active(void);

/* Read-only multi-domain sync overview for the UI/sysval bridge. */
typedef enum
{
    WATCH_L2_HEALTH_SYNC_IDLE = 0,
    WATCH_L2_HEALTH_SYNC_COUNTING,
    WATCH_L2_HEALTH_SYNC_TRANSFERRING,
    WATCH_L2_HEALTH_SYNC_WAIT_ACK,
    WATCH_L2_HEALTH_SYNC_COMMITTING,
} watch_l2_health_sync_state_t;

typedef enum
{
    WATCH_L2_HEALTH_SYNC_REASON_NONE = 0,
    WATCH_L2_HEALTH_SYNC_REASON_DISCONNECTED,
    WATCH_L2_HEALTH_SYNC_REASON_ACK_TIMEOUT,
    WATCH_L2_HEALTH_SYNC_REASON_READ_FAILED,
    WATCH_L2_HEALTH_SYNC_REASON_SEND_FAILED,
    WATCH_L2_HEALTH_SYNC_REASON_COMMIT_FAILED,
} watch_l2_health_sync_reason_t;

typedef enum
{
    WATCH_L2_HEALTH_DOMAIN_ACTIVITY = 0,
    WATCH_L2_HEALTH_DOMAIN_SLEEP,
    WATCH_L2_HEALTH_DOMAIN_HR,
    WATCH_L2_HEALTH_DOMAIN_SPO2,
    WATCH_L2_HEALTH_DOMAIN_WORKOUT, /* last: data keys go out ascending */
    WATCH_L2_HEALTH_DOMAIN_COUNT,
} watch_l2_health_domain_t;

typedef struct
{
    uint32_t retained_first_ts;
    uint32_t retained_last_ts;
    uint32_t transfer_first_ts;
    uint32_t transfer_last_ts;
    uint32_t confirmed_ts;
    uint32_t resume_ts;
    uint32_t pending_count;
    uint32_t last_success_ts;
    bool     waiting_ack;
    bool     complete;
} watch_l2_health_domain_overview_t;

typedef struct
{
    watch_l2_health_sync_state_t state;
    watch_l2_health_sync_reason_t reason;
    bool     retryable;
    uint32_t session_total;
    uint32_t session_sent;
    watch_l2_health_domain_overview_t domain[WATCH_L2_HEALTH_DOMAIN_COUNT];
} watch_l2_health_sync_overview_t;

/* Wire form of one workout summary (31 bytes), shared with 0x11 key 0x64.
 * Returns the number of bytes written to @p out. */
uint16_t watch_l2_health_encode_workout(const app_workout_record_t *record,
                                        uint8_t *out);

/* Snapshot the current sync status. Never modifies sync cursors. */
bool watch_l2_health_get_sync_overview(watch_l2_health_sync_overview_t *out);

/* Watch-side retry trigger: clears an interrupted/commit-failed state so the
 * next phone pull resumes from the confirmed watermark immediately. The
 * protocol has no device-initiated sync request key. */
bool watch_l2_health_retry_sync(void);

#ifdef __cplusplus
}
#endif

#endif /* _WATCH_L2_CMD_HEALTH_H_ */
