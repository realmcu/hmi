/*
 * app_god.c
 *
 * Privileged operations. The protocol layer owns the system-config session
 * buffer and publishes END with {buffer, size}; this module validates and
 * writes it, then publishes DONE with {buffer, status} so the protocol layer
 * can release the buffer.
 *
 * The flash write is deferred to the system workqueue: the event callback
 * runs on app_task and must not stall the whole app layer while a flash
 * sector is erased and programmed.
 */

#include "app_god.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"

#include "flash_map.h"
#include "cache.h"
#include "fmc_api.h"
#include "sha256.h"

#include <os_sched.h>
#include <os_sync.h>
#include <os_task.h>

#include <stdlib.h>
#include <string.h>

#include "aon_wdg_ext.h"
#include "rtl876x_wdg.h"
#include "wdg.h"

APP_LOG_MODULE_REGISTER(app_god);

#define GOD_SYSCFG_HDR_LEN          0x400u
#define GOD_SYSCFG_IMG_ID_OFF       0xCAu
#define GOD_SYSCFG_PAYLOAD_LEN_OFF  0xD0u
#define GOD_SYSCFG_HASH_OFF         0x60u
#define GOD_SYSCFG_HASH_START       0x80u
#define GOD_SYSCFG_IMG_ID_OCCD      0x278Eu
#define GOD_SYSCFG_PAYLOAD_MAX      0x1000u
#define GOD_REBOOT_DELAY_MS         3000u

static const uint8_t *s_pending_buf;
static uint32_t s_pending_size;
static void *s_task;
static void *s_sem;

static uint8_t commit_pending(void);
static void app_god_task(void *arg);

/*
 * The config write erases a sector and the erase/program window runs long
 * enough (~15 s on this part) to trip both watchdogs: the core WDT is fed
 * from the GUI task, which cannot run while flash is owned. app_ota takes
 * the same precaution by disarming the WDTs around its flash window.
 */
typedef struct
{
    T_WATCH_DOG_TIMER_REG ctrl;
    bool                  core_en;
    bool                  aon_en;
} wdg_guard_t;

static void wdg_guard_enter(wdg_guard_t *g)
{
    g->ctrl.d32 = WDG->WDG_CTL;
    g->core_en  = (g->ctrl.b.en_byte == 0xA5u);
    g->aon_en   = aon_wdg_is_enable(AON_WDG2);

    if (g->core_en)
    {
        WDG_Kick();
        WDG_Disable();
    }
    if (g->aon_en)
    {
        aon_wdg_disable(AON_WDG2);
    }
}

static void wdg_guard_exit(const wdg_guard_t *g)
{
    if (g->core_en)
    {
        WDG_Config((uint16_t)g->ctrl.b.div_factor, (uint8_t)g->ctrl.b.cnt_limit,
                   (T_WDG_MODE)g->ctrl.b.wdg_mode);
        WDG_Enable();
        WDG_Kick();
    }
    if (g->aon_en)
    {
        aon_wdg_kick(AON_WDG2);
        aon_wdg_enable(AON_WDG2);
    }
}

static uint32_t le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8)
           | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static bool image_valid(const uint8_t *img, uint32_t len)
{
    if (len < GOD_SYSCFG_HDR_LEN)
    {
        APP_LOGE("syscfg: image too short %u", (unsigned)len);
        return false;
    }
    if (memcmp(img, "IMGHDR", 6) != 0)
    {
        APP_LOGE("syscfg: missing IMGHDR");
        return false;
    }

    uint16_t image_id = (uint16_t)(img[GOD_SYSCFG_IMG_ID_OFF]
                        | ((uint16_t)img[GOD_SYSCFG_IMG_ID_OFF + 1] << 8));
    if (image_id != GOD_SYSCFG_IMG_ID_OCCD)
    {
        APP_LOGE("syscfg: unexpected image id 0x%04x", (unsigned)image_id);
        return false;
    }

    uint32_t payload_len = le32(img + GOD_SYSCFG_PAYLOAD_LEN_OFF);
    if (payload_len > GOD_SYSCFG_PAYLOAD_MAX)
    {
        APP_LOGE("syscfg: payload too big %u", (unsigned)payload_len);
        return false;
    }
    if (len != GOD_SYSCFG_HDR_LEN + payload_len)
    {
        APP_LOGE("syscfg: length %u != header + payload %u",
                 (unsigned)len,
                 (unsigned)(GOD_SYSCFG_HDR_LEN + payload_len));
        return false;
    }

    uint8_t digest[32];
    SHA256(img + GOD_SYSCFG_HASH_START, len - GOD_SYSCFG_HASH_START, digest);
    if (memcmp(digest, img + GOD_SYSCFG_HASH_OFF, sizeof(digest)) != 0)
    {
        APP_LOGE("syscfg: SHA-256 mismatch");
        return false;
    }
    return true;
}

static bool flash_matches_at(uint32_t base, const uint8_t *img, uint32_t len)
{
    uint8_t chunk[64];
    uint32_t off = 0;

    while (off < len)
    {
        uint32_t n = len - off;
        if (n > sizeof(chunk))
        {
            n = sizeof(chunk);
        }
        if (!fmc_flash_nor_read(base + off, chunk, n))
        {
            APP_LOGE("syscfg: flash read failed at 0x%08lx",
                     (unsigned)(base + off));
            return false;
        }
        if (memcmp(chunk, img + off, n) != 0)
        {
            return false;
        }
        off += n;
    }
    return true;
}

static void publish_done(const uint8_t *buf, uint8_t status)
{
    uint8_t msg[sizeof(buf) + 1u];
    memcpy(msg, &buf, sizeof(buf));
    msg[sizeof(buf)] = (uint8_t)status;
    int rc = app_event_publish(EVT_GOD_SYSTEM_CONFIG_UPDATE_DONE, msg,
                               sizeof(msg));
    APP_LOGE("syscfg: DONE publish rc=%d status=%u", rc, (unsigned)status);
    if (rc != 0)
    {
        APP_LOGW("EVT_GOD_SYSTEM_CONFIG_UPDATE_DONE publish failed");
    }
}

/*
 * OCCD ships write-protected (BP level 4) and the erase/program window
 * deadlocks when an interrupt handler fetches code from the same flash, so
 * this does: unlock -> mask interrupts around erase+program -> flush cache ->
 * restore the protection level.
 */
static bool syscfg_write_image(const uint8_t *img, uint32_t len)
{
    uint8_t bp = 0u;
    bool have_bp = fmc_flash_nor_get_bp_lv(OEM_CFG_ADDR, &bp);
    bool erased;
    bool written;
    uint32_t mask;

    if (!fmc_flash_nor_unlock_block_protect(OEM_CFG_ADDR))
    {
        APP_LOGE("syscfg: unlock failed");
        return false;
    }

    mask = os_lock();
    erased = fmc_flash_nor_erase(OEM_CFG_ADDR, FMC_FLASH_NOR_ERASE_SECTOR);
    written = erased && fmc_flash_nor_write(OEM_CFG_ADDR, (void *)img, len);
    os_unlock(mask);

    cache_flush_by_addr((uint32_t *)OEM_CFG_ADDR, 0x1400u);

    if (have_bp)
    {
        (void)fmc_flash_nor_set_bp_lv(OEM_CFG_ADDR, bp);
    }
    return erased && written;
}

static uint8_t commit_pending(void)
{
    const uint8_t *buf = s_pending_buf;
    uint32_t size = s_pending_size;
    uint8_t status;

    if (buf == NULL || size == 0u || !image_valid(buf, size))
    {
        status = APP_GOD_INVALID_IMAGE;
    }
    else
    {
        wdg_guard_t guard;
        uint8_t *backup = (uint8_t *)malloc(size);

        /* Keep the current image in SRAM so a failed write can be undone. */
        wdg_guard_enter(&guard);
        if (backup == NULL || !fmc_flash_nor_read(OEM_CFG_ADDR, backup, size))
        {
            wdg_guard_exit(&guard);
            free(backup);
            status = APP_GOD_NO_MEMORY;
        }
        else
        {
            bool ok = syscfg_write_image(buf, size);
            bool same = ok && flash_matches_at(OEM_CFG_ADDR, buf, size);

            if (!same)
            {
                (void)syscfg_write_image(backup, size);
            }
            wdg_guard_exit(&guard);
            free(backup);

            if (same)
            {
                status = APP_GOD_OK;
            }
            else
            {
                status = ok ? APP_GOD_VERIFY_FAIL : APP_GOD_WRITE_FAIL;
            }
            APP_LOGE("syscfg: write ok=%u verify=%u status=%u", (unsigned)ok,
                     (unsigned)same, (unsigned)status);
        }
    }

    publish_done(buf, status);
    return status;
}


static void app_god_task(void *arg)
{
    (void)arg;

    for (;;)
    {
        if (!os_sem_take(s_sem, 0xFFFFFFFFu))
        {
            continue;
        }

        if (commit_pending() == APP_GOD_OK)
        {
            os_delay(GOD_REBOOT_DELAY_MS);
            wdg_reset_with_reason(RESET_ALL, 0);
        }
    }
}

static void on_god_cmd(app_event_id_t id, const void *payload, size_t len,
                       void *user)
{
    (void)user;

    if (id != EVT_GOD_SYSTEM_CONFIG_UPDATE_END)
    {
        return;
    }
    if (payload == NULL
        || len != sizeof(const uint8_t *) + sizeof(uint32_t))
    {
        return;
    }

    const uint8_t *msg = payload;
    memcpy(&s_pending_buf, msg, sizeof(s_pending_buf));
    memcpy(&s_pending_size, msg + sizeof(s_pending_buf),
           sizeof(s_pending_size));

    if (!os_sem_give(s_sem))
    {
        publish_done(s_pending_buf, APP_GOD_BUSY);
    }
}


static int app_god_init(void)
{

    if (!os_sem_create(&s_sem, "god", 0, 1))
    {
        APP_LOGE("god sem create failed");
        return -1;
    }
    if (!os_task_create(&s_task, "god", app_god_task, NULL, 2048, 3))
    {
        APP_LOGE("god task create failed");
        return -1;
    }
    if (app_event_subscribe(EVT_GOD_SYSTEM_CONFIG_UPDATE_END,
                            on_god_cmd, NULL) != 0)
    {
        APP_LOGE("EVT_GOD_SYSTEM_CONFIG_UPDATE_END subscribe failed");
        return -1;
    }
    return 0;
}

const app_module_t app_god_module =
{
    .name = "god",
    .init = app_god_init,
};

APP_MODULE_REGISTER(app_god_module, 40);
