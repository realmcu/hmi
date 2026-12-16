/*
 * app_core.c
 *
 * Single-shot bring-up:
 *
 *   app_core_init() ─┬─ app_event_bus_init()   (create the msgq)
 *                    ├─ for each APP_MODULE_REGISTER() module : m->init()
 *                    │      failures are logged and skipped, bring-up
 *                    │      continues so a broken peripheral doesn't
 *                    │      brick the whole watch
 *                    └─ os_task_create(app_task) which runs the event
 *                          dispatch loop forever
 *
 * After app_core_init() returns, main() may exit — app_task keeps the
 * app layer running.
 */

#include "app_core.h"
#include "app_module.h"
#include "app_event.h"
#include "app_log.h"

#include <os_task.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

APP_LOG_MODULE_REGISTER(app_core);

/* Room for every module registered with APP_MODULE_REGISTER(). */
#define APP_MODULE_MAX  32u

/* Boundaries of the module registration table, provided by app.ld. */
extern const app_module_reg_t _app_module_reg_list_start[];
extern const app_module_reg_t _app_module_reg_list_end[];

/* Handle for the single app-layer task. Kept for future stop/inspection. */
static void *s_app_task_handle;

/* Debug probe readable through SWD while the board runs. */
volatile unsigned int g_task_entered;

/**
 * @brief  Gather the self-registered modules, order by priority and init.
 *
 * APP_MODULE_REGISTER() drops a record per module into the app_module_reg
 * iterable section; a deleted module directory simply contributes no record.
 */
static void app_modules_init_all(void)
{
    const app_module_t *order[APP_MODULE_MAX];
    uint8_t prio[APP_MODULE_MAX];
    size_t n = 0u;

    for (const app_module_reg_t *reg = _app_module_reg_list_start;
         (uintptr_t)reg < (uintptr_t)_app_module_reg_list_end; ++reg)
    {
        if (reg->module == NULL || n >= APP_MODULE_MAX)
        {
            continue;
        }
        size_t i = n;
        while (i > 0u && prio[i - 1u] > reg->prio)
        {
            order[i] = order[i - 1u];
            prio[i] = prio[i - 1u];
            i--;
        }
        order[i] = reg->module;
        prio[i] = reg->prio;
        n++;
    }

    for (size_t i = 0u; i < n; ++i)
    {
        const app_module_t *m = order[i];
        if (m == NULL || m->name == NULL)
        {
            continue;
        }
        APP_LOGI("init %s", TRACE_STRING(m->name));
        if (m->init != NULL)
        {
            int rc = m->init();
            if (rc != 0)
            {
                APP_LOGE("init %s failed rc=%d", TRACE_STRING(m->name), rc);
            }
        }
    }
}

/**
 * @brief  app_task entry — trampoline into the event dispatch loop.
 *
 * OSIF requires @c void(*)(void*) ; app_event_run_forever is @c void(void) .
 * The task never returns; the loop lives inside the event bus so the
 * queue handle and subscription table stay encapsulated there.
 */
static void app_task_body(void *param)
{
    (void)param;
    g_task_entered = 1u;
    APP_LOGI("app_task entered");
    /* RTL8762D: the ROM OSIF is only usable once the scheduler runs, so the
     * queue and module bring-up happen here instead of on the main thread. */
    (void)app_core_init();
    app_event_run_forever();
    /* Not reached under normal operation. */
    APP_LOGE("app_task exited — this should never happen");
}

int app_core_init(void)
{
    APP_LOGI("init begin");

    if (app_event_bus_init() != 0)
    {
        APP_LOGE("event bus init failed");
        return -1;
    }

    app_modules_init_all();

    /* log_direct() flushes the buffered APP_PRINT_* entries; without it they
     * only leave the buffer on DLPS entry. */
    DBG_DIRECT("wristband: app ready");

    return 0;
}

int app_core_boot(void)
{
    bool ok = os_task_create(&s_app_task_handle,
                             APP_TASK_NAME,
                             app_task_body,
                             NULL,
                             APP_TASK_STACK_SIZE,
                             APP_TASK_PRIORITY);
    if (!ok)
    {
        APP_LOGE("failed to create %s", TRACE_STRING(APP_TASK_NAME));
        return -1;
    }
    return 0;
}
