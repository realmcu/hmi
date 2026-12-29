/* Double-pinch inference module.
 *
 * Initial deployment stage: bring up TFLM on the embedded apple_cnn_lite
 * model and run one boot-time probe.  The IMU/PPG windowing and inference
 * task will be layered on top in the next step. */
#include "app_pinch.h"
#include "pinch_predictor.h"

#include "app_log.h"

#include <stdint.h>

#include <trace.h>

APP_LOG_MODULE_REGISTER(app_pinch);

volatile unsigned int g_pinch_probe_rc;
volatile unsigned int g_pinch_arena_used;

static int app_pinch_init(void)
{
    DBG_DIRECT("PINCH: model probe start");
    g_pinch_probe_rc = (unsigned int)pinch_predictor_probe();
    g_pinch_arena_used = (unsigned int)pinch_predictor_arena_used();
    DBG_DIRECT("PINCH: probe rc=%d arena=%d",
               (int)g_pinch_probe_rc, (int)g_pinch_arena_used);
    return 0;
}

const app_module_t app_pinch_module =
{
    .name = "pinch",
    .init = app_pinch_init,
};

APP_MODULE_REGISTER(app_pinch_module, 140);
