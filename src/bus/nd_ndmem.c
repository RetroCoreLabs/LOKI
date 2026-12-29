/**************************************************************************
** ND MEMORY (virtual) + DMA HAL - see nd_ndmem.h.                        **
**                                                                        **
** The DMA HAL mirrors ND_DMA_MASTER's client port exactly as nd_dma_engine **
** expects: dma_start latches one word transfer (accepted only when idle), **
** dma_poll completes it on a later tick returning read data / error. Same- **
** tick memory access is fine here (no real bus latency), but the two-phase **
** start/poll shape is kept so the engine's per-word handshake is unchanged  **
** when the gpio backend replaces this.                                     **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <string.h>

#include "pico/time.h"    /* time_us_64 - the hal tick counter */

#include "nd_ndmem.h"
#include "nd_dev_lock.h"

static uint16_t g_mem[ND_NDMEM_WORDS];

/* In-flight DMA word state (one at a time - the engine serialises the bus). */
static bool     g_pending = false;
static uint16_t g_rdata   = 0;
static bool     g_err     = false;

/* --- memory --------------------------------------------------------------- */

void nd_ndmem_init(void)
{
    nd_dev_lock_init();
    memset(g_mem, 0, sizeof g_mem);
    g_pending = false;
    g_err     = false;
}

uint16_t nd_ndmem_read(uint32_t word_addr)
{
    return (word_addr < ND_NDMEM_WORDS) ? g_mem[word_addr] : 0u;
}

void nd_ndmem_write(uint32_t word_addr, uint16_t value)
{
    if (word_addr < ND_NDMEM_WORDS)
        g_mem[word_addr] = value;
}

/* --- DMA HAL (driven by nd_dma_engine, one word per tick) ----------------- */

static bool ndmem_dma_start(void *ctx, uint32_t address, bool is_write, uint16_t wdata)
{
    (void)ctx;
    if (g_pending)
        return false;                       /* busy: engine waits           */

    g_err = (address >= ND_NDMEM_WORDS);    /* out of range = no mem contact */
    if (is_write)
        nd_ndmem_write(address, wdata);
    else
        g_rdata = nd_ndmem_read(address);

    g_pending = true;                       /* completes on the next poll    */
    return true;
}

static bool ndmem_dma_poll(void *ctx, uint16_t *out_rdata, bool *out_err)
{
    (void)ctx;
    if (!g_pending)
        return false;

    if (out_rdata) *out_rdata = g_rdata;
    if (out_err)   *out_err   = g_err;
    g_pending = false;
    return true;                            /* ack: transfer complete        */
}

static bool ndmem_dma_busy(void *ctx)
{
    (void)ctx;
    return g_pending;
}

static uint64_t ndmem_ticks(void *ctx)
{
    (void)ctx;
    return time_us_64();
}

/* Designated init: irq_set unused by the engine, .trace NULL (tracing off).
 * Designated so a new nd_bus_hal field never leaves a positional slot unset. */
static const nd_bus_hal g_dma_hal = {
    .dma_start = ndmem_dma_start,
    .dma_poll  = ndmem_dma_poll,
    .dma_busy  = ndmem_dma_busy,
    .ticks     = ndmem_ticks,
    .lock      = nd_dev_lock,
    .unlock    = nd_dev_unlock
};

const nd_bus_hal *nd_ndmem_dma_hal(void)
{
    return &g_dma_hal;
}
