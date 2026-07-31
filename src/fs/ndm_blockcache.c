/**************************************************************************
** PSRAM WRITE-THROUGH BLOCK CACHE - see ndm_blockcache.h.                **
**                                                                        **
** Fully-associative, LRU eviction. The line DATA lives in PSRAM (a big   **
** fixed pool, like ndm_dbglog's ring); the per-line METADATA lives in    **
** SRAM (tiny). No PSRAM (or a PSRAM-less host build) -> a small SRAM pool **
** and, if even that is unwanted, a transparent pass-through.             **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <string.h>   /* memcpy, memset */

#include "ndm_blockcache.h"

/* On the FIRMWARE (cross build, PICO_ON_DEVICE) pull the board config in FIRST so
 * PICO_PSRAM_SIZE_BYTES is defined by the time the PSRAM guard below runs (the
 * board header sets it via pico/config.h), plus the PSRAM section attribute and
 * the runtime-availability check. The HOST build (no PICO_ON_DEVICE) includes
 * none of this, so the guard is false -> the SRAM-fallback pool, exactly what the
 * unit test wants. Mirrors ndm_dbglog.c, which relies on the same board macro. */
#if defined(PICO_ON_DEVICE) && PICO_ON_DEVICE
#include "pico/stdlib.h"              /* brings PICO_PSRAM_SIZE_BYTES (board hdr) */
#include "pico/platform/sections.h"   /* __uninitialized_psram */
#include "hardware/psram.h"           /* psram_is_available */
#endif

#if defined(PICO_PSRAM_SIZE_BYTES) && (PICO_PSRAM_SIZE_BYTES > 0)
#define BCACHE_HAVE_PSRAM 1
#ifndef NDM_BCACHE_LINES
#define NDM_BCACHE_LINES 128          /* 128 * 2048 = 256 KiB of the 8 MB PSRAM */
#endif
static uint8_t __uninitialized_psram("ndmbcache")
    g_pool[NDM_BCACHE_LINES * NDM_BCACHE_LINE_BYTES];
#else
#define BCACHE_HAVE_PSRAM 0
#ifndef NDM_BCACHE_LINES
#define NDM_BCACHE_LINES 8            /* SRAM fallback / host test: small pool */
#endif
static uint8_t g_pool[NDM_BCACHE_LINES * NDM_BCACHE_LINE_BYTES];
#endif

/* Per-line metadata (SRAM). */
typedef struct
{
    uint8_t  ctrl;
    uint8_t  unit;
    uint32_t page;        /* pos / NDM_BCACHE_LINE_BYTES */
    uint16_t valid_len;   /* bytes valid in this line (<= LINE_BYTES) */
    bool     used;        /* slot occupied */
    uint32_t lru;         /* last-use tick (higher = more recent) */
} bcache_meta;

static bcache_meta g_meta[NDM_BCACHE_LINES];
static uint32_t    g_tick    = 0;
static bool        g_enabled = false;   /* false = pass-through */

static ndm_bcache_backing g_be;         /* the injected backing store */
static bool     g_bypass  = false;      /* true = straight to backing (bench off-leg) */

/* Stats (core-0-only, plain ints). */
static uint32_t g_hits   = 0;
static uint32_t g_misses = 0;

void ndm_bcache_reset_stats(void)       { g_hits = 0; g_misses = 0; }
void ndm_bcache_set_bypass(bool bypass) { g_bypass = bypass; }
bool ndm_bcache_bypassed(void)          { return g_bypass; }

static inline uint8_t *line_data(int idx)
{
    return &g_pool[(size_t)idx * NDM_BCACHE_LINE_BYTES];
}

static inline uint32_t umin(uint32_t a, uint32_t b) { return a < b ? a : b; }

void ndm_bcache_init(const ndm_bcache_backing *backing)
{
    int i;

    g_enabled = false;
    g_tick = 0;
    g_hits = 0;
    g_misses = 0;
    for (i = 0; i < NDM_BCACHE_LINES; i++)
        g_meta[i].used = false;

    /* Clear the backing FIRST so a NULL/invalid init leaves NO store behind - a
     * disabled cache with a stale backing pointer would silently keep serving
     * the old media. (A valid backing + no PSRAM keeps g_be for pass-through.) */
    memset(&g_be, 0, sizeof g_be);

    if (backing == NULL || backing->read == NULL ||
        backing->write == NULL || backing->size == NULL)
        return;                          /* no backing -> off, and no store */

    g_be = *backing;

#if BCACHE_HAVE_PSRAM
    /* Only enable the cache if PSRAM actually came up; otherwise the pool lives
     * in an address space that was never initialised. Pass-through is the safe,
     * still-correct fallback. (psram_is_available() is the SDK's runtime probe,
     * same one ndm_dbglog uses to pick its ring.) */
    if (!psram_is_available())
        return;
#endif

    g_enabled = true;
}

/* Find a resident line for (ctrl,unit,page). @return index or -1. */
static int find_line(uint8_t ctrl, uint8_t unit, uint32_t page)
{
    int i;
    for (i = 0; i < NDM_BCACHE_LINES; i++)
        if (g_meta[i].used && g_meta[i].ctrl == ctrl &&
            g_meta[i].unit == unit && g_meta[i].page == page)
            return i;
    return -1;
}

/* Pick a victim slot: the first free one, else the least-recently-used. */
static int pick_victim(void)
{
    int i, victim = 0;
    uint32_t oldest;
    for (i = 0; i < NDM_BCACHE_LINES; i++)
        if (!g_meta[i].used)
            return i;
    oldest = g_meta[0].lru;
    for (i = 1; i < NDM_BCACHE_LINES; i++)
        if (g_meta[i].lru < oldest)
        {
            oldest = g_meta[i].lru;
            victim = i;
        }
    return victim;
}

/* Ensure (ctrl,unit,page) is resident; fetch from the backing on a miss.
 * @return index, or -1 if the backing read failed. */
static int get_line(uint8_t ctrl, uint8_t unit, uint32_t page)
{
    int idx = find_line(ctrl, unit, page);
    uint32_t base, sz, avail, len;

    if (idx >= 0)
    {
        g_hits++;
        g_meta[idx].lru = ++g_tick;
        return idx;
    }

    /* Miss: fetch the page into a victim slot. */
    g_misses++;
    idx  = pick_victim();
    base = page * NDM_BCACHE_LINE_BYTES;
    sz   = g_be.size(g_be.ctx, ctrl, unit);
    avail = (sz > base) ? (sz - base) : 0u;
    len  = umin(NDM_BCACHE_LINE_BYTES, avail);

    if (len > 0 && !g_be.read(g_be.ctx, ctrl, unit, base, line_data(idx), len))
    {
        /* Leave the slot in whatever state it was; do NOT publish a bad line. */
        g_meta[idx].used = false;
        return -1;
    }

    g_meta[idx].ctrl      = ctrl;
    g_meta[idx].unit      = unit;
    g_meta[idx].page      = page;
    g_meta[idx].valid_len = (uint16_t)len;
    g_meta[idx].used      = true;
    g_meta[idx].lru       = ++g_tick;
    return idx;
}

bool ndm_bcache_read(uint8_t ctrl, uint8_t unit,
                     uint32_t pos, uint8_t *buf, uint32_t len)
{
    uint32_t done = 0, sz;

    if (buf == NULL)
        return false;
    if (!g_enabled || g_bypass)
        return g_be.read != NULL &&
               g_be.read(g_be.ctx, ctrl, unit, pos, buf, len);

    /* Mirror ndm_media_read's exact-length semantics: a request that runs past
     * the media is a failure, not a short read. Guarantees every covered page
     * has enough valid_len below (no zero-fill / partial copy needed). */
    sz = g_be.size(g_be.ctx, ctrl, unit);
    if (len == 0)
        return true;
    if (pos > sz || len > sz - pos)
        return false;

    while (done < len)
    {
        uint32_t p    = pos + done;
        uint32_t page = p / NDM_BCACHE_LINE_BYTES;
        uint32_t off  = p % NDM_BCACHE_LINE_BYTES;
        uint32_t n    = umin(len - done, NDM_BCACHE_LINE_BYTES - off);
        int      idx  = get_line(ctrl, unit, page);

        if (idx < 0)
            return false;                /* backing read failed mid-way */

        /* off + n <= valid_len is guaranteed by the range guard above. */
        memcpy(buf + done, line_data(idx) + off, n);
        done += n;
    }
    return true;
}

bool ndm_bcache_write(uint8_t ctrl, uint8_t unit,
                      uint32_t pos, const uint8_t *buf, uint32_t len)
{
    uint32_t done = 0;

    if (buf == NULL)
        return false;
    if (!g_enabled || g_bypass)
        return g_be.write != NULL &&
               g_be.write(g_be.ctx, ctrl, unit, pos, buf, len);

    /* Durability first: the backing store is written BEFORE the cache, so an
     * acknowledged write survives power loss (write-through, no dirty cache). */
    if (!g_be.write(g_be.ctx, ctrl, unit, pos, buf, len))
        return false;

    /* Then keep any resident line coherent by patching the overlap. Write-NO-
     * allocate: a non-resident page is left alone; a later read fetches the
     * fresh bytes straight from the just-written backing store. */
    while (done < len)
    {
        uint32_t p    = pos + done;
        uint32_t page = p / NDM_BCACHE_LINE_BYTES;
        uint32_t off  = p % NDM_BCACHE_LINE_BYTES;
        uint32_t n    = umin(len - done, NDM_BCACHE_LINE_BYTES - off);
        int      idx  = find_line(ctrl, unit, page);   /* resident only */

        if (idx >= 0)
        {
            memcpy(line_data(idx) + off, buf + done, n);
            if (off + n > g_meta[idx].valid_len)
                g_meta[idx].valid_len = (uint16_t)(off + n);
            g_meta[idx].lru = ++g_tick;
        }
        done += n;
    }
    return true;
}

void ndm_bcache_invalidate(uint8_t ctrl, uint8_t unit)
{
    int i;
    for (i = 0; i < NDM_BCACHE_LINES; i++)
        if (g_meta[i].used && g_meta[i].ctrl == ctrl && g_meta[i].unit == unit)
            g_meta[i].used = false;
}

void ndm_bcache_stats(uint32_t *hits, uint32_t *misses,
                      uint32_t *lines_used, uint32_t *lines_total,
                      bool *enabled, bool *in_psram)
{
    if (hits)        *hits = g_hits;
    if (misses)      *misses = g_misses;
    if (lines_total) *lines_total = NDM_BCACHE_LINES;
    if (enabled)     *enabled = g_enabled;
    if (in_psram)    *in_psram = (BCACHE_HAVE_PSRAM != 0) && g_enabled;
    if (lines_used)
    {
        uint32_t u = 0;
        int i;
        for (i = 0; i < NDM_BCACHE_LINES; i++)
            if (g_meta[i].used)
                u++;
        *lines_used = u;
    }
}
