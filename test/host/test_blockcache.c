/**************************************************************************
** HOST TEST - ndm_blockcache.c: the PSRAM write-through block cache      **
**                                                                        **
** Runs the real cache logic (LRU, hit/miss, write-through, per-unit      **
** keying, eviction, range-spanning, invalidation) against a RAM-backed   **
** fake backing store - no FatFs, no PSRAM (the SRAM-fallback pool). The   **
** fake counts its own reads so we can PROVE a cache hit never touches the **
** backing, and that an eviction forces a refetch. See                      **
** docs/STORAGE-AND-MEDIA.md, 3.3.                                         **
***************************************************************************/
#include <string.h>

#include "td_test.h"
#include "ndm_blockcache.h"

/* --- RAM-backed fake backing store ------------------------------------- */
#define FB_CTRLS 2
#define FB_UNITS 2
#define FB_PAGES 20
#define FB_BYTES (FB_PAGES * (int)NDM_BCACHE_LINE_BYTES)

static uint8_t  fb[FB_CTRLS][FB_UNITS][FB_BYTES];
static uint32_t fb_reads  = 0;   /* backing reads  - a HIT must not bump this */
static uint32_t fb_writes = 0;

/* Distinctive byte for (unit,page,offset) so cross-contamination is visible. */
static uint8_t pat(uint8_t ctrl, uint8_t unit, uint32_t pos)
{
    return (uint8_t)(ctrl * 101u + unit * 40u + (pos / NDM_BCACHE_LINE_BYTES) * 7u
                     + (pos & 0xFFu));
}

static void fill_backing(void)
{
    int c, u, i;
    for (c = 0; c < FB_CTRLS; c++)
        for (u = 0; u < FB_UNITS; u++)
            for (i = 0; i < FB_BYTES; i++)
                fb[c][u][i] = pat((uint8_t)c, (uint8_t)u, (uint32_t)i);
}

static bool fb_read(void *ctx, uint8_t ctrl, uint8_t unit,
                    uint32_t pos, uint8_t *buf, uint32_t len)
{
    (void)ctx;
    if (ctrl >= FB_CTRLS || unit >= FB_UNITS)
        return false;
    if ((uint64_t)pos + len > (uint64_t)FB_BYTES)
        return false;
    memcpy(buf, &fb[ctrl][unit][pos], len);
    fb_reads++;
    return true;
}

static bool fb_write(void *ctx, uint8_t ctrl, uint8_t unit,
                     uint32_t pos, const uint8_t *buf, uint32_t len)
{
    (void)ctx;
    if (ctrl >= FB_CTRLS || unit >= FB_UNITS)
        return false;
    if ((uint64_t)pos + len > (uint64_t)FB_BYTES)
        return false;
    memcpy(&fb[ctrl][unit][pos], buf, len);
    fb_writes++;
    return true;
}

static uint32_t fb_size(void *ctx, uint8_t ctrl, uint8_t unit)
{
    (void)ctx;
    return (ctrl < FB_CTRLS && unit < FB_UNITS) ? (uint32_t)FB_BYTES : 0u;
}

static const ndm_bcache_backing FAKE = {
    fb_read, fb_write, fb_size, NULL
};

/* Does buf[0..len) equal the backing pattern for (ctrl,unit) at pos? */
static bool matches_pat(uint8_t ctrl, uint8_t unit, uint32_t pos,
                        const uint8_t *buf, uint32_t len)
{
    uint32_t i;
    for (i = 0; i < len; i++)
        if (buf[i] != pat(ctrl, unit, pos + i))
            return false;
    return true;
}

int main(void)
{
    uint8_t  buf[4096];
    uint32_t hits, misses, used, total;
    uint32_t r0;
    bool     en, ps;

    fill_backing();
    ndm_bcache_init(&FAKE);
    ndm_bcache_stats(&hits, &misses, &used, &total, &en, &ps);
    CHECK(en, "cache enabled with a valid backing");
    CHECK(total >= 8, "at least the SRAM-fallback line count");

    /* 1. MISS then HIT - and a hit must NOT touch the backing. */
    fb_reads = 0;
    CHECK(ndm_bcache_read(0, 0, 0, buf, NDM_BCACHE_LINE_BYTES), "read page0 ok");
    CHECK(matches_pat(0, 0, 0, buf, NDM_BCACHE_LINE_BYTES), "page0 data correct (miss)");
    CHECK_EQ(fb_reads, 1, "miss did exactly one backing read");
    ndm_bcache_stats(&hits, &misses, NULL, NULL, NULL, NULL);
    CHECK_EQ(misses, 1, "one miss recorded");

    memset(buf, 0, sizeof buf);
    CHECK(ndm_bcache_read(0, 0, 0, buf, NDM_BCACHE_LINE_BYTES), "re-read page0 ok");
    CHECK(matches_pat(0, 0, 0, buf, NDM_BCACHE_LINE_BYTES), "page0 data correct (hit)");
    CHECK_EQ(fb_reads, 1, "HIT did NOT touch the backing");
    ndm_bcache_stats(&hits, NULL, NULL, NULL, NULL, NULL);
    CHECK_EQ(hits, 1, "one hit recorded");

    /* 2. WRITE-THROUGH: backing authoritative + resident line patched. */
    {
        uint8_t w[8]; int i;
        for (i = 0; i < 8; i++) w[i] = (uint8_t)(0xA0 + i);
        fb_writes = 0;
        CHECK(ndm_bcache_write(0, 0, 100, w, 8), "write 8 bytes @100");
        CHECK_EQ(fb_writes, 1, "write-through hit the backing exactly once");
        CHECK(memcmp(&fb[0][0][100], w, 8) == 0, "backing holds the written bytes");

        fb_reads = 0;
        CHECK(ndm_bcache_read(0, 0, 100, buf, 8), "read back @100");
        CHECK(memcmp(buf, w, 8) == 0, "read-after-write returns new data");
        CHECK_EQ(fb_reads, 0, "read-after-write served from the patched line (no backing)");
    }

    /* 3. NO CROSS-UNIT / CROSS-CTRL CONTAMINATION. */
    CHECK(ndm_bcache_read(0, 1, 0, buf, 256), "read ctrl0/unit1 page0");
    CHECK(matches_pat(0, 1, 0, buf, 256), "unit1 returns unit1 data, not unit0");
    CHECK(ndm_bcache_read(1, 0, 0, buf, 256), "read ctrl1/unit0 page0");
    CHECK(matches_pat(1, 0, 0, buf, 256), "ctrl1 returns ctrl1 data");
    {
        uint8_t w = 0x55;
        CHECK(ndm_bcache_write(0, 0, 0, &w, 1), "clobber ctrl0/unit0 byte0");
        CHECK(ndm_bcache_read(0, 1, 0, buf, 1), "re-read unit1 byte0");
        CHECK(buf[0] == pat(0, 1, 0), "unit1 byte0 unaffected by unit0 write");
    }

    /* 4. EVICTION: touch more distinct pages than there are lines, then the
     *    least-recently-used page must refetch (a miss / backing read). Use the
     *    PRISTINE unit (1,1) - other units' backing was modified by writes above,
     *    so pat() would no longer match their refetched bytes. */
    ndm_bcache_stats(NULL, NULL, NULL, &total, NULL, NULL);
    ndm_bcache_invalidate(0, 0);  /* clean slate for a deterministic LRU test */
    ndm_bcache_invalidate(0, 1);
    ndm_bcache_invalidate(1, 0);
    ndm_bcache_invalidate(1, 1);
    {
        uint32_t p;
        /* Fill every line with pages 0..total-1 of ctrl1/unit1 (page 0 = LRU). */
        for (p = 0; p < total; p++)
            CHECK(ndm_bcache_read(1, 1, p * NDM_BCACHE_LINE_BYTES, buf, 16),
                  "prime a line");
        ndm_bcache_stats(NULL, NULL, &used, NULL, NULL, NULL);
        CHECK_EQ(used, total, "all lines occupied");

        /* One more distinct page evicts the LRU (page 0). */
        CHECK(ndm_bcache_read(1, 1, total * NDM_BCACHE_LINE_BYTES, buf, 16),
              "read one more page -> eviction");
        ndm_bcache_stats(NULL, NULL, &used, NULL, NULL, NULL);
        CHECK_EQ(used, total, "still full after eviction (no growth)");

        /* Page 0 was the LRU -> now a miss again; prove via backing-read delta. */
        fb_reads = 0;
        CHECK(ndm_bcache_read(1, 1, 0, buf, 16), "re-read evicted page0");
        CHECK_EQ(fb_reads, 1, "evicted page refetched from backing");
        CHECK(matches_pat(1, 1, 0, buf, 16), "refetched data still correct");
    }

    /* 5. A request spanning a line boundary reads/writes correctly. */
    {
        uint8_t w[20]; int i;
        uint32_t pos = NDM_BCACHE_LINE_BYTES - 10;   /* straddles page0/page1 */
        for (i = 0; i < 20; i++) w[i] = (uint8_t)(0x30 + i);
        CHECK(ndm_bcache_write(0, 0, pos, w, 20), "write across the line boundary");
        CHECK(memcmp(&fb[0][0][pos], w, 20) == 0, "backing correct across boundary");
        CHECK(ndm_bcache_read(0, 0, pos, buf, 20), "read across the line boundary");
        CHECK(memcmp(buf, w, 20) == 0, "read spans two lines correctly");
    }

    /* 6. OUT-OF-RANGE reads fail like ndm_media_read (exact-length). */
    CHECK(!ndm_bcache_read(0, 0, (uint32_t)FB_BYTES - 4, buf, 8), "past-EOF read fails");
    CHECK(!ndm_bcache_read(0, 0, (uint32_t)FB_BYTES, buf, 1), "at-EOF read fails");
    CHECK(ndm_bcache_read(0, 0, 0, buf, 0), "zero-length read is a no-op success");

    /* 7. INVALIDATE drops a unit's lines (attach/eject safety). */
    CHECK(ndm_bcache_read(1, 0, 0, buf, 16), "resident ctrl1/unit0 page0");
    ndm_bcache_invalidate(1, 0);
    fb_reads = 0;
    r0 = fb_reads;
    CHECK(ndm_bcache_read(1, 0, 0, buf, 16), "read after invalidate");
    CHECK_EQ(fb_reads, r0 + 1, "invalidated line refetched from backing");

    /* 8. No backing -> disabled, graceful (never crashes, returns false). */
    ndm_bcache_init(NULL);
    ndm_bcache_stats(NULL, NULL, NULL, NULL, &en, NULL);
    CHECK(!en, "cache disabled with no backing");
    CHECK(!ndm_bcache_read(0, 0, 0, buf, 16), "read with no backing fails gracefully");

    TD_DONE();
}
