/*
 * app_god.c
 *
 * Privileged operations. The protocol layer owns the system-config session
 * buffer and publishes END with {buffer, size}; this module validates and
 * writes it, then publishes DONE with {buffer, status} so the protocol layer
 * can release the buffer.
 *
 * The flash write runs on its own task: the event callback runs on app_task
 * and must not block the app layer while a flash sector is erased/programmed.
 */

#include "app_god.h"

#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"

#include "flash_map.h"
#include "flash_device.h"
#include "sha256.h"

#include <os_sched.h>
#include <os_sync.h>
#include <os_task.h>

#include <stdlib.h>
#include <string.h>

#include "rtl876x_wdg.h"

APP_LOG_MODULE_REGISTER(app_god);

#define GOD_SYSCFG_HDR_LEN          0x400u
#define GOD_SYSCFG_IMG_ID_OFF       0xCAu
#define GOD_SYSCFG_PAYLOAD_LEN_OFF  0xD0u
#define GOD_SYSCFG_HASH_OFF         0x60u
#define GOD_SYSCFG_HASH_START       0x80u
#define GOD_SYSCFG_IMG_ID_OCCD      0x278Eu
#define GOD_SYSCFG_PAYLOAD_MAX      (OEM_CFG_SIZE - GOD_SYSCFG_HDR_LEN)
#define GOD_FLASH_PROG_PAGE         256u
#define GOD_VERIFY_CHUNK            64u
#define GOD_REBOOT_DELAY_MS         3000u
#define GOD_TASK_STACK              2048u
#define GOD_TASK_PRIO               2u

static const uint8_t *s_pending_buf;
static uint32_t s_pending_size;
static bool s_busy;
static void *s_task;
static void *s_sem;

static uint8_t commit_pending(void);
static void app_god_task(void *arg);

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
    uint8_t chunk[GOD_VERIFY_CHUNK];
    uint32_t off = 0;

    while (off < len)
    {
        uint32_t n = len - off;
        if (n > sizeof(chunk))
        {
            n = sizeof(chunk);
        }
        if (!flash_read_locked(base + off, n, chunk))
        {
            APP_LOGE("syscfg: flash read failed at 0x%08lx",
                     (unsigned long)(base + off));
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
    APP_LOGI("syscfg: DONE publish rc=%d status=%u", rc, (unsigned)status);
    if (rc != 0)
    {
        APP_LOGW("EVT_GOD_SYSTEM_CONFIG_UPDATE_DONE publish failed");
    }
}

/* Write the image to the OEM_CFG sector. The sector is unlocked for the
 * duration of the erase/program window and the previous block-protect level
 * is restored afterwards, mirroring the SDK DFU flash path. */
static bool syscfg_write_image(const uint8_t *img, uint32_t len)
{
    uint8_t old_bp = 0xFFu;
    bool unlocked = flash_sw_protect_unlock_by_addr_locked(OEM_CFG_ADDR, &old_bp);

    WDG_Restart();
    bool erased = flash_erase_locked(FLASH_ERASE_SECTOR, OEM_CFG_ADDR);
    WDG_Restart();

    bool written = false;
    if (erased)
    {
        written = true;
        for (uint32_t off = 0u; off < len; off += GOD_FLASH_PROG_PAGE)
        {
            uint32_t n = len - off;
            if (n > GOD_FLASH_PROG_PAGE)
            {
                n = GOD_FLASH_PROG_PAGE;
            }
            if (!flash_write_locked(OEM_CFG_ADDR + off, n,
                                    (uint8_t *)(img + off)))
            {
                written = false;
                break;
            }
            WDG_Restart();
        }
    }

    if (unlocked && old_bp != 0xFFu)
    {
        (void)flash_set_block_protect_locked(old_bp);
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
        uint8_t *backup = (uint8_t *)malloc(size);

        /* Keep the current image in RAM so a failed write can be undone. */
        if (backup == NULL || !flash_read_locked(OEM_CFG_ADDR, size, backup))
        {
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
            free(backup);

            if (same)
            {
                status = APP_GOD_OK;
            }
            else
            {
                status = ok ? APP_GOD_VERIFY_FAIL : APP_GOD_WRITE_FAIL;
            }
            APP_LOGI("syscfg: write ok=%u verify=%u status=%u", (unsigned)ok,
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

        uint8_t status = commit_pending();

        const uint32_t key = os_lock();
        s_pending_buf = NULL;
        s_pending_size = 0u;
        s_busy = false;
        os_unlock(key);

        if (status == APP_GOD_OK)
        {
            os_delay(GOD_REBOOT_DELAY_MS);
            WDG_SystemReset(RESET_ALL, RESET_REASON_HW);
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
    const uint8_t *buf;
    uint32_t size;
    memcpy(&buf, msg, sizeof(buf));
    memcpy(&size, msg + sizeof(buf), sizeof(size));

    uint32_t key = os_lock();
    if (s_busy)
    {
        os_unlock(key);
        publish_done(buf, APP_GOD_BUSY);
        return;
    }
    s_pending_buf = buf;
    s_pending_size = size;
    s_busy = true;
    os_unlock(key);

    if (!os_sem_give(s_sem))
    {
        key = os_lock();
        s_pending_buf = NULL;
        s_pending_size = 0u;
        s_busy = false;
        os_unlock(key);
        publish_done(buf, APP_GOD_BUSY);
    }
}

static int app_god_init(void)
{
    /* Match the FAL port: let flash_lock() skip the ROM semaphore, which is
     * not legal to take from this task context. */
    flash_sem = NULL;

    if (!os_sem_create(&s_sem, 0u, 1u))
    {
        APP_LOGE("god sem create failed");
        return -1;
    }
    if (!os_task_create(&s_task, "god", app_god_task, NULL,
                        GOD_TASK_STACK, GOD_TASK_PRIO))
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
