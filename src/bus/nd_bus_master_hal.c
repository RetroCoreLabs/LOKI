/**************************************************************************
** DMA HAL over nd_bus_master - see nd_bus_master_hal.h.                  **
**                                                                        **
** Co-simulates an nd_bus_master against a virtual BCU + memory model      **
** (a direct port of the model in test/host/test_bus_master.c, but with    **
** the memory being the nd_ndmem window). Both step one bus clock per      **
** mh_clk(), each reading the other's previous-edge outputs.               **
**                                                                        **
** The engine calls dma_start once (kick) then dma_poll each tick; we step **
** the co-sim one clock per call. The master's own timeout guard bounds a  **
** stuck cycle, so no call can spin forever.                               **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <string.h>

#include "nd_bus_master_hal.h"
#include "nd_dev_lock.h"
#include "nd_bus_master.h"
#include "nd_ndmem.h"

#define BD_RELEASED 0xFFFFFFu

/* BCU + memory model states (mirrors the DMA testbench M_* FSM). */
typedef enum { M_IDLE, M_ARB, M_WAITA, M_WAITD, M_REPLY, M_REL } mstate;

static struct
{
    nd_bus_master master;

    /* BCU + memory model (memory ops go to nd_ndmem). */
    mstate   m_state;
    uint8_t  arb_delay;
    uint8_t  m_cnt;
    uint32_t m_addr;
    bool     m_write;
    bool     bmem_n;
    bool     grant_head_n;
    bool     bdry_n;
    uint32_t mem_bd_n;

    /* client-request handling */
    bool     busy;          /* a word is in flight (start..ack)            */
    bool     acked;         /* the in-flight word completed this clk        */
    bool     drive_req;     /* assert dma_req on the next step (the kick)    */
    uint32_t pending_addr;
    bool     pending_wr;
    uint16_t pending_wdata;
    uint16_t last_rdata;
    bool     last_err;

    uint64_t tick;          /* free-running clock, for the hal ticks()      */
} g_mh;

/* One BCU/memory step against the shared nd_ndmem window. Inputs are the
 * shared bus wires (active low) from the master's registered outputs. */
static void model_step(bool breq_n, bool bapr_n, bool binput_n,
                       bool bdap_n, uint32_t bd_bus_n)
{
    switch (g_mh.m_state)
    {
    case M_IDLE:
        if (!breq_n) { g_mh.m_cnt = g_mh.arb_delay; g_mh.m_state = M_ARB; }
        break;
    case M_ARB:
        if (g_mh.m_cnt != 0) g_mh.m_cnt--;
        else { g_mh.bmem_n = false; g_mh.grant_head_n = false; g_mh.m_state = M_WAITA; }
        break;
    case M_WAITA:
        if (!bapr_n)
        {
            g_mh.m_addr  = (~bd_bus_n) & 0xFFFFFFu;
            g_mh.m_write = (!binput_n);        /* BINPUT low = write */
            g_mh.m_state = M_WAITD;
        }
        break;
    case M_WAITD:
        if (!bdap_n)
        {
            if (g_mh.m_write)
                nd_ndmem_write(g_mh.m_addr, (uint16_t)((~bd_bus_n) & 0xFFFFu));
            else
                g_mh.mem_bd_n = (~(uint32_t)nd_ndmem_read(g_mh.m_addr)) & 0xFFFFFFu;
            g_mh.bdry_n       = false;         /* data ready / accepted */
            g_mh.grant_head_n = true;          /* BDRY leading edge kills the grant */
            g_mh.m_state      = M_REPLY;
        }
        break;
    case M_REPLY:
        if (bdap_n)                            /* master released BDAP */
        {
            g_mh.bdry_n   = true;              /* trailing edge releases the bus */
            g_mh.mem_bd_n = BD_RELEASED;
            g_mh.bmem_n   = true;
            g_mh.m_state  = M_REL;
        }
        break;
    case M_REL:
        g_mh.m_state = M_IDLE;
        break;
    }
}

/* One shared bus clock: build the wired bus from pre-step registered outputs,
 * step the master and the model, then latch any completion. */
static void mh_clk(void)
{
    nd_bus_master_out ao;
    nd_bus_master_in  in;
    uint32_t bd_bus;

    g_mh.tick++;

    nd_bus_master_get_out(&g_mh.master, &ao);   /* master's registered outputs */
    bd_bus = ao.bd_out_n & g_mh.mem_bd_n;        /* wired-AND (single master)   */

    in.dma_req   = g_mh.drive_req;
    in.dma_wr    = g_mh.pending_wr;
    in.dma_addr  = g_mh.pending_addr;
    in.dma_wdata = g_mh.pending_wdata;
    in.ingrant_n = g_mh.grant_head_n;
    in.bmem_n    = g_mh.bmem_n;
    in.bd_in_n   = bd_bus;
    in.bdry_n    = g_mh.bdry_n;

    nd_bus_master_step(&g_mh.master, &in);
    g_mh.drive_req = false;                       /* dma_req is a one-clock pulse */
    model_step(ao.breq_n, ao.bapr_n, ao.binput_n, ao.bdap_n, bd_bus);

    nd_bus_master_get_out(&g_mh.master, &ao);     /* post-step: did it complete? */
    if (ao.dma_ack)
    {
        g_mh.last_rdata = ao.dma_rdata;
        g_mh.last_err   = ao.dma_err;
        g_mh.acked      = true;
    }
}

/* --- the nd_bus_hal seam ------------------------------------------------- */

static bool mh_dma_start(void *ctx, uint32_t address, bool is_write, uint16_t wdata)
{
    (void)ctx;
    if (g_mh.busy)
        return false;                            /* one word at a time */

    g_mh.pending_addr  = address & 0xFFFFFFu;
    g_mh.pending_wr    = is_write;
    g_mh.pending_wdata = wdata;
    g_mh.busy          = true;
    g_mh.acked         = false;
    g_mh.drive_req     = true;
    mh_clk();                                    /* kick: IDLE->REQ latches it */
    return true;
}

static bool mh_dma_poll(void *ctx, uint16_t *out_rdata, bool *out_err)
{
    (void)ctx;
    if (!g_mh.busy)
        return false;

    mh_clk();
    if (g_mh.acked)
    {
        if (out_rdata) *out_rdata = g_mh.last_rdata;
        if (out_err)   *out_err   = g_mh.last_err;
        g_mh.busy = false;
        return true;
    }
    return false;
}

static bool mh_dma_busy(void *ctx)
{
    (void)ctx;
    return g_mh.busy;
}

static uint64_t mh_ticks(void *ctx)
{
    (void)ctx;
    return g_mh.tick;
}

static const nd_bus_hal g_hal = {
    .dma_start = mh_dma_start,
    .dma_poll  = mh_dma_poll,
    .dma_busy  = mh_dma_busy,
    .ticks     = mh_ticks,
    .lock      = nd_dev_lock,
    .unlock    = nd_dev_unlock
};

void nd_bus_master_hal_init(void)
{
    /* Virtual timings: no recovery gap needed (the model is deterministic, its
     * memory has no BLRQ/BCGNT decode latency to unwind); the master's timeout
     * guard still bounds a stuck cycle. A REAL-pins DMA-master backend must NOT
     * copy this 0 - it has to honour the ~1.4 us re-request interval, derived
     * for its step rate via ND_DMA_MIN_GAP_TICKS() (see nd_bus_master.h). */
    nd_bus_master_cfg cfg = {
        .timeout_ticks = 4096u,
        .binput_hold   = false,
        .early_rereq   = false,
        .min_gap_ticks = 0u
    };

    memset(&g_mh, 0, sizeof g_mh);
    nd_bus_master_init(&g_mh.master, &cfg);

    g_mh.arb_delay    = 2u;
    g_mh.bmem_n       = true;
    g_mh.grant_head_n = true;
    g_mh.bdry_n       = true;
    g_mh.mem_bd_n     = BD_RELEASED;
    g_mh.m_state      = M_IDLE;
}

const nd_bus_hal *nd_bus_master_hal_get(void)
{
    return &g_hal;
}
