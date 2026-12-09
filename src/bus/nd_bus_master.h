/**************************************************************************
** ND-100 DMA BUS MASTER - request/grant + one-word memory reference      **
**                                                                        **
** A dependency-free C port of                                            **
** nd-120/Verilog/ND-BUS-DEVICES/DMA/circuit/ND_DMA_MASTER.v - the engine  **
** every DMA controller (floppy DMA, SMD) uses to move single words        **
** directly with NORD-100 memory. Protocol per ND-06.016.01 chapter V;     **
** see docs/BUS-PROTOCOL.md (was ND-100-BUS-PROTOCOL.md) sec 6 for the   **
** phase-by-phase                                                        **
** spec (byte-verified against this RTL).                                  **
**                                                                        **
** THE BUS-REQUEST PHASE YOU MUST FOLLOW (the whole point of this module): **
**   1. assert BREQ (wired-OR) and wait                                    **
**   2. the BCU answers with BMEM; its LEADING edge FREEZES request status **
**      (only a request active before that edge joins this grant round)    **
**   3. the grant token daisy-chains INGRANT -> OUTGRANT; the first frozen  **
**      requester consumes it, others pass it on                           **
**   4. granted: release BREQ, drive the 24-bit address + BAPR, BINPUT =    **
**      direction (low = memory write, high = memory read)                 **
**   5. data phase (read: BD free + BDAP, memory drives data + BDRY;        **
**      write: data + BDAP, memory strobes + BDRY = accepted)               **
**   6. BDRY leading edge ends the grant, trailing edge releases the bus.   **
**      ONE WORD PER ALLOCATION - block transfers re-request per word.      **
**                                                                        **
** Same signal convention as nd_bus_slave: every *_n is the raw wire LEVEL, **
** active low - true(1)=released/high, false(0)=ASSERTED/low. BD is raw     **
** (active low, inverted); released = 0xFFFFFF.                            **
**                                                                        **
** Client (device core) side is one word per request: pulse dma_req when   **
** !dma_busy; poll dma_ack. The word counter / core-address register sits  **
** ABOVE this and re-requests per word.                                   **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef ND_BUS_MASTER_H
#define ND_BUS_MASTER_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Behaviour knobs - the ND_DMA_MASTER.v parameters, defaults noted. */
typedef struct nd_bus_master_cfg
{
    /** Local hang guard in sysclk ticks; 0 disables (RTL default 4096). The
     *  REAL guard is the BCU's 8 us timer -> MOR; this only stops a stuck FSM. */
    uint16_t timeout_ticks;

    /** false = release BINPUT with BAPR (correct: memory latched direction at
     *  BAPR); true = hold BINPUT to the BDRY leading edge (validation variant). */
    bool binput_hold;

    /** true = a dma_req arriving mid-transfer is buffered and BREQ re-asserted
     *  in the cycle tail; false = a new request is taken only after dma_ack. */
    bool early_rereq;

    /** Recovery gap between granted DMA cycles, EXPRESSED IN sysclk ticks (=
     *  calls to nd_bus_master_step). It exists because the memory-side grant/
     *  decode chain (BLRQ latch, BCGNT 25/50 ns stages) must unwind after BDRY
     *  before it can latch the next externally strobed address; re-request
     *  sooner and the arbiter re-grants but no RAM cycle happens - a back-to-back
     *  READ burst silently loses every second word (writes are buffered, reads
     *  are not).
     *
     *  UNITS - the invariant is a real-TIME interval, ~1.4 us (the ND-100 DMA
     *  controller re-request cadence, manual II.4), NOT a fixed count. This
     *  portable FSM cannot know wall time, so the LAYER that drives the master
     *  must convert for ITS timebase (the rate at which it calls _step):
     *  min_gap_ticks = ceil(1.4 us * step_rate) - use ND_DMA_MIN_GAP_TICKS()
     *  below, do NOT copy a raw count across implementations. The nd-120 sim's
     *  "32" is only ~1.4 us at its clock; the virtual nd_bus_master_hal path
     *  uses 0 (its model has no memory-decode latency); a real-pins Pico backend
     *  must derive it from 1.4 us. 0 disables the gap.
     *
     *  HONESTY: ~1.4 us is a safe, hardware-faithful target (manual cadence; a
     *  zero gap demonstrably loses cycles in the full-RTL gate) - it is NOT a
     *  swept minimum. Run tighter only after measuring on real silicon/memory.
     *  See docs/BUS-SCENARIOS.md sec 8. */
    uint8_t min_gap_ticks;
} nd_bus_master_cfg;

/** The ND-100 DMA re-request recovery interval, ~1.4 us (manual II.4). */
#define ND_DMA_REREQ_GAP_NS  1400u

/** Convert the recovery interval to a min_gap_ticks count for a given step rate
 *  (Hz = how often YOU call nd_bus_master_step). Use this instead of a literal -
 *  the raw tick count is timebase-specific. ceil(1.4us * f), clamped to uint8_t;
 *  if 1.4 us needs > 255 of your ticks, step the master coarser or gate the
 *  re-request in your own layer. */
static inline uint8_t nd_dma_min_gap_ticks(uint32_t step_rate_hz)
{
    uint64_t t = ((uint64_t)step_rate_hz * ND_DMA_REREQ_GAP_NS + 999999999u)
                 / 1000000000u;                    /* ceil(f * 1.4e-6) */
    return (t > 255u) ? (uint8_t)255u : (uint8_t)t;
}
#define ND_DMA_MIN_GAP_TICKS(step_rate_hz)  nd_dma_min_gap_ticks((step_rate_hz))

/** Inputs sampled each step: the client request + the bus as seen by the master. */
typedef struct nd_bus_master_in
{
    /* client (device core) side */
    bool     dma_req;      /* pulse: start a transfer (accepted when !busy)     */
    bool     dma_wr;       /* with req: false = memory read, true = memory write */
    uint32_t dma_addr;     /* 24-bit physical memory address                    */
    uint16_t dma_wdata;    /* write data                                        */

    /* ND-100 bus, master side (all active low) */
    bool     ingrant_n;    /* grant token in (BCU / upstream module's OUTGRANT) */
    bool     bmem_n;       /* memory-cycle enable; leading edge freezes requests */
    uint32_t bd_in_n;      /* BD as driven by others (read data from memory)    */
    bool     bdry_n;       /* data ready from memory                            */
} nd_bus_master_in;

/** Outputs driven each step. */
typedef struct nd_bus_master_out
{
    /* client side */
    uint16_t dma_rdata;    /* read data, valid with dma_ack                     */
    bool     dma_ack;      /* pulse: transfer complete                          */
    bool     dma_err;      /* with ack: local timeout hit                       */
    bool     dma_busy;     /* true while a transfer is in flight                */

    /* ND-100 bus, master side (all active low) */
    bool     breq_n;       /* bus request (wired-OR)                            */
    bool     outgrant_n;   /* grant token out (to the next module)             */
    uint32_t bd_out_n;     /* we drive the bus (address / write data); FFFFFF idle */
    bool     bapr_n;       /* address present strobe                            */
    bool     binput_n;     /* direction: low = write (input to memory)         */
    bool     bdap_n;       /* data present / BD-free strobe (master-driven)     */
} nd_bus_master_out;

/** Internal FSM phase (mirrors ND_DMA_MASTER.v ST_*). */
typedef enum
{
    ND_BUS_MASTER_IDLE = 0,
    ND_BUS_MASTER_REQ  = 1,   /* BREQ out, waiting for BMEM + INGRANT           */
    ND_BUS_MASTER_ADDR = 2,   /* address on BD with BAPR                        */
    ND_BUS_MASTER_DATA = 3,   /* BDAP out, waiting for BDRY                     */
    ND_BUS_MASTER_END  = 4    /* BDRY seen: strobe/complete, wait release       */
} nd_bus_master_phase;

typedef struct nd_bus_master
{
    nd_bus_master_cfg cfg;

    nd_bus_master_phase state;
    bool     wr;
    uint32_t addr;
    uint16_t wdata;
    uint16_t rd_capture;   /* last driven bus value seen in the data window     */
    bool     rd_captured;

    bool     pend;         /* early-rereq: buffered next request                */
    bool     pend_wr;
    uint32_t pend_addr;
    uint16_t pend_wdata;

    bool     req_frozen;   /* our request status latched at the BMEM edge        */
    bool     prev_bmem_n;
    uint16_t tick_cnt;     /* timeout counter                                   */
    uint8_t  gap_cnt;      /* recovery-gap countdown                            */
    uint8_t  phase_cnt;    /* small strobe-width counter (address hold)         */

    /* Held outputs (the driven regs persist across steps). */
    uint16_t dma_rdata;
    bool     dma_ack;
    bool     dma_err;
    bool     breq_n;
    bool     outgrant_n;
    uint32_t bd_out_n;
    bool     bapr_n;
    bool     binput_n;
    bool     bdap_n;
} nd_bus_master;

/** Init to power-on state. cfg is copied. Pass cfg=NULL for the RTL defaults
 *  (timeout 4096, binput_hold false, early_rereq false, min_gap 32). */
void nd_bus_master_init(nd_bus_master *m, const nd_bus_master_cfg *cfg);

/** Advance one bus clock: update the FSM from the inputs. */
void nd_bus_master_step(nd_bus_master *m, const nd_bus_master_in *in);

/** Read the currently driven outputs (from the registers). */
void nd_bus_master_get_out(const nd_bus_master *m, nd_bus_master_out *out);

#ifdef __cplusplus
}
#endif

#endif /* ND_BUS_MASTER_H */
