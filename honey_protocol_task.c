#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include <os_task.h>
#include <os_msg.h>
#include "honey_protocol.h"
#include "honey_protocol_internal.h"
#include "honey_protocol_task.h"
#include "honey_protocol_log.h"
#include <os_sched.h>

#define HONEY_PROTOCOL_RECEIVE_TASK_STACK_SIZE  3072
#define HONEY_PROTOCOL_RECEIVE_TASK_PRIORITY    3

#define HONEY_PROTOCOL_SEND_TASK_STACK_SIZE     1024
#define HONEY_PROTOCOL_SEND_TASK_PRIORITY       3

#define HONEY_PROTOCOL_ACK_TASK_STACK_SIZE      1024
#define HONEY_PROTOCOL_ACK_TASK_PRIORITY        3

#define HONEY_PROTOCOL_HANDLER_TASK_STACK_SIZE  2560
#define HONEY_PROTOCOL_HANDLER_TASK_PRIORITY    3

#define HONEY_PROTOCOL_QUEUE_SIZE               16
#define HONEY_PROTOCOL_TX_QUEUE_SIZE            16
#define HONEY_PROTOCOL_ACK_QUEUE_SIZE           16

static void *s_receive_task_handle;
static void *s_send_task_handle;
static void *s_ack_task_handle;
static void *s_handler_task_handle;
static void *s_handler_queue_handle;
static void *s_tx_queue_handle;
static void *s_ack_queue_handle;
static honey_protocol_frame_cb_t s_frame_cb;

typedef enum
{
    HONEY_PROTOCOL_MSG_FRAME = 0,
    HONEY_PROTOCOL_MSG_CALL,
} honey_protocol_msg_type_t;

typedef struct
{
    uint16_t type;
    union
    {
        struct
        {
            uint8_t *p_data;
            uint16_t len;
        } frame;
        struct
        {
            honey_protocol_dispatch_fn_t fn;
            void *arg;
        } call;
    } u;
} honey_protocol_msg_t;

typedef struct
{
    uint16_t len;
    bool ack_required;
    uint8_t data[];
} honey_protocol_async_send_t;

typedef struct
{
    uint16_t seq;
    bool     ok;
} honey_protocol_ack_msg_t;

static void honey_protocol_receive_task(void *p_param)
{
    uint8_t buf[HONEY_PROTOCOL_MAX_PAYLOAD_LEN + 8]; /* max frame length */

    os_delay(1000); /* wait for system to be ready */

    while (true)
    {
        int n = honey_protocol_receive(buf, sizeof(buf));
        if (n > 0)
        {
            honey_protocol_handle(buf, (uint16_t)n);
        }
    }
}

static void honey_protocol_handler_task(void *p_param)
{
    honey_protocol_msg_t msg;

    while (true)
    {
        if (os_msg_recv(s_handler_queue_handle, &msg, 0xFFFFFFFF) != true)
        {
            continue;
        }

        switch (msg.type)
        {
        case HONEY_PROTOCOL_MSG_FRAME:
            if (s_frame_cb != NULL)
            {
                s_frame_cb(msg.u.frame.p_data, msg.u.frame.len);
            }
            free(msg.u.frame.p_data);
            break;

        case HONEY_PROTOCOL_MSG_CALL:
            if (msg.u.call.fn != NULL)
            {
                msg.u.call.fn(msg.u.call.arg);
            }
            break;

        default:
            break;
        }
    }
}

static void honey_protocol_send_task(void *p_param)
{
    honey_protocol_async_send_t *send = NULL;

    while (true)
    {
        if (os_msg_recv(s_tx_queue_handle, &send, 0xFFFFFFFF) != true)
        {
            continue;
        }
        if (send == NULL)
        {
            continue;
        }

        (void)honey_protocol_send_direct(send->data, send->len, send->ack_required);
        free(send);
    }
}

static bool honey_protocol_enqueue_ack(uint16_t seq, bool ok)
{
    honey_protocol_ack_msg_t msg;

    if (s_ack_queue_handle == NULL)
    {
        HONEY_PROTOCOL_LOG("honey_protocol_enqueue_ack: ack queue not ready");
        return false;
    }

    msg.seq = seq;
    msg.ok = ok;
    if (os_msg_send(s_ack_queue_handle, &msg, 0) != true)
    {
        HONEY_PROTOCOL_LOG("honey_protocol_enqueue_ack: ack queue full, seq=%u ok=%d",
                           (unsigned)seq, (int)ok);
        return false;
    }
    return true;
}

static void honey_protocol_ack_task(void *p_param)
{
    honey_protocol_ack_msg_t msg;

    while (true)
    {
        if (os_msg_recv(s_ack_queue_handle, &msg, 0xFFFFFFFF) != true)
        {
            continue;
        }

        if (!honey_protocol_send_ack_direct(msg.seq, msg.ok))
        {
            HONEY_PROTOCOL_LOG("honey_protocol_ack_task: send failed seq=%u ok=%d",
                               (unsigned)msg.seq, (int)msg.ok);
        }
    }
}

static bool honey_protocol_queue_create(void **handle, const char *name,
                                        uint32_t depth, uint32_t size)
{
#ifdef REALTEK_OSIF_NO_NAME_ARGS
    /* RTL8762D OSIF drops the debug-name argument. */
    return os_msg_queue_create(handle, depth, size);
#else
    return os_msg_queue_create(handle, name, depth, size);
#endif
}

static void honey_protocol_on_frame(const uint8_t *data, uint16_t len)
{
    HONEY_PROTOCOL_LOG_HEX("honey_protocol_on_frame", data, len);

    honey_protocol_msg_t msg;
    msg.type = HONEY_PROTOCOL_MSG_FRAME;
    msg.u.frame.p_data = malloc(len);
    if (msg.u.frame.p_data == NULL)
    {
        HONEY_PROTOCOL_LOG("honey_protocol_on_frame: malloc failed, len %d", len);
        return;
    }
    memcpy(msg.u.frame.p_data, data, len);
    msg.u.frame.len = len;

    if (os_msg_send(s_handler_queue_handle, &msg, 0) != true)
    {
        HONEY_PROTOCOL_LOG("honey_protocol_on_frame: handler queue full, drop");
        free(msg.u.frame.p_data);
    }
}

bool honey_protocol_run_on_dispatch(honey_protocol_dispatch_fn_t fn, void *arg)
{
    if (fn == NULL || s_handler_queue_handle == NULL)
    {
        return false;
    }

    honey_protocol_msg_t msg;
    msg.type = HONEY_PROTOCOL_MSG_CALL;
    msg.u.call.fn = fn;
    msg.u.call.arg = arg;

    if (os_msg_send(s_handler_queue_handle, &msg, 0) != true)
    {
        HONEY_PROTOCOL_LOG("honey_protocol_run_on_dispatch: handler queue full, drop");
        return false;
    }
    return true;
}

static bool honey_protocol_send_queue(const uint8_t *data, uint16_t len, bool ack_required,
                                      uint32_t wait_ms)
{
    if (data == NULL || len == 0u)
    {
        return false;
    }
    honey_protocol_async_send_t *send = malloc(sizeof(*send) + len);
    if (send == NULL)
    {
        return false;
    }
    send->len = len;
    send->ack_required = ack_required;
    memcpy(send->data, data, len);
    if (s_tx_queue_handle == NULL ||
        os_msg_send(s_tx_queue_handle, &send, wait_ms) != true)
    {
        if (wait_ms != 0u)
        {
            HONEY_PROTOCOL_LOG("honey_protocol_send_queue: tx queue send failed");
        }
        free(send);
        return false;
    }
    return true;
}

static bool honey_protocol_send_with_policy(const uint8_t *data, uint16_t len,
                                   bool ack_required)
{
    void *current = NULL;
    bool on_send_task = s_send_task_handle != NULL &&
                        os_task_handle_get(&current) &&
                        current == s_send_task_handle;
    if (on_send_task || s_send_task_handle == NULL)
    {
        return honey_protocol_send_direct(data, len, ack_required);
    }
    return honey_protocol_send_queue(data, len, ack_required, 0xFFFFFFFFUL);
}

bool honey_protocol_send_with_ack(const uint8_t *data, uint16_t len)
{
    return honey_protocol_send_with_policy(data, len, true);
}

bool honey_protocol_send_without_ack(const uint8_t *data, uint16_t len)
{
    return honey_protocol_send_with_policy(data, len, false);
}

bool honey_protocol_try_send_without_ack(const uint8_t *data, uint16_t len)
{
    /* Always go through the queue so this call cannot block on the transport.
     * The send task drains the queued payload after its current transfer. */
    return honey_protocol_send_queue(data, len, false, 0u);
}

void honey_protocol_task_init(honey_protocol_send_fn_t send, honey_protocol_receive_fn_t receive,
                         honey_protocol_frame_cb_t frame_cb)
{
    s_frame_cb = frame_cb;

    if (!honey_protocol_queue_create(&s_handler_queue_handle, "honeyHdlQ",
                                     HONEY_PROTOCOL_QUEUE_SIZE,
                                     sizeof(honey_protocol_msg_t)))
    {
        HONEY_PROTOCOL_LOG("honey_protocol_task_init: handler queue create failed");
        return;
    }
    if (!honey_protocol_queue_create(&s_tx_queue_handle, "honeyTxQ",
                                     HONEY_PROTOCOL_TX_QUEUE_SIZE,
                                     sizeof(honey_protocol_async_send_t *)))
    {
        HONEY_PROTOCOL_LOG("honey_protocol_task_init: tx queue create failed");
        return;
    }
    if (!honey_protocol_queue_create(&s_ack_queue_handle, "honeyAckQ",
                                     HONEY_PROTOCOL_ACK_QUEUE_SIZE,
                                     sizeof(honey_protocol_ack_msg_t)))
    {
        HONEY_PROTOCOL_LOG("honey_protocol_task_init: ack queue create failed");
        return;
    }

    honey_protocol_init(send, receive, honey_protocol_on_frame, honey_protocol_enqueue_ack);

    if (!os_task_create(&s_receive_task_handle, "honey_protocol_receive",
                        honey_protocol_receive_task, NULL,
                        HONEY_PROTOCOL_RECEIVE_TASK_STACK_SIZE,
                        HONEY_PROTOCOL_RECEIVE_TASK_PRIORITY))
    {
        HONEY_PROTOCOL_LOG("honey_protocol_task_init: receive task create failed");
    }
    if (!os_task_create(&s_send_task_handle, "honey_protocol_send",
                        honey_protocol_send_task, NULL,
                        HONEY_PROTOCOL_SEND_TASK_STACK_SIZE,
                        HONEY_PROTOCOL_SEND_TASK_PRIORITY))
    {
        HONEY_PROTOCOL_LOG("honey_protocol_task_init: send task create failed");
    }
    if (!os_task_create(&s_ack_task_handle, "honey_protocol_ack",
                        honey_protocol_ack_task, NULL,
                        HONEY_PROTOCOL_ACK_TASK_STACK_SIZE,
                        HONEY_PROTOCOL_ACK_TASK_PRIORITY))
    {
        HONEY_PROTOCOL_LOG("honey_protocol_task_init: ack task create failed");
    }
    if (!os_task_create(&s_handler_task_handle, "honey_protocol_handler",
                        honey_protocol_handler_task, NULL,
                        HONEY_PROTOCOL_HANDLER_TASK_STACK_SIZE,
                        HONEY_PROTOCOL_HANDLER_TASK_PRIORITY))
    {
        HONEY_PROTOCOL_LOG("honey_protocol_task_init: handler task create failed");
    }
}
