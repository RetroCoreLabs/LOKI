/**************************************************************************
** ND-100 DMA BUS MASTER - see nd_bus_master.h.                           **
**                                                                        **
** A line-for-line port of ND_DMA_MASTER.v's synchronous FSM. Each state  **
** and edge mirrors the RTL; the register update order matches the RTL's   **
** non-blocking semantics (combinational wires - bmem_fall, frozen_eff -   **
** are computed from START-of-cycle values before the case runs). Do not   **
** reorder: it is gated against the real ND-120 memory system.            **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stddef.h>   /* NULL */

#include "nd_bus_master.h"

#define ND_BUS_RELEASED  0xFFFFFFu   /* active-low idle: all ones (BD released) */

void nd_bus_master_init(nd_bus_master *m, const nd_bus_master_cfg *cfg)
{
    if (cfg != NULL)
    {
        m->cfg = *cfg;
    }
    else
    {
        /* ND_DMA_MASTER.v defaults. */
        m->cfg.timeout_ticks = 4096u;
        m->cfg.binput_hold   = false;
        m->cfg.early_rereq   = false;
        m->cfg.min_gap_ticks = 32u;
    }

    m->state       = ND_BUS_MASTER_IDLE;
    m->wr          = false;
    m->addr        = 0;
    m->wdata       = 0;
    m->rd_capture  = 0;
    m->rd_captured = false;
    m->pend        = false;
    m->pend_wr     = false;
    m->pend_addr   = 0;
    m->pend_wdata  = 0;
    m->req_frozen  = false;
    m->prev_bmem_n = true;    /* released (high) */
    m->tick_cnt    = 0;
    m->gap_cnt     = 0;
    m->phase_cnt   = 0;

    m->dma_rdata  = 0;
    m->dma_ack    = false;
    m->dma_err    = false;
    m->breq_n     = true;     /* released */
    m->outgrant_n = true;     /* released */
    m->bd_out_n   = ND_BUS_RELEASED;
    m->bapr_n     = true;
    m->binput_n   = true;
    m->bdap_n     = true;
}

void nd_bus_master_step(nd_bus_master *m, const nd_bus_master_in *in)
{
    /* Combinational wires from START-of-cycle regs/inputs (RTL lines 115-124). */
    const bool bmem_fall = (!in->bmem_n) && m->prev_bmem_n;
    const bool frozen_eff = m->req_frozen ||
                            (bmem_fall && (m->state == ND_BUS_MASTER_REQ) &&
                             (!m->breq_n));

    /* Per-cycle default: dma_ack is a single-cycle pulse (RTL line 163). */
    m->dma_ack = false;

    /* Recovery-gap countdown (RTL line 165). */
    if (m->gap_cnt != 0u)
        m->gap_cnt--;

    /* Freeze latch: sampled at the BMEM leading edge, cleared when BMEM is
     * inactive (RTL lines 169-171). Uses start-of-cycle state/breq. */
    if (in->bmem_n)
        m->req_frozen = false;
    else if (bmem_fall)
        m->req_frozen = (m->state == ND_BUS_MASTER_REQ) && (!m->breq_n);

    /* EARLY_REREQ: buffer one request arriving while busy (RTL lines 174-179). */
    if (m->cfg.early_rereq && in->dma_req &&
        (m->state != ND_BUS_MASTER_IDLE) && !m->pend)
    {
        m->pend       = true;
        m->pend_wr    = in->dma_wr;
        m->pend_addr  = in->dma_addr;
        m->pend_wdata = in->dma_wdata;
    }

    switch (m->state)
    {
    case ND_BUS_MASTER_IDLE:                              /* RTL 182-191 */
        m->dma_err = false;
        if (in->dma_req)
        {
            m->wr       = in->dma_wr;
            m->addr     = in->dma_addr & 0xFFFFFFu;
            m->wdata    = in->dma_wdata;
            m->state    = ND_BUS_MASTER_REQ;
            m->tick_cnt = 0;
        }
        break;

    case ND_BUS_MASTER_REQ:                              /* RTL 196-210 */
        /* Assert the request once the recovery gap has expired. */
        if (m->breq_n && m->gap_cnt == 0u)
            m->breq_n = false;
        /* Granted: BMEM active AND our request frozen in AND the token reached
         * us. A request raised after the BMEM edge waits for the next round. */
        if ((!in->bmem_n) && (!in->ingrant_n) && frozen_eff)
        {
            m->breq_n   = true;                          /* drop the request */
            m->bd_out_n = (~m->addr) & 0xFFFFFFu;         /* drive address (inv) */
            m->bapr_n   = false;
            m->binput_n = m->wr ? false : true;           /* low = write */
            m->phase_cnt = 2u;
            m->state    = ND_BUS_MASTER_ADDR;
        }
        break;

    case ND_BUS_MASTER_ADDR:                             /* RTL 213-234 */
        /* Hold address + BAPR for two clocks, then move to the data part. */
        if (m->phase_cnt != 0u)
        {
            m->phase_cnt--;
        }
        else
        {
            m->bapr_n = true;
            if (!m->cfg.binput_hold)
                m->binput_n = true;   /* direction latched at BAPR; release it */
            if (m->wr)
                m->bd_out_n = (~(uint32_t)m->wdata) & 0xFFFFFFu;  /* write data */
            else
                m->bd_out_n = ND_BUS_RELEASED;            /* read: BD free */
            m->bdap_n      = false;
            m->rd_captured = false;
            m->state       = ND_BUS_MASTER_DATA;
        }
        break;

    case ND_BUS_MASTER_DATA:                             /* RTL 243-260 */
        /* Read: capture the last driven value of the data window (the data
         * holds through BDRY on the real backplane; this also tolerates the
         * zero-delay RTL where the board releases its drivers just before the
         * visible BDRY edge). */
        if (!m->wr && (in->bd_in_n != ND_BUS_RELEASED))
        {
            m->rd_capture  = (uint16_t)((~in->bd_in_n) & 0xFFFFu);
            m->rd_captured = true;
        }
        if (!in->bdry_n)
        {
            if (!m->wr)
                m->dma_rdata = m->rd_captured
                                 ? m->rd_capture
                                 : (uint16_t)((~in->bd_in_n) & 0xFFFFu);
            /* Leading edge of BDRY terminates the grant: release strobes/data. */
            m->bdap_n   = true;
            m->bd_out_n = ND_BUS_RELEASED;
            m->binput_n = true;
            m->state    = ND_BUS_MASTER_END;
        }
        break;

    case ND_BUS_MASTER_END:                              /* RTL 263-281 */
        if (m->cfg.early_rereq && m->pend)
            m->breq_n = false;   /* re-assert in the cycle tail (overlaps BDRY) */
        if (in->bdry_n)          /* trailing edge of BDRY releases the bus */
        {
            m->dma_ack = true;
            m->gap_cnt = m->cfg.min_gap_ticks;
            if (m->cfg.early_rereq && m->pend)
            {
                m->wr       = m->pend_wr;
                m->addr     = m->pend_addr;
                m->wdata    = m->pend_wdata;
                m->pend     = false;
                m->tick_cnt = 0;
                m->state    = ND_BUS_MASTER_REQ;
            }
            else
            {
                m->state = ND_BUS_MASTER_IDLE;
            }
        }
        break;

    default:
        m->state = ND_BUS_MASTER_IDLE;
        break;
    }

    /* Local hang guard (RTL 287-301) - sim safety net; the real guard is the BCU. */
    if (m->cfg.timeout_ticks != 0u && m->state != ND_BUS_MASTER_IDLE)
    {
        m->tick_cnt++;
        if (m->tick_cnt >= m->cfg.timeout_ticks)
        {
            m->breq_n   = true;
            m->bapr_n   = true;
            m->bdap_n   = true;
            m->binput_n = true;
            m->bd_out_n = ND_BUS_RELEASED;
            m->dma_err  = true;
            m->dma_ack  = true;
            m->pend     = false;
            m->gap_cnt  = m->cfg.min_gap_ticks;
            m->state    = ND_BUS_MASTER_IDLE;
        }
    }

    m->prev_bmem_n = in->bmem_n;

    /* Daisy chain: combinational pass-through. We consume the token only when
     * FROZEN-in and waiting, and for the whole transfer once granted (RTL
     * 132-135). Stored here (RTL keeps it purely combinational). */
    {
        const bool claiming =
            ((m->state == ND_BUS_MASTER_REQ) && frozen_eff) ||
            (m->state == ND_BUS_MASTER_ADDR) ||
            (m->state == ND_BUS_MASTER_DATA) ||
            (m->state == ND_BUS_MASTER_END);
        m->outgrant_n = in->ingrant_n || claiming;
    }
}

void nd_bus_master_get_out(const nd_bus_master *m, nd_bus_master_out *out)
{
    out->dma_rdata  = m->dma_rdata;
    out->dma_ack    = m->dma_ack;
    out->dma_err    = m->dma_err;
    out->dma_busy   = (m->state != ND_BUS_MASTER_IDLE);
    out->breq_n     = m->breq_n;
    out->outgrant_n = m->outgrant_n;
    out->bd_out_n   = m->bd_out_n;
    out->bapr_n     = m->bapr_n;
    out->binput_n   = m->binput_n;
    out->bdap_n     = m->bdap_n;
}
