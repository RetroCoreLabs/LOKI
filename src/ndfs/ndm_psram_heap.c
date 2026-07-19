/**************************************************************************
** PSRAM HEAP for the ndfs module - see ndm_psram_heap.h.                 **
**                                                                        **
** Implicit free list: the arena is a run of contiguous blocks, each an     **
** 8-byte header {size, used} followed by an 8-aligned payload. malloc is    **
** first-fit with split; free marks the block and runs one forward-coalesce  **
** pass over the arena (O(n), simple and correct); realloc grows by          **
** malloc+copy+free. All payloads are 8-aligned (arena base is 8-aligned via  **
** the uint64 backing array; header is 8 bytes; sizes are rounded to 8).      **
**                                                                        **
** This file itself is NOT redirected - malloc/free here are the real system **
** heap (the fallback when PSRAM is absent).                                 **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdint.h>            /* uint8_t / uint32_t / uint64_t */
#include <string.h>
#include <stdlib.h>            /* the REAL system heap (fallback) */

#include "pico.h"              /* board config: PICO_PSRAM_SIZE_BYTES (+ stdint) */

#include "ndm_psram_heap.h"

/* Arena size: covers the largest ndfs mount metadata (a full Winchester's
 * object table + bitmap) AND `mkfs`, which peaks at ~2x a floppy image
 * (ndfs_create_image + ndfs_to_buffer). 4 MiB is a small fraction of 8 MB. */
#ifndef NDM_PSHEAP_BYTES
#define NDM_PSHEAP_BYTES (4u * 1024u * 1024u)
#endif

#if defined(PICO_PSRAM_SIZE_BYTES) && (PICO_PSRAM_SIZE_BYTES > 0)
#define NDM_PSHEAP_HAVE_PSRAM 1
#include "pico/platform/sections.h"   /* __uninitialized_psram */
#include "hardware/psram.h"           /* psram_is_available / psram_check_address */

/* uint64 backing forces 8-byte alignment of the arena base. */
static uint64_t __uninitialized_psram("ndfsheap") g_arena64[NDM_PSHEAP_BYTES / 8u];
#else
#define NDM_PSHEAP_HAVE_PSRAM 0
#endif

#define ALIGN8(x) (((x) + 7u) & ~(size_t)7u)

typedef struct
{
    uint32_t size;   /* payload bytes (multiple of 8) */
    uint32_t used;   /* 1 = allocated, 0 = free       */
} hdr_t;             /* 8 bytes → payload stays 8-aligned */

static uint8_t *g_base;      /* arena start, or NULL in fallback mode */
static size_t   g_total;     /* arena bytes                           */
static int      g_mode = -1; /* -1 undecided, 0 fallback(SRAM), 1 PSRAM */

/* Decide once whether the PSRAM arena is usable; set up g_base/g_total. */
static bool psheap_ready(void)
{
    if (g_mode >= 0)
        return g_mode == 1;

#if NDM_PSHEAP_HAVE_PSRAM
    if (psram_is_available() &&
        psram_check_address(&((uint8_t *)g_arena64)[NDM_PSHEAP_BYTES - 1u]))
    {
        hdr_t *h;
        g_base  = (uint8_t *)g_arena64;
        g_total = NDM_PSHEAP_BYTES;
        h       = (hdr_t *)g_base;      /* one big free block */
        h->size = (uint32_t)(g_total - sizeof(hdr_t));
        h->used = 0u;
        g_mode  = 1;
        return true;
    }
#endif
    g_mode = 0;                          /* fallback to the system heap */
    return false;
}

static bool in_arena(const void *p)
{
    return g_base != NULL &&
           (const uint8_t *)p >= g_base &&
           (const uint8_t *)p <  g_base + g_total;
}

void *ndm_psheap_malloc(size_t size)
{
    uint8_t *end;
    hdr_t   *h;

    if (!psheap_ready())
        return malloc(size);            /* SRAM fallback */

    if (size == 0)
        size = 1;
    size = ALIGN8(size);

    end = g_base + g_total;
    h   = (hdr_t *)g_base;
    while ((uint8_t *)h < end)
    {
        if (!h->used && h->size >= size)
        {
            /* Split if the remainder holds a header + a minimal payload. */
            if (h->size >= size + sizeof(hdr_t) + 8u)
            {
                hdr_t *nh = (hdr_t *)((uint8_t *)(h + 1) + size);
                nh->size  = (uint32_t)(h->size - size - sizeof(hdr_t));
                nh->used  = 0u;
                h->size   = (uint32_t)size;
            }
            h->used = 1u;
            return (void *)(h + 1);
        }
        h = (hdr_t *)((uint8_t *)(h + 1) + h->size);
    }
    return NULL;                         /* arena exhausted */
}

void ndm_psheap_free(void *ptr)
{
    hdr_t   *c;
    uint8_t *end;

    if (ptr == NULL)
        return;
    if (!in_arena(ptr))
    {
        free(ptr);                       /* was a fallback allocation */
        return;
    }

    ((hdr_t *)ptr - 1)->used = 0u;

    /* One forward-coalesce pass: merge each free block with a free successor. */
    end = g_base + g_total;
    c   = (hdr_t *)g_base;
    while ((uint8_t *)c < end)
    {
        hdr_t *nx = (hdr_t *)((uint8_t *)(c + 1) + c->size);
        if (!c->used && (uint8_t *)nx < end && !nx->used)
            c->size += (uint32_t)(sizeof(hdr_t) + nx->size);  /* absorb; retry */
        else
            c = nx;
    }
}

void *ndm_psheap_realloc(void *ptr, size_t size)
{
    hdr_t *h;
    void  *np;

    if (ptr == NULL)
        return ndm_psheap_malloc(size);
    if (size == 0)
    {
        ndm_psheap_free(ptr);
        return NULL;
    }
    if (!in_arena(ptr))
        return realloc(ptr, size);       /* fallback allocation */

    h = (hdr_t *)ptr - 1;
    if (h->size >= ALIGN8(size))
        return ptr;                      /* fits in place (tail wasted) */

    np = ndm_psheap_malloc(size);
    if (np == NULL)
        return NULL;
    memcpy(np, ptr, h->size);            /* old payload <= new request */
    ndm_psheap_free(ptr);
    return np;
}

void *ndm_psheap_calloc(size_t nmemb, size_t size)
{
    size_t total = nmemb * size;
    void  *p;
    if (size != 0 && total / size != nmemb)   /* overflow */
        return NULL;
    p = ndm_psheap_malloc(total);
    if (p != NULL)
        memset(p, 0, total);
    return p;
}

void ndm_psheap_stats(size_t *used_bytes, size_t *total_bytes, bool *in_psram)
{
    bool psram = psheap_ready();

    if (in_psram)    *in_psram    = psram;
    if (total_bytes) *total_bytes = psram ? g_total : 0u;
    if (used_bytes)
    {
        size_t u = 0;
        if (psram)
        {
            uint8_t *p   = g_base;
            uint8_t *end = g_base + g_total;
            while (p < end)
            {
                hdr_t *h = (hdr_t *)p;
                if (h->used)
                    u += h->size + sizeof(hdr_t);
                p += sizeof(hdr_t) + h->size;
            }
        }
        *used_bytes = u;
    }
}
