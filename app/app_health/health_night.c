/*
 * health_night.c
 *
 * Product side of sleep: turns the algorithm's stage stream into stored
 * records, and stored records into one night per local day.
 *
 * The stage callbacks run inside health_algorithm_feed_at() on the worker task.
 * They only queue; health_night_write() stores the queue once the feed has
 * returned, so the flash path never sits on top of the algorithm's stack.
 *
 * Every record is a state entry. A stage followed by UNWORN means recording was
 * cut short (watch taken off, sampling stopped, power lost), which is the only
 * thing that makes a night incomplete; nothing else about it is stored.
 */

#include "app_health_internal.h"
#include "health_hrm.h"
#include "app_event.h"
#include "app_event_defs.h"
#include "app_log.h"

#include <errno.h>
#include <string.h>

#include <os_sync.h>

APP_LOG_MODULE_REGISTER(health_night);

#define DAY_SEC              86400u

/* A night belongs to the day it is woken up on. Sleep starting between noon and
 * 18:00 is a nap and belongs to no night. */
#define NIGHT_ONSET_LEAD_SEC (6u * 3600u)
#define NIGHT_ONSET_END_SEC  (12u * 3600u)
/* Read this far back, so that sleep begun before 18:00 is recognised as such. */
#define NIGHT_READ_LEAD_SEC  (18u * 3600u)
/* Sleep resumed within this time still belongs to the same night. */
#define NIGHT_JOIN_SEC       (120u * 60u)
/* Less sleep than this is a doze, not a night. It also keeps out what a watch
 * put down with no wear sensor collects before it counts as unworn. */
#define NIGHT_MIN_ASLEEP_MIN 60u

/* The report layer can release its whole 48-span buffer plus the wake. */
#define QUEUE_LEN            52u
/* How often the end of a sleep in progress is noted, in case power is lost. */
#define ALIVE_SAVE_SEC       (15u * 60u)

/* The sensor is only polled during spot measurements; past this age a wear
 * reading says nothing and motion decides instead. */
#define WEAR_HINT_MAX_MS     (15u * 60u * 1000u)
/* Longest stretch without a posture change seen in real sleep is 31 min. */
#define STILL_UNWORN_MS      (40u * 60u * 1000u)
#define MOTION_RANGE_Q9      40
#define MOTION_SHIFT_Q9      26

/* Worker task only. */
static health_sleep_record_t s_queue[QUEUE_LEN];
static uint8_t  s_queued;
static uint32_t s_saved_alive; /* 0 when no sleep is noted in KV */
static bool     s_changed;
static int16_t  s_still_ref[3];
static bool     s_have_ref;
static bool     s_moved;
static uint32_t s_moved_ms;

/* Guarded by os_lock(). */
static uint32_t s_live_onset; /* 0 while awake */
static health_night_t s_cache;
static uint32_t s_cache_day;
static uint32_t s_cache_gen;
static bool     s_cache_valid;

static bool is_asleep(uint8_t state)
{
    return state == HEALTH_SLEEP_STATE_DEEP ||
           state == HEALTH_SLEEP_STATE_LIGHT ||
           state == HEALTH_SLEEP_STATE_REM;
}

static uint32_t live_onset(void)
{
    const uint32_t key = os_lock();
    const uint32_t onset = s_live_onset;
    os_unlock(key);
    return onset;
}

void health_night_refresh(void)
{
    const uint32_t key = os_lock();
    const uint8_t asleep = s_live_onset != 0u ? 1u : 0u;
    s_cache_valid = false;
    s_cache_gen++;
    os_unlock(key);
    (void)app_event_publish(EVT_HEALTH_SLEEP_UPDATED, &asleep, sizeof(asleep));
}

/* --------------------------------------------------------------
 * Algorithm input: wear state.
 * -------------------------------------------------------------- */

static bool batch_moved(const int16_t *xyz, uint16_t count)
{
    bool moved = false;
    for (uint8_t axis = 0u; axis < 3u; axis++)
    {
        int32_t lo = xyz[axis];
        int32_t hi = lo;
        int32_t sum = 0;
        for (uint16_t i = 0u; i < count; i++)
        {
            const int32_t v = xyz[3u * i + axis];
            lo = v < lo ? v : lo;
            hi = v > hi ? v : hi;
            sum += v;
        }
        const int32_t shift = sum / (int32_t)count - s_still_ref[axis];
        moved |= (hi - lo) > MOTION_RANGE_Q9 ||
                 shift > MOTION_SHIFT_Q9 || shift < -MOTION_SHIFT_Q9;
    }
    if (moved || !s_have_ref)
    {
        for (uint8_t axis = 0u; axis < 3u; axis++)
        {
            s_still_ref[axis] = xyz[3u * (count - 1u) + axis];
        }
    }
    moved = moved && s_have_ref;
    s_have_ref = true;
    return moved;
}

/* The algorithm takes a motionless watch for a sleeper unless told it is not
 * worn, so an unknown wear state is never passed on as worn by default. */
bool health_night_worn(const int16_t *xyz, uint16_t count, uint32_t now_ms)
{
    if (batch_moved(xyz, count))
    {
        s_moved = true;
        s_moved_ms = now_ms;
    }
    else if (s_moved && now_ms - s_moved_ms >= STILL_UNWORN_MS)
    {
        s_moved = false;
    }

    bool worn = false;
    uint32_t age_ms = 0u;
    if (health_hrm_get_wear_hint(&worn, &age_ms) && age_ms < WEAR_HINT_MAX_MS)
    {
        return worn;
    }
    return s_moved;
}

/* --------------------------------------------------------------
 * Algorithm output, called from inside the feed.
 * -------------------------------------------------------------- */

static uint32_t event_start(uint32_t clock_sec, uint32_t offset_min)
{
    return clock_sec / 60u * 60u - offset_min * 60u;
}

void health_night_on_live(uint8_t state, uint32_t clock_sec,
                          uint32_t offset_min)
{
    const bool asleep = is_asleep(state);
    const uint32_t key = os_lock();
    if (asleep != (s_live_onset != 0u))
    {
        s_live_onset = asleep ? event_start(clock_sec, offset_min) : 0u;
        s_changed = true;
    }
    os_unlock(key);
}

void health_night_on_record(uint8_t state, uint32_t clock_sec,
                            uint32_t offset_min)
{
    if (s_queued >= QUEUE_LEN)
    {
        APP_LOGE("sleep record queue full");
        return;
    }
    s_queue[s_queued++] = (health_sleep_record_t)
    {
        .ts = event_start(clock_sec, offset_min),
        .state = state,
        .flags = offset_min != 0u ? HEALTH_SLEEP_FLAG_BACKFILL : 0u,
    };
    s_changed = true;
}

/* --------------------------------------------------------------
 * Reading nights back.
 * -------------------------------------------------------------- */

typedef struct
{
    uint32_t onset_from;
    uint32_t onset_to;
    health_night_t cur;   /* start 0 while none was seen */
    health_night_t best;
    uint32_t last_ts;
    uint8_t  last_state;
} night_scan_t;

static uint32_t asleep_min(const health_night_t *night)
{
    return (uint32_t)night->deep_min + night->light_min + night->rem_min;
}

static void scan_close(night_scan_t *scan)
{
    health_night_t *cur = &scan->cur;
    if (cur->start == 0u)
    {
        return;
    }
    if (is_asleep(scan->last_state))
    {
        cur->end = scan->last_ts;
        cur->state = APP_HEALTH_NIGHT_GAP;
    }
    if (cur->start >= scan->onset_from && cur->start < scan->onset_to &&
        asleep_min(cur) >= NIGHT_MIN_ASLEEP_MIN &&
        (scan->best.start == 0u || asleep_min(cur) > asleep_min(&scan->best)))
    {
        scan->best = *cur;
    }
    memset(cur, 0, sizeof(*cur));
}

static void scan_record(const health_sleep_record_t *rec, void *user)
{
    night_scan_t *scan = (night_scan_t *)user;
    health_night_t *cur = &scan->cur;
    const bool asleep = is_asleep(rec->state);

    if (cur->start != 0u && !is_asleep(scan->last_state))
    {
        if (!asleep)
        {
            return;
        }
        if (rec->ts - scan->last_ts > NIGHT_JOIN_SEC)
        {
            scan_close(scan);
        }
    }
    if (cur->start == 0u)
    {
        if (!asleep)
        {
            return;
        }
        cur->start = rec->ts;
        cur->state = APP_HEALTH_NIGHT_COMPLETE;
    }
    else
    {
        const uint16_t minutes = (uint16_t)((rec->ts - scan->last_ts) / 60u);
        switch (scan->last_state)
        {
        case HEALTH_SLEEP_STATE_DEEP:
            cur->deep_min += minutes;
            break;
        case HEALTH_SLEEP_STATE_LIGHT:
            cur->light_min += minutes;
            break;
        case HEALTH_SLEEP_STATE_REM:
            cur->rem_min += minutes;
            break;
        case HEALTH_SLEEP_STATE_AWAKE:
            cur->awake_min += minutes;
            cur->stages++;
            break;
        default: /* not recorded: listed, but counted nowhere */
            cur->stages++;
            break;
        }
    }

    if (asleep)
    {
        cur->stages++;
    }
    else
    {
        cur->end = rec->ts;
        if (rec->state == HEALTH_SLEEP_STATE_UNWORN)
        {
            cur->state = APP_HEALTH_NIGHT_GAP;
        }
    }
    scan->last_ts = rec->ts;
    scan->last_state = rec->state;
}

int health_night_load(uint32_t day, health_night_t *out)
{
    const uint32_t midnight = day * DAY_SEC;
    night_scan_t scan =
    {
        .onset_from = midnight - NIGHT_ONSET_LEAD_SEC,
        .onset_to = midnight + NIGHT_ONSET_END_SEC,
    };
    const int rc = health_db_sleep_foreach(midnight - NIGHT_READ_LEAD_SEC,
                                           midnight + DAY_SEC,
                                           scan_record, &scan);
    if (rc != 0)
    {
        return rc;
    }
    scan_close(&scan);
    *out = scan.best;

    const uint32_t onset = live_onset();
    if (onset >= scan.onset_from && onset < scan.onset_to &&
        (out->start == 0u || onset <= out->end + NIGHT_JOIN_SEC))
    {
        out->state = APP_HEALTH_NIGHT_ANALYZING;
    }
    return 0;
}

int health_night_load_cached(uint32_t day, health_night_t *out)
{
    uint32_t key = os_lock();
    const bool hit = s_cache_valid && s_cache_day == day;
    const uint32_t gen = s_cache_gen;
    if (hit)
    {
        *out = s_cache;
    }
    os_unlock(key);
    if (hit)
    {
        return 0;
    }

    const int rc = health_night_load(day, out);
    key = os_lock();
    if (rc == 0 && gen == s_cache_gen)
    {
        s_cache = *out;
        s_cache_day = day;
        s_cache_valid = true;
    }
    os_unlock(key);
    return rc;
}

typedef struct
{
    app_health_sleep_stage_t *out;
    size_t   max;
    size_t   n;
    uint16_t skip;
    bool     asleep;
} stage_list_t;

static void list_stage(const health_sleep_record_t *rec, void *user)
{
    stage_list_t *list = (stage_list_t *)user;
    const bool asleep = is_asleep(rec->state);
    if (!asleep && !list->asleep)
    {
        return;
    }
    list->asleep = asleep;
    if (list->skip != 0u)
    {
        list->skip--;
    }
    else if (list->n < list->max)
    {
        list->out[list->n].start = rec->ts;
        list->out[list->n].state = rec->state;
        list->n++;
    }
}

int health_night_stages(const health_night_t *night, uint16_t first,
                        app_health_sleep_stage_t *out, size_t max)
{
    if (night->start == 0u)
    {
        return 0;
    }
    stage_list_t list = { .out = out, .max = max, .skip = first };
    const int rc = health_db_sleep_foreach(night->start, night->end,
                                           list_stage, &list);
    return rc != 0 ? rc : (int)list.n;
}

/* --------------------------------------------------------------
 * Storing. Everything below runs with the worker's flush lock held, or before
 * the worker is started.
 * -------------------------------------------------------------- */

/* Whether the sleep ending at @p ts was recorded without interruption. */
static bool night_is_whole(uint32_t ts)
{
    night_scan_t scan = {0};
    return health_db_sleep_foreach(ts - NIGHT_READ_LEAD_SEC, ts, scan_record,
                                   &scan) == 0 &&
           scan.cur.start != 0u &&
           scan.cur.state != APP_HEALTH_NIGHT_GAP;
}

static void store(health_sleep_record_t *rec)
{
    const int rc = health_db_append_sleep(rec);
    APP_LOGI("sleep record: state=%u ts=%u flags=%u rc=%d",
             (unsigned)rec->state, (unsigned)rec->ts, (unsigned)rec->flags,
             rc);
}

void health_night_session_begin(void)
{
    s_queued = 0u;
    s_changed = false;
    s_have_ref = false;
    s_moved = false;
}

bool health_night_needs_write(uint32_t now)
{
    return s_changed ||
           (live_onset() != 0u && now - s_saved_alive >= ALIVE_SAVE_SEC);
}

void health_night_write(uint32_t now)
{
    const uint32_t onset = live_onset();
    for (uint8_t i = 0u; i < s_queued; i++)
    {
        health_sleep_record_t *rec = &s_queue[i];
        if (rec->state == HEALTH_SLEEP_STATE_AWAKE && onset == 0u &&
            i + 1u == s_queued && night_is_whole(rec->ts))
        {
            rec->flags |= HEALTH_SLEEP_FLAG_WHOLE_NIGHT_COMPLETE;
        }
        store(rec);
    }
    s_queued = 0u;

    if (onset != 0u)
    {
        const health_open_sleep_t open = { .onset = onset, .alive = now };
        (void)health_db_save_open_sleep(&open);
        s_saved_alive = now;
    }
    else if (s_saved_alive != 0u)
    {
        health_db_clear_open_sleep();
        s_saved_alive = 0u;
    }

    if (s_changed)
    {
        s_changed = false;
        APP_LOGI("sleep state: onset=%u", (unsigned)onset);
        health_night_refresh();
    }
}

void health_night_park(uint32_t now)
{
    const health_open_sleep_t open = { .onset = live_onset(), .alive = now };
    if (open.onset != 0u && now != 0u)
    {
        (void)health_db_save_open_sleep(&open);
    }
}

void health_night_discard(void)
{
    s_queued = 0u;
    s_changed = false;
    s_saved_alive = 0u;
    const uint32_t key = os_lock();
    s_live_onset = 0u;
    os_unlock(key);
    health_db_clear_open_sleep();
    health_night_refresh();
}

static void last_record(const health_sleep_record_t *rec, void *user)
{
    *(uint32_t *)user = rec->ts;
}

/* The stages the algorithm still held are gone; close the sleep where it was
 * last known to go on, so that it reads as cut short. */
void health_night_recover(void)
{
    health_open_sleep_t open;
    if (!health_db_load_open_sleep(&open))
    {
        return;
    }
    uint32_t last = 0u;
    if (open.alive > open.onset &&
        health_db_sleep_foreach(open.onset, UINT32_MAX, last_record,
                                &last) == 0)
    {
        if (last == 0u)
        {
            health_sleep_record_t onset =
            {
                .ts = open.onset,
                .state = HEALTH_SLEEP_STATE_LIGHT,
                .flags = HEALTH_SLEEP_FLAG_BACKFILL,
            };
            store(&onset);
            last = open.onset;
        }
        health_sleep_record_t off =
        {
            .ts = open.alive > last ? open.alive : last + 60u,
            .state = HEALTH_SLEEP_STATE_UNWORN,
            .flags = HEALTH_SLEEP_FLAG_BACKFILL,
        };
        store(&off);
    }
    health_db_clear_open_sleep();
    s_saved_alive = 0u;
    health_night_refresh();
}
