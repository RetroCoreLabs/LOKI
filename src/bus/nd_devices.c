/**************************************************************************
** ND DEVICE REGISTRY - see nd_devices.h.                                 **
**                                                                        **
** Owns the NDDeviceCore instances and their backends, and dispatches      **
** decoded bus cycles to whichever core claims the address. Registered:     **
**   - line printer (thumbwheel 0, base 0430, ident 03, level 10) on the    **
**     nd_char seam, backed by a "paper" sink that logs each printed byte.   **
**   - floppy DMA controller (thumbwheel 0, base 01560, ident 021, level    **
**     11), a real bus master: it drives the shared nd_dma_engine (over the  **
**     virtual ND memory) and the shared nd_storage_queue (over ndm_media -  **
**     the attached /floppy image). Present only in a FAT build.            **
**                                                                        **
** Dispatch is a LINQ-free scan of a small table; each entry carries the     **
** device's logger class + unit so responses are tagged correctly.          **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdio.h>
#include <string.h>

#include "pico/time.h"          /* time_us_64 - the hal tick counter */

#include "nd_device.h"
#include "nd_char.h"
#include "nd_bus_hal.h"
#include "nd_lineprinter.h"
#include "nd_devices.h"

#if NDM_ENABLE_FAT
#include "nd_dma.h"
#include "nd_storage.h"
#include "nd_floppy_dma.h"
#include "nd_ndmem.h"
#include "ndm_media.h"
#endif

#if NDM_ENABLE_DEBUG
#include "ndm_dbg.h"
#define LP_DEVCLASS      NDM_DEV_LINEPRINTER
#define FLOPPY_DEVCLASS  NDM_DEV_FLOPPY
#else
#define LP_DEVCLASS      5u        /* mirrors ndm_dev_class ordering */
#define FLOPPY_DEVCLASS  1u
#endif

#define ND_MAX_DEVICES 8

/* One registered device + how to tag its events. */
typedef struct
{
    nd_device *dev;
    uint8_t    dev_type;   /* ndm_dev_class for the logger */
    uint8_t    unit;
} dev_entry;

static dev_entry g_devs[ND_MAX_DEVICES];
static int       g_dev_count = 0;

/* ====================================================================== *
 *  Line printer + its "paper" character backend                          *
 * ====================================================================== */

typedef struct
{
    bool     busy;
    uint8_t  last;
    uint32_t count;
} paper_ctx;

static paper_ctx g_paper;

static bool paper_start(void *ctx, nd_char_request *req)
{
    paper_ctx *p = (paper_ctx *)ctx;
    if (p->busy)
        return false;
    if (req->op == ND_CHAR_PUT)
        p->busy = true;
    return true;
}

static bool paper_poll(void *ctx, nd_char_request *req)
{
    paper_ctx *p = (paper_ctx *)ctx;

    if (req->op == ND_CHAR_PUT)
    {
        p->last = req->value;
        p->count++;
#if NDM_ENABLE_DEBUG
        ndm_dbg_emit(NDM_MSG_DEV_EVENT, LP_DEVCLASS, req->channel, 0,
                     (uint32_t)req->value);
#endif
        printf("[LP] print '%c' (0%03o)\r\n",
               (req->value >= 32 && req->value < 127) ? (char)req->value : '.',
               (unsigned)req->value);
        req->error = false;
    }
    else
    {
        req->have_byte = false;
        req->value_in  = -1;
    }
    req->done = true;
    p->busy   = false;
    return true;
}

static bool paper_busy(void *ctx)
{
    return ((paper_ctx *)ctx)->busy;
}

static const nd_char_dev g_paper_dev = {
    paper_start, paper_poll, paper_busy, NULL, NULL, &g_paper
};

/* Bus services the cores may call OUT to (irq_set NULL: poll interrupt_bits). */
static uint64_t hal_ticks(void *ctx)
{
    (void)ctx;
    return time_us_64();
}

static const nd_bus_hal g_hal = {
    NULL, NULL, NULL, NULL, hal_ticks
};

static nd_char_queue  g_paper_q;
static nd_lineprinter g_lp;

/* ====================================================================== *
 *  Floppy DMA controller + its storage backend (FAT only)                *
 * ====================================================================== */

#if NDM_ENABLE_FAT

/* nd_storage backend over the media manager: block read/write hit the
 * attached /floppy image; info reports attach/size/ro. Same-tick completion
 * (the media manager's f_read/f_write is synchronous on core 0). */
typedef struct { bool busy; } store_ctx;
static store_ctx g_store;

static bool store_start(void *ctx, nd_storage_request *req)
{
    store_ctx *s = (store_ctx *)ctx;
    (void)req;
    if (s->busy)
        return false;
    s->busy = true;
    return true;
}

static bool store_poll(void *ctx, nd_storage_request *req)
{
    store_ctx *s = (store_ctx *)ctx;
    bool ok;

    if (req->op == ND_STORAGE_READ_BLOCK)
        ok = ndm_media_read(NDM_CTRL_FLOPPY, req->unit,
                            (uint32_t)req->position, req->buffer, req->byte_count);
    else
        ok = ndm_media_write(NDM_CTRL_FLOPPY, req->unit,
                             (uint32_t)req->position, req->buffer, req->byte_count);

    req->error  = !ok;
    req->result = ok ? (int32_t)req->byte_count : 0;
    req->done   = true;
    s->busy     = false;
    return true;
}

static bool store_busy(void *ctx)
{
    return ((store_ctx *)ctx)->busy;
}

static bool store_info(void *ctx, uint8_t unit,
                       uint64_t *out_size, bool *out_ro, bool *out_attached)
{
    (void)ctx;
    if (out_size)     *out_size     = (uint64_t)ndm_media_size(NDM_CTRL_FLOPPY, unit);
    if (out_ro)       *out_ro       = ndm_media_readonly(NDM_CTRL_FLOPPY, unit);
    if (out_attached) *out_attached = ndm_media_present(NDM_CTRL_FLOPPY, unit);
    return true;   /* known unit (floppy 0-1) */
}

static const nd_storage_dev g_store_dev = {
    store_start, store_poll, store_busy, store_info, &g_store
};

static nd_dma_engine    g_dma_engine;
static nd_storage_queue g_store_q;
static nd_floppy_dma    g_floppy;

#endif /* NDM_ENABLE_FAT */

/* ====================================================================== *
 *  Registry                                                              *
 * ====================================================================== */

void nd_devices_init(void)
{
    g_dev_count = 0;
    memset(&g_paper, 0, sizeof g_paper);

    /* Line printer on the char seam. */
    nd_char_queue_init(&g_paper_q, &g_paper_dev);
    if (nd_lineprinter_init(&g_lp, 0, &g_hal, NULL, &g_paper_q))
    {
        g_devs[g_dev_count].dev      = nd_lineprinter_device(&g_lp);
        g_devs[g_dev_count].dev_type = LP_DEVCLASS;
        g_devs[g_dev_count].unit     = g_lp.channel;
        g_dev_count++;
    }

#if NDM_ENABLE_FAT
    /* Floppy DMA controller: virtual ND memory + media-backed storage. */
    memset(&g_store, 0, sizeof g_store);
    nd_ndmem_init();
    nd_dma_engine_init(&g_dma_engine, nd_ndmem_dma_hal(), NULL);
    nd_storage_queue_init(&g_store_q, &g_store_dev);
    if (nd_floppy_dma_init(&g_floppy, 0, &g_hal, NULL, &g_dma_engine, &g_store_q))
    {
        g_devs[g_dev_count].dev      = nd_floppy_dma_device(&g_floppy);
        g_devs[g_dev_count].dev_type = FLOPPY_DEVCLASS;
        g_devs[g_dev_count].unit     = 0;
        g_dev_count++;
    }
#endif
}

void nd_devices_dispatch(const bus_cycle *c, bus_response *r)
{
    int i;

    memset(r, 0, sizeof *r);
    if (c == NULL)
        return;

    for (i = 0; i < g_dev_count; i++)
    {
        nd_device *d = g_devs[i].dev;

        switch (c->op)
        {
        case BUS_IOX_READ:
            if (nd_device_claims(d, c->address))
            {
                r->rdata      = d->vt->read(d, c->address);
                r->drove_data = true;
                r->dev_type   = g_devs[i].dev_type;
                r->dev_unit   = g_devs[i].unit;
                return;
            }
            break;

        case BUS_IOX_WRITE:
            if (nd_device_claims(d, c->address))
            {
                d->vt->write(d, c->address, c->wdata);
                r->dev_type = g_devs[i].dev_type;
                r->dev_unit = g_devs[i].unit;
                return;
            }
            break;

        case BUS_IDENT:
        {
            uint16_t code = d->vt->ident(d, c->level);
            if (code != 0)                     /* first answerer wins */
            {
                r->ident_code = code;
                r->dev_type   = g_devs[i].dev_type;
                r->dev_unit   = g_devs[i].unit;
                return;
            }
            break;
        }

        default:
            break;
        }
    }
    /* No claimant: response stays zeroed. */
}

void nd_devices_tick(void)
{
    int i;

    for (i = 0; i < g_dev_count; i++)
    {
        nd_device *d = g_devs[i].dev;
        (void)d->vt->tick(d);          /* returns int bits; submits any TX */
    }
    nd_char_queue_tick(&g_paper_q);    /* advance the byte backend one action */

#if NDM_ENABLE_FAT
    /* Drain the block engines to completion this pass. Every action is a
     * non-blocking same-tick step, and completion callbacks chain the floppy's
     * phase machine (FETCH_CB -> STORAGE_READ -> DMA_TO_MEM -> WRITEBACK), so
     * we spin until both are idle (bounded against a runaway). */
    {
        int guard = 0;
        while ((!nd_dma_engine_idle(&g_dma_engine) ||
                !nd_storage_queue_idle(&g_store_q)) && ++guard < 20000)
        {
            nd_dma_engine_tick(&g_dma_engine);
            nd_storage_queue_tick(&g_store_q);
        }
    }
#endif
}

uint16_t nd_devices_int_bits(void)
{
    uint16_t bits = 0;
    int i;
    for (i = 0; i < g_dev_count; i++)
        bits |= g_devs[i].dev->interrupt_bits;
    return bits;
}
