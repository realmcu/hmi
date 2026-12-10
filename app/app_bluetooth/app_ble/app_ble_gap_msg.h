#ifndef _BLE_GAP_MSG_APP__
#define _BLE_GAP_MSG_APP__

#ifdef __cplusplus
extern "C" {
#endif

#include <stdbool.h>
#include <stddef.h>

#include "app_msg.h"

/* Single list used by the watch BLE glue. */
struct app_ble_slist_node
{
    struct app_ble_slist_node *next;
};
typedef struct app_ble_slist_node app_ble_slist_t;

static inline void app_ble_slist_append(app_ble_slist_t *l, app_ble_slist_t *n)
{
    struct app_ble_slist_node *node = l;
    while (node->next) { node = node->next; }
    node->next = n;
    n->next = NULL;
}

static inline app_ble_slist_t *app_ble_slist_remove(app_ble_slist_t *l, app_ble_slist_t *n)
{
    struct app_ble_slist_node *node = l;
    while (node->next && node->next != n) { node = node->next; }
    if (node->next != (app_ble_slist_t *)0) { node->next = node->next->next; }
    return l;
}

static inline app_ble_slist_t *app_ble_slist_first(app_ble_slist_t *l)
{
    return l->next;
}

/* GAP IO messages of the BT task. */
void app_bt_handle_bt_io_msg(T_IO_MSG io_msg);

/* Advertisement control (start / current state). */
void app_ble_gap_start_adv(void);
uint8_t app_ble_gap_get_adv_state(void);

#ifdef __cplusplus
}
#endif

#endif /* _BLE_GAP_MSG_APP__ */
