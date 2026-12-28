#ifndef _WATCH_L2_CMD_MEASURE_H_
#define _WATCH_L2_CMD_MEASURE_H_

#include "watch_l2_cmd_ids.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* CMD 0x11 spot / real-time measurement, L2 version 0.
 * Wire authority: HoneyProtocol docs/protocol/0x11-measurement.rst.
 *
 * Implemented here: the global measurement status query (0x01/0x02), the
 * heart-rate spot measurement block (0x03..0x07), the SpO2 spot measurement
 * block (0x0D..0x11) and the continuous heart-rate block (0x26..0x2A).
 * Other health types are not supported and stay unanswered. */

#define WATCH_L2_MEAS_STATUS_REQ        0x01u  /* phone -> watch */
#define WATCH_L2_MEAS_STATUS            0x02u  /* watch -> phone */

#define WATCH_L2_MEAS_HR_START          0x03u  /* phone -> watch */
#define WATCH_L2_MEAS_HR_START_RSP      0x04u  /* watch -> phone */
#define WATCH_L2_MEAS_HR_STOP           0x05u  /* phone -> watch */
#define WATCH_L2_MEAS_HR_REALTIME       0x06u  /* watch -> phone */
#define WATCH_L2_MEAS_HR_RESULT         0x07u  /* watch -> phone */

#define WATCH_L2_MEAS_RT_HR_START       0x26u  /* phone -> watch */
#define WATCH_L2_MEAS_RT_HR_START_RSP   0x27u  /* watch -> phone */
#define WATCH_L2_MEAS_RT_HR_STOP        0x28u  /* phone -> watch */
#define WATCH_L2_MEAS_RT_HR_REALTIME    0x29u  /* watch -> phone */
#define WATCH_L2_MEAS_RT_HR_RESULT      0x2Au  /* watch -> phone */

#define WATCH_L2_MEAS_SPO2_START        0x0Du  /* phone -> watch */
#define WATCH_L2_MEAS_SPO2_START_RSP    0x0Eu  /* watch -> phone */
#define WATCH_L2_MEAS_SPO2_STOP         0x0Fu  /* phone -> watch */
#define WATCH_L2_MEAS_SPO2_REALTIME     0x10u  /* watch -> phone */
#define WATCH_L2_MEAS_SPO2_RESULT       0x11u  /* watch -> phone */

/* 0x02 status value. */
#define WATCH_L2_MEAS_STATE_IDLE        0x00u
#define WATCH_L2_MEAS_STATE_ACTIVE      0x01u

/* 0x02 type: 0x05 data type code; heart rate is 0x03. */
#define WATCH_L2_MEAS_TYPE_NONE         0x00u
#define WATCH_L2_MEAS_TYPE_HR           0x03u
#define WATCH_L2_MEAS_TYPE_SPO2         0x05u

#define WATCH_L2_MEAS_INITIATOR_PHONE   0x00u
#define WATCH_L2_MEAS_INITIATOR_WATCH   0x01u

/* Result byte of 0x04 / 0x27 (start responses) and 0x07 / 0x2A. */
#define WATCH_L2_MEAS_RESULT_OK           0x00u
#define WATCH_L2_MEAS_RESULT_BUSY         0x01u /* busy or stopped by request */
#define WATCH_L2_MEAS_RESULT_TIMEOUT      0x02u
#define WATCH_L2_MEAS_RESULT_NOT_WORN     0x03u
#define WATCH_L2_MEAS_RESULT_BAD_CONTACT  0x04u
#define WATCH_L2_MEAS_RESULT_FAULT        0x05u
#define WATCH_L2_MEAS_RESULT_SUSPENDED    0x06u
#define WATCH_L2_MEAS_RESULT_UNSUPPORTED  0x07u

/* 0x06 / 0x29 value when no valid heart rate is available yet. */
#define WATCH_L2_MEAS_HR_INVALID        0xFFu
/* 0x10 value when no validated SpO2 percentage is available yet. */
#define WATCH_L2_MEAS_SPO2_INVALID      0xFFu

typedef struct
{
    uint8_t state;      /* WATCH_L2_MEAS_STATE_* */
    uint8_t type;       /* WATCH_L2_MEAS_TYPE_* */
    uint8_t initiator;  /* WATCH_L2_MEAS_INITIATOR_* */
    uint32_t start_ts;  /* wall-clock seconds; 0 when idle */
} watch_l2_measure_status_t;

void watch_l2_measure_register(void);

/* Snapshot the current measurement session. Reads the firmware state; does
 * not trigger anything. */
bool watch_l2_measure_get_status(watch_l2_measure_status_t *out);

/* Watch-initiated heart-rate spot measurement (e.g. the UI measuring page).
 * Kept separate from the 0x11 handler so the phone sees the real initiator
 * through 0x02. Returns false when another measurement is already active. */
bool watch_l2_measure_start_heart_rate(uint8_t initiator);
bool watch_l2_measure_stop_heart_rate(void);

#ifdef __cplusplus
}
#endif

#endif /* _WATCH_L2_CMD_MEASURE_H_ */
