#include <stddef.h>

#include "os_task.h"

#include "app_core.h"
#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"
#include "app_module.h"

#define APP_TASK_NAME       "wristbandApp"
#define APP_TASK_STACK      1024u
#define APP_TASK_PRIORITY   3u

static void *s_app_task;

static void app_task(void *p_param)
{
    (void)p_param;
    app_event_dispatch_forever();
}

int app_core_init(void)
{
    if (!app_event_bus_init())
    {
        APP_LOG("event queue create failed");
        return -1;
    }

    for (unsigned int i = 0; i < app_module_count; i++)
    {
        const app_module_t *module = app_module_list[i];

        if ((module != NULL) && (module->init != NULL))
        {
            int rc = module->init();
            if (rc != 0)
            {
                APP_LOG("%s init failed (%d)", (module->name != NULL) ? module->name : "?", rc);
                return -2;
            }
        }
    }

    if (!os_task_create(&s_app_task, APP_TASK_NAME, app_task, NULL,
                        APP_TASK_STACK, APP_TASK_PRIORITY))
    {
        APP_LOG("app task create failed");
        return -3;
    }

    return 0;
}

void app_core_start(void)
{
    for (unsigned int i = 0; i < app_module_count; i++)
    {
        const app_module_t *module = app_module_list[i];

        if ((module != NULL) && (module->start != NULL))
        {
            int rc = module->start();
            if (rc != 0)
            {
                APP_LOG("%s start failed (%d)", (module->name != NULL) ? module->name : "?", rc);
            }
        }
    }

    (void)app_event_publish(APP_EVT_APP_STARTED, NULL, 0);
}
