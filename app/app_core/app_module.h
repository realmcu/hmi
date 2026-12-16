#ifndef __APP_MODULE_H__
#define __APP_MODULE_H__

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief   App layer module contract.
 *
 * Every app-layer sub-module (health / ble / media / ...) defines one
 * @c const @c app_module_t and registers it with @c APP_MODULE_REGISTER().
 * The linker collects every registration into the @c app_module_reg
 * iterable section; @c app_core walks it once, orders the modules by
 * priority and calls each @c init . There is no central module list, so
 * removing a module directory removes its registration automatically.
 *
 * Threading model
 * ---------------
 * The app layer runs on a SINGLE task, @c app_task , created by
 * @c app_core_init() after every module's @c init has returned.
 * Consequences:
 *
 *  - @c init runs on the CALLER thread (main), before @c app_task exists.
 *    It MUST NOT block; it should complete quickly and return.
 *  - After @c init , every event-bus callback the module subscribed to
 *    runs on @c app_task , serially with every other module's callback.
 *    Callbacks therefore MUST NOT block — a stuck callback stalls the
 *    whole app layer.
 *  - Modules do NOT start their own tasks by default. If a module truly
 *    needs long-running work (OTA writes, NN inference) it may create a
 *    dedicated internal task, but that must be an explicit design
 *    decision inside the module — not the default path.
 *
 * init contract
 * -------------
 *  - Subscribe to events, allocate resources, register shell commands.
 *  - MUST NOT @c app_event_publish : the dispatch loop is not running
 *    yet, and even if it were, later modules haven't subscribed. Save
 *    "system ready" style broadcasts for after bring-up.
 *  - Returns 0 on success, non-zero on failure. Failure is logged; the
 *    overall bring-up continues so the watch stays partially usable when
 *    a peripheral fails.
 */
typedef struct app_module
{
    const char *name;              /* short identifier, e.g. "health" */
    int (*init)(void);
} app_module_t;

/* Registration record placed in the .app_modules.init section. */
typedef struct app_module_reg
{
    const app_module_t *module;
    uint8_t prio;                  /* bring-up order, ascending */
} app_module_reg_t;

/**
 * @brief  Register a module for bring-up.
 *
 * @param mod       module descriptor symbol, e.g. @c app_health_module
 * @param priority  bring-up order, lower runs first
 */
#define APP_MODULE_REGISTER(mod, priority)                                      \
    const app_module_reg_t __app_module_reg_##mod                               \
        __attribute__((used, aligned(4), section(".app_modules.init"))) =       \
    {                                                                           \
        &(mod), (priority)                                                      \
    }

#ifdef __cplusplus
}
#endif

#endif /* __APP_MODULE_H__ */
