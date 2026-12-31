#include "watch_l2_cmd_log.h"
#include "watch_l2.h"
#include "honey_log_stream.h"
#include "honey_protocol_log.h"

static void on_cmd_log(uint8_t version, const watch_l2_kv_t *kvs, uint8_t n)
{
    if (version != 0u)
    {
        HONEY_PROTOCOL_LOG("L2 LOG     unsupported version=%u",
                           (unsigned)version);
        return;
    }

    for (uint8_t i = 0; i < n; i++)
    {
        switch (kvs[i].key)
        {
        case WATCH_L2_LOG_OPEN:
            (void)honey_log_stream_open();
            HONEY_PROTOCOL_LOG("L2 LOG     stream open");
            break;
        case WATCH_L2_LOG_CLOSE:
            honey_log_stream_close();
            HONEY_PROTOCOL_LOG("L2 LOG     stream close");
            break;
        default:
            /* 0x03 is watch -> phone only; unknown keys are ignored. */
            HONEY_PROTOCOL_LOG("L2 LOG     ignore key=0x%02x val_len=%d",
                               kvs[i].key, kvs[i].val_len);
            break;
        }
    }
}

void watch_l2_log_register(void)
{
    watch_l2_register(WATCH_L2_CMD_LOG, on_cmd_log);
}
