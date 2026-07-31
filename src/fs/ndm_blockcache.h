/**************************************************************************
** PSRAM WRITE-THROUGH BLOCK CACHE (GAP C of DMA-STORAGE-CONCURRENCY.md)  **
**                                                                        **
** A core-0 layer BELOW the nd_storage_dev seam, transparent to every     **
** device driver. It caches fixed-size block "lines" (one ND page each)   **
** in PSRAM, keyed by (ctrl, unit, page):                                 **
**                                                                        **
**   READ  - resident line -> copy from PSRAM (no SD). Miss -> fetch the   **
**           page from the backing store into PSRAM, then copy out.        **
**   WRITE - WRITE-THROUGH: the backing store is written FIRST (so an      **
**           acknowledged write is never lost on power loss), then any     **
**           resident line overlapping the range is patched. No dirty      **
**           write-back path - simplicity + durability over raw speed,     **
**           matching the commit-per-mutation stance used for ndfs.        **
**                                                                        **
** SINGLE-THREADED BY CONTRACT: the cache is touched ONLY by the core-0    **
** storage worker, which handles one queued request at a time (the shared **
** nd_storage_queue already serialises ALL controllers onto the single SD **
** stack). So the cache needs no locks - a CONSEQUENCE of the one-queue    **
** invariant (DMA-STORAGE-CONCURRENCY.md 4.1), asserted here, not assumed. **
**                                                                        **
** The backing store is injected as a vtable so this compiles + unit-tests **
** on the host with a RAM fake (no FatFs); the firmware wires it to        **
** ndm_media_read/write/size.                                             **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_BLOCKCACHE_H
#define NDM_BLOCKCACHE_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* One cache line = one ND page. Matches ND_DMA_BLOCK_BYTES; a storage chunk is
 * <= one ND page, so a request spans at most two lines. */
#define NDM_BCACHE_LINE_BYTES 2048u

/* The backing store the cache sits in front of. Byte-addressed, exact-length
 * (mirrors ndm_media_read/write). `ctrl`/`unit` identify a mounted image; the
 * cache never interprets them beyond using them as part of the line key. */
typedef struct ndm_bcache_backing
{
    bool     (*read )(void *ctx, uint8_t ctrl, uint8_t unit,
                      uint32_t pos, uint8_t *buf, uint32_t len);
    bool     (*write)(void *ctx, uint8_t ctrl, uint8_t unit,
                      uint32_t pos, const uint8_t *buf, uint32_t len);
    uint32_t (*size )(void *ctx, uint8_t ctrl, uint8_t unit);  /* bytes; 0 if absent */
    void      *ctx;
} ndm_bcache_backing;

/**
 * Wire the backing store and (re)arm the cache. Call once at startup after the
 * media layer is up. If the board has no working PSRAM the cache DISABLES itself
 * and every call becomes a straight pass-through to the backing store (still
 * correct, just uncached). Passing NULL leaves the cache disabled.
 */
void ndm_bcache_init(const ndm_bcache_backing *backing);

/** Read len bytes at byte position pos of (ctrl,unit). @return false on a
 *  backing error or an out-of-range request (mirrors ndm_media_read). */
bool ndm_bcache_read(uint8_t ctrl, uint8_t unit,
                     uint32_t pos, uint8_t *buf, uint32_t len);

/** Write-through len bytes at pos. Backing is written first; resident lines are
 *  then patched. @return false if the backing write fails. */
bool ndm_bcache_write(uint8_t ctrl, uint8_t unit,
                      uint32_t pos, const uint8_t *buf, uint32_t len);

/** Drop every cached line for one unit. MUST be called whenever a unit's media
 *  changes underneath us (attach / eject) so a new image can't read stale
 *  lines from the previous one. */
void ndm_bcache_invalidate(uint8_t ctrl, uint8_t unit);

/** Counters for `info`. Any pointer may be NULL. */
void ndm_bcache_stats(uint32_t *hits, uint32_t *misses,
                      uint32_t *lines_used, uint32_t *lines_total,
                      bool *enabled, bool *in_psram);

/** Zero the hit/miss counters (for a clean benchmark window). */
void ndm_bcache_reset_stats(void);

/** Runtime bypass: while set, every read/write goes STRAIGHT to the backing
 *  store and the cache is neither consulted nor updated - the "without cache"
 *  leg of a benchmark. Independent of the enabled/PSRAM state. Off by default. */
void ndm_bcache_set_bypass(bool bypass);
bool ndm_bcache_bypassed(void);

#ifdef __cplusplus
}
#endif

#endif /* NDM_BLOCKCACHE_H */
