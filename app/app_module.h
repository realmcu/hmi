#ifndef APP_MODULE_H
#define APP_MODULE_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Application module contract.
 *
 * Modules are project owned: every product writes its own set under app/.
 * init() runs once on the app task before the event loop starts, start()
 * runs right after all modules finished init(). Either hook may be NULL.
 * Both run on the app task, so they must not block.
 */
typedef struct
{
    const char *name;
    int (*init)(void);
    int (*start)(void);
} app_module_t;

/* Provided by the project's app_modules.c, in dependency order. */
extern const app_module_t *const app_module_list[];
extern const unsigned int app_module_count;

#ifdef __cplusplus
}
#endif

#endif /* APP_MODULE_H */
