/**************************************************************************
** ND DEVICE REGISTRY - see nd_devices.h.                                 **
**                                                                        **
** Phase A: one line printer (thumbwheel 0 -> IOX base 0430, ident 03,     **
** interrupt level 10) on the nd_char seam, backed by a "paper" sink that   **
** records + logs each printed byte. Dispatch is a small LINQ-free switch   **
** over a device table keyed by each core's claimed IOX address range.      **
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

#if NDM_ENABLE_DEBUG
#include "ndm_dbg.h"
#define LP_DEVCLASS  NDM_DEV_LINEPRINTER
#else
#define LP_DEVCLASS  5u            /* mirrors ndm_dev_class ordering */
#endif

#define ND_MAX_DEVICES 8

/* --- the "paper" character backend ------------------------------------- *
 * The line printer's TX bytes land here. A real card would push them to a
 * parallel port; for validation we record the last byte + a count and log
 * each one (so a printed 'A' is visible in /log.txt and on the console).
 * Same-tick, non-blocking: start accepts, poll completes. */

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
        p->last  = req->value;
        p->count++;
        /* Observability: an event for the logger + a console echo. */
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
        /* Line printer never GETs, but answer cleanly if asked. */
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
    paper_start,
    paper_poll,
    paper_busy,
    NULL,          /* rx_ready - not a live input endpoint */
    NULL,          /* reset    - no stream to rewind        */
    &g_paper
};

/* --- bus services the cores may call OUT to ---------------------------- */

static uint64_t hal_ticks(void *ctx)
{
    (void)ctx;
    return time_us_64();
}

/* irq_set NULL: we poll interrupt_bits via tick() (nd_devices_int_bits).
 * dma_* NULL: the line printer is not a DMA device. */
static const nd_bus_hal g_hal = {
    NULL,          /* irq_set   */
    NULL,          /* dma_start */
    NULL,          /* dma_poll  */
    NULL,          /* dma_busy  */
    hal_ticks
};

/* --- the registry ------------------------------------------------------- */

static nd_char_queue g_paper_q;
static nd_lineprinter g_lp;

static nd_device *g_devs[ND_MAX_DEVICES];
static int        g_dev_count = 0;

void nd_devices_init(void)
{
    g_dev_count = 0;
    memset(&g_paper, 0, sizeof g_paper);

    /* Byte seam: the printer PUTs onto this queue, the paper backend drains. */
    nd_char_queue_init(&g_paper_q, &g_paper_dev);

    /* Line printer, thumbwheel 0 (base 0430, ident 03, level 10). */
    if (nd_lineprinter_init(&g_lp, 0, &g_hal, NULL, &g_paper_q))
        g_devs[g_dev_count++] = nd_lineprinter_device(&g_lp);
}

void nd_devices_dispatch(const bus_cycle *c, bus_response *r)
{
    int i;

    memset(r, 0, sizeof *r);
    if (c == NULL)
        return;

    switch (c->op)
    {
    case BUS_IOX_READ:
        for (i = 0; i < g_dev_count; i++)
        {
            nd_device *d = g_devs[i];
            if (nd_device_claims(d, c->address))
            {
                r->rdata      = d->vt->read(d, c->address);
                r->drove_data = true;
                r->dev_type   = LP_DEVCLASS;   /* Phase A: only the LP        */
                r->dev_unit   = g_lp.channel;
                return;
            }
        }
        break;

    case BUS_IOX_WRITE:
        for (i = 0; i < g_dev_count; i++)
        {
            nd_device *d = g_devs[i];
            if (nd_device_claims(d, c->address))
            {
                d->vt->write(d, c->address, c->wdata);
                r->dev_type = LP_DEVCLASS;
                r->dev_unit = g_lp.channel;
                return;
            }
        }
        break;

    case BUS_IDENT:
        for (i = 0; i < g_dev_count; i++)
        {
            nd_device *d = g_devs[i];
            uint16_t code = d->vt->ident(d, c->level);
            if (code != 0)                     /* first answerer wins          */
            {
                r->ident_code = code;
                r->dev_type   = LP_DEVCLASS;
                r->dev_unit   = g_lp.channel;
                return;
            }
        }
        break;

    default:
        break;
    }
    /* No claimant: response stays zeroed (no data, no ident). */
}

void nd_devices_tick(void)
{
    int i;
    for (i = 0; i < g_dev_count; i++)
    {
        nd_device *d = g_devs[i];
        (void)d->vt->tick(d);          /* updates interrupt_bits + submits TX  */
    }
    nd_char_queue_tick(&g_paper_q);    /* advance the byte backend one action  */
}

uint16_t nd_devices_int_bits(void)
{
    uint16_t bits = 0;
    int i;
    for (i = 0; i < g_dev_count; i++)
        bits |= g_devs[i]->interrupt_bits;
    return bits;
}
