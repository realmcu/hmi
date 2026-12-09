/*
 * Module registry of the wristband project.
 *
 * The watch keeps its own list in its own repository; this project grows its
 * own modules here, in dependency order (earlier entries init/start first).
 * Add a module by defining its app_module_t and appending it to this list.
 */
#include "app_module.h"
#include <stddef.h>

const app_module_t *const app_module_list[] = { NULL };
const unsigned int app_module_count = 0;
