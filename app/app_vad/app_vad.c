/*
 * Copyright (c) 2026, Realtek Semiconductor Corporation
 *
 * SPDX-License-Identifier: LicenseRef-Realtek-5-Clause
 */

/*
 * Hardware VAD front-end.
 *
 * The application level vad_enable() in libaudio.a (the audio framework) is
 * compiled out in this SDK release, so this module drives the HAL VAD engine
 * directly through vad_drv_*.
 *
 * The VAD taps ADC0, the same channel the MIC record track uses, so the codec
 * path must be up before the engine is enabled. VAD2MCU_INT wakes the worker,
 * which checks the detect flag and republishes transitions as EVT_VAD_ACTIVITY;
 * a 600 ms hangover turns the per-frame detect pulses into a stable state.
 */

#include "app_vad.h"

#include <stdbool.h>
#include <stdint.h>

#include <os_msg.h>
#include <os_sched.h>
#include <os_task.h>

#include "address_map.h"
#include "app_event.h"
#include "app_event_defs.h"
#include "trace.h"
#include "vad_driver.h"
#include "vector_table.h"

#define APP_VAD_SAMPLE_RATE   16000
#define APP_VAD_POLL_MS       30
#define APP_VAD_HANGOVER_MS   600
/* The engine reports a short transient right after enable; ignore it. */
#define APP_VAD_STARTUP_MS    300

/* VAD status page (page 3) inside the VADBUF register block. */
#define APP_VAD_DET_REG       0x328
#define APP_VAD_DET_MASK      0x01U
#define APP_VAD_INTR_REG      0x324
#define APP_VAD_INTR_MASK     0x33U /* BIT0|BIT1|BIT4|BIT5, same as the HAL ISR */

#define APP_VAD_TASK_STACK    (4 * 1024)
#define APP_VAD_TASK_PRIORITY 0
#define APP_VAD_RETRY_MS      500
#define APP_VAD_MAX_RETRIES   20
#define APP_VAD_QUEUE_DEPTH   8

typedef enum
{
    APP_VAD_MSG_START = 1,
    APP_VAD_MSG_IRQ,
} app_vad_msg_t;

static void *s_task;
static void *s_msg_q;
static bool s_inited;
static bool s_active;
static bool s_voice;
static uint32_t s_retries;
static uint64_t s_start_ignore_ms;
static uint64_t s_last_det_ms;
static volatile uint32_t s_irqs;
static volatile uint32_t s_irq_status;

static uint32_t app_vad_reg_read(uint32_t offset)
{
    return *(volatile uint32_t *)(VADBUF_BASE + offset);
}

static void app_vad_reg_write(uint32_t offset, uint32_t value)
{
    *(volatile uint32_t *)(VADBUF_BASE + offset) = value;
}

/* Replaces the HAL VAD_Handler so the application hears the engine. The HAL
 * handler only clears the status word, so mirror that and wake the task. */
static void app_vad_isr(void)
{
    const uint32_t status = app_vad_reg_read(APP_VAD_INTR_REG);

    if ((status & APP_VAD_INTR_MASK) != 0U)
    {
        app_vad_reg_write(APP_VAD_INTR_REG, APP_VAD_INTR_MASK);
        s_irq_status = status;
        ++s_irqs;

        app_vad_msg_t msg = APP_VAD_MSG_IRQ;
        (void)os_msg_send(s_msg_q, &msg, 0);
    }

    uint32_t val = app_vad_reg_read(APP_VAD_INTR_REG);
    val &= ~(0x01U | 0x10U);
    app_vad_reg_write(APP_VAD_INTR_REG, val);
}

static void app_vad_publish_activity(bool voice)
{
    const uint8_t activity = voice ? 1u : 0u;

    if (app_event_publish(EVT_VAD_ACTIVITY, &activity, sizeof(activity)) != 0)
    {
        APP_PRINT_WARN0("vad: activity publish failed");
    }
}

static void app_vad_drv_cback(T_VAD_DRV_EVENT event, void *param)
{
    (void)param;
    APP_PRINT_INFO1("vad: engine event %u", (unsigned)event);
}

bool app_vad_start(void)
{
    if (s_active)
    {
        return true;
    }

    if (!vad_drv_init(app_vad_drv_cback))
    {
        APP_PRINT_ERROR0("vad: engine init failed");
        return false;
    }
    (void)RamVectorTableUpdate(VAD2MCU_INT_VECTORn, (IRQ_Fun)app_vad_isr);
    vad_drv_param_config(VAD_DRV_ADC_CHANNEL0, APP_VAD_SAMPLE_RATE);

    if (!vad_drv_enable())
    {
        APP_PRINT_ERROR0("vad: engine enable failed");
        vad_drv_deinit();
        return false;
    }

    s_voice = false;
    s_start_ignore_ms = os_sys_time_get() + APP_VAD_STARTUP_MS;
    s_last_det_ms = 0U;
    s_irqs = 0U;
    s_active = true;
    APP_PRINT_INFO0("vad: HW VAD started");
    return true;
}

void app_vad_stop(void)
{
    if (!s_active)
    {
        return;
    }

    (void)vad_drv_disable();
    vad_drv_deinit();
    s_active = false;
    s_voice = false;
    APP_PRINT_INFO0("vad: HW VAD stopped");
}

bool app_vad_is_active(void)
{
    return s_active;
}

static void app_vad_poll(void)
{
    const uint32_t det = app_vad_reg_read(APP_VAD_DET_REG) & APP_VAD_DET_MASK;
    const uint64_t now = os_sys_time_get();
    bool voice;

    if (now < s_start_ignore_ms)
    {
        return;
    }

    if (det != 0U)
    {
        s_last_det_ms = now;
    }
    voice = (s_last_det_ms != 0U) && ((now - s_last_det_ms) < APP_VAD_HANGOVER_MS);

    if (voice != s_voice)
    {
        s_voice = voice;
        APP_PRINT_INFO2("vad: voice %u det=%u",
                        (unsigned)voice, (unsigned)det);
        app_vad_publish_activity(voice);
    }
}

static void app_vad_irq_handle(void)
{
    const uint32_t det = app_vad_reg_read(APP_VAD_DET_REG) & APP_VAD_DET_MASK;
    const uint32_t irqs = s_irqs;
    const uint64_t now = os_sys_time_get();

    if (irqs <= 10U || (irqs % 100U) == 0U)
    {
        APP_PRINT_INFO2("vad: irq %u st=0x%02x",
                        (unsigned)irqs, (unsigned)s_irq_status);
    }
    if (now < s_start_ignore_ms)
    {
        return;
    }
    if (det != 0U)
    {
        s_last_det_ms = now;
        if (!s_voice)
        {
            s_voice = true;
            APP_PRINT_INFO0("vad: voice 1");
            app_vad_publish_activity(true);
        }
    }
}

static void app_vad_thread_entry(void *param)
{
    (void)param;
    app_vad_msg_t msg;

    while (true)
    {
        const uint32_t wait_ms = s_voice ? APP_VAD_POLL_MS : 0xFFFFFFFFu;

        if (!os_msg_recv(s_msg_q, &msg, wait_ms))
        {
            if (s_active)
            {
                app_vad_poll();
            }
            continue;
        }

        if (msg == APP_VAD_MSG_START)
        {
            s_retries = 0U;
            while (!app_vad_start() && ++s_retries < APP_VAD_MAX_RETRIES)
            {
                os_delay(APP_VAD_RETRY_MS);
            }
            if (!s_active)
            {
                APP_PRINT_ERROR0("vad: HW VAD unavailable");
            }
        }
        else if (msg == APP_VAD_MSG_IRQ)
        {
            app_vad_irq_handle();
        }
    }
}

static void on_audio_ready(app_event_id_t id, const void *payload,
                           size_t len, void *user)
{
    (void)id;
    (void)payload;
    (void)len;
    (void)user;
    app_vad_audio_ready();
}

static int app_vad_init(void)
{
    if (s_inited)
    {
        return 0;
    }

    if (!os_msg_queue_create(&s_msg_q, "vad_msg", APP_VAD_QUEUE_DEPTH,
                             sizeof(app_vad_msg_t)))
    {
        APP_PRINT_ERROR0("vad: queue create failed");
        return -1;
    }
    if (!os_task_create(&s_task, "vad", app_vad_thread_entry, NULL,
                        APP_VAD_TASK_STACK, APP_VAD_TASK_PRIORITY))
    {
        APP_PRINT_ERROR0("vad: task create failed");
        return -1;
    }
    if (app_event_subscribe(EVT_AUDIO_READY, on_audio_ready, NULL) != 0)
    {
        APP_PRINT_ERROR0("vad: audio ready subscription failed");
        return -1;
    }

    s_inited = true;
    APP_PRINT_INFO0("vad: module ready");
    return 0;
}

void app_vad_audio_ready(void)
{
    if (!s_inited)
    {
        APP_PRINT_ERROR0("vad: audio ready before module init");
        return;
    }

    app_vad_msg_t msg = APP_VAD_MSG_START;
    (void)os_msg_send(s_msg_q, &msg, 0);
}

const app_module_t app_vad_module =
{
    .name = "vad",
    .init = app_vad_init,
};

APP_MODULE_REGISTER(app_vad_module, 80);
