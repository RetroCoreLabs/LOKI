/**************************************************************************
** HOST TEST - nd_bus_grant_gate.c: the DMA grant chain gate              **
**                                                                       **
** Part 1 drives the gate alone with scripted bus steps. Part 2 puts it    **
** between the REAL nd_bus_master and a small bus control unit + memory    **
** model and moves DMA words through it.                                  **
**                                                                       **
** In both parts the test plays the caller (nd_bus_gpio.c): it holds the   **
** chain pin, feeds its level back, and refuses to raise the block while   **
** INGRANT~ is low. After EVERY step it checks the safety property: the    **
** master is shown a grant only if the chain pin has been blocked without  **
** a gap since before that round's BMEM~ edge. If that ever fails, LOKI    **
** and the next slot could both become bus master.                        **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>

#include "td_test.h"
#include "nd_bus_grant_gate.h"
#include "nd_bus_master.h"

/* Wire levels: 1 = released/high, 0 = asserted/low. */
#define REL true
#define ASR false

#define BD_RELEASED 0xFFFFFFu
#define INV(x)      ((~(uint32_t)(x)) & 0xFFFFFFu)

/* ====================================================================== *
 *  the caller's part: the chain pin and the safety check                 *
 * ====================================================================== */

static nd_bus_grant_gate g;
static nd_grant_gate_out out;

static bool pin_blocked;      /* the chain pin, as the caller holds it        */
static bool prev_bmem = REL;  /* for the harness's own BMEM~ edge detection   */
static bool gap_since_bmem;   /* pin was open at or after the last BMEM~ fall */

static void reset_all(void)
{
    nd_bus_grant_gate_init(&g);
    pin_blocked    = false;
    prev_bmem      = REL;
    gap_since_bmem = true;
}

/* The caller's pin rule: opening is always allowed, blocking only while
 * INGRANT~ is high. */
static void apply_pin(bool ingrant_n)
{
    if (out.chain_block == pin_blocked)
        return;
    if (out.chain_block && !ingrant_n)
        return;
    pin_blocked = out.chain_block;
}

static void check_safety(const char *where)
{
    if (!pin_blocked)
        gap_since_bmem = true;
    if (!out.ingrant_n)
        CHECK(pin_blocked && !gap_since_bmem, where);
}

/* One bus step, as nd_bus_gpio_poll() does it. */
static void step(bool bmem_n, bool ingrant_n, bool want_breq)
{
    nd_grant_gate_in in;

    if (!bmem_n && prev_bmem)             /* BMEM~ falling: a new freeze point */
        gap_since_bmem = !pin_blocked;
    prev_bmem = bmem_n;

    in.bmem_n           = bmem_n;
    in.ingrant_n        = ingrant_n;
    in.want_breq        = want_breq;
    in.chain_is_blocked = pin_blocked;

    nd_bus_grant_gate_step(&g, &in, &out);
    apply_pin(ingrant_n);
    check_safety("safety: a grant is shown only behind an unbroken block");
}

static void idle(int n, bool want_breq)
{
    int i;
    for (i = 0; i < n; i++)
        step(REL, REL, want_breq);
}

/* ====================================================================== *
 *  part 2: the real master behind the gate, against a BCU + memory model  *
 * ====================================================================== */

#define MEM_ADDR  0x012345u
#define MEM_WORD  0xBEEFu

typedef struct
{
    /* bus lines the model drives */
    bool     bmem_n;
    bool     ingrant_n;       /* as it arrives at LOKI                          */
    bool     bdry_n;
    uint32_t bd_n;            /* BD as driven by memory                         */

    int      stage;           /* 0 idle, 1 BMEM out, 2 INGRANT out, 3 BDRY out  */
    bool     other_requests;  /* a card BEHIND LOKI is requesting too           */
    bool     grant_was_passed;/* the grant reached the slot behind LOKI         */

    uint32_t addr_seen;
    uint16_t data_written;
    bool     saw_write;
} bcu_model;

static bcu_model     bcu;
static nd_bus_master master;

static void bcu_reset(void)
{
    bcu.bmem_n = REL;
    bcu.ingrant_n = REL;
    bcu.bdry_n = REL;
    bcu.bd_n = BD_RELEASED;
    bcu.stage = 0;
    bcu.other_requests = false;
    bcu.grant_was_passed = false;
    bcu.addr_seen = 0u;
    bcu.data_written = 0u;
    bcu.saw_write = false;
}

/* One clock of the bus control unit + memory, seeing the lines LOKI drives.
 * `passed` = INGRANT~ is low and LOKI's chain pin lets it through. */
static void bcu_step(bool breq_n, const nd_bus_master_out *mo)
{
    const bool anyone_requests = (!breq_n) || bcu.other_requests;
    const bool passed = (!bcu.ingrant_n) && !pin_blocked;

    if (passed)
        bcu.grant_was_passed = true;

    switch (bcu.stage)
    {
    case 0:                                    /* idle: start a round on request */
        if (anyone_requests)
        {
            bcu.bmem_n = ASR;                  /* freezes the request status */
            bcu.stage = 1;
        }
        break;

    case 1:                                    /* the grant follows BMEM~ */
        bcu.ingrant_n = ASR;
        bcu.stage = 2;
        break;

    case 2:                                    /* wait for a master's cycle */
        if (!mo->bapr_n)
        {
            bcu.addr_seen = (~mo->bd_out_n) & 0xFFFFFFu;
            bcu.saw_write = !mo->binput_n;
        }
        if (!mo->bdap_n)                       /* data strobe: memory answers */
        {
            if (bcu.saw_write)
                bcu.data_written = (uint16_t)((~mo->bd_out_n) & 0xFFFFu);
            else
                bcu.bd_n = INV(MEM_WORD);
            bcu.bdry_n = ASR;
            bcu.bmem_n = REL;                  /* BDRY~ leading edge ends the grant */
            bcu.ingrant_n = REL;
            bcu.stage = 3;
        }
        else if (passed && bcu.other_requests)
        {
            /* The card behind LOKI took the grant and ran its own cycle. */
            bcu.other_requests = false;
            bcu.bmem_n = REL;
            bcu.ingrant_n = REL;
            bcu.stage = 0;
        }
        break;

    case 3:                                    /* BDAP~ released -> BDRY~ released */
        if (mo->bdap_n)
        {
            bcu.bdry_n = REL;
            bcu.bd_n = BD_RELEASED;
            bcu.stage = 0;
        }
        break;

    default:
        bcu.stage = 0;
        break;
    }
}

static nd_bus_master_out master_out;
static bool              breq_pin = REL;   /* BREQ~ as LOKI drives it on the bus */

/* One LOKI bus-loop step with the master behind the gate. */
static void loki_step(bool dma_req, bool dma_wr, uint16_t wdata)
{
    nd_grant_gate_in gi;
    nd_bus_master_in mi;

    if (!bcu.bmem_n && prev_bmem)
        gap_since_bmem = !pin_blocked;
    prev_bmem = bcu.bmem_n;

    nd_bus_master_get_out(&master, &master_out);

    gi.bmem_n           = bcu.bmem_n;
    gi.ingrant_n        = bcu.ingrant_n;
    gi.want_breq        = !master_out.breq_n;
    gi.chain_is_blocked = pin_blocked;
    nd_bus_grant_gate_step(&g, &gi, &out);

    mi.dma_req   = dma_req;
    mi.dma_wr    = dma_wr;
    mi.dma_addr  = MEM_ADDR;
    mi.dma_wdata = wdata;
    mi.ingrant_n = out.ingrant_n;          /* the gated grant, never the raw one */
    mi.bmem_n    = bcu.bmem_n;
    mi.bd_in_n   = bcu.bd_n;
    mi.bdry_n    = bcu.bdry_n;
    nd_bus_master_step(&master, &mi);
    nd_bus_master_get_out(&master, &master_out);

    apply_pin(bcu.ingrant_n);
    breq_pin = out.breq_n;
    check_safety("safety (master): a grant is shown only behind an unbroken block");

    /* The master may only be in its cycle while it holds a grant that is ours,
     * or in the tail after the BCU has taken the grant back. */
    if (master.state == ND_BUS_MASTER_ADDR)
        CHECK(pin_blocked, "master: address phase only behind a blocked chain");

    bcu_step(breq_pin, &master_out);
}

/* Run one DMA word to completion. Returns the number of steps, or -1. */
static int run_word(bool wr, uint16_t wdata)
{
    int steps;

    loki_step(true, wr, wdata);                    /* the request pulse */
    for (steps = 1; steps < 200; steps++)
    {
        loki_step(false, wr, wdata);
        if (master_out.dma_ack)
            return steps;
    }
    return -1;
}

int main(void)
{
    /* ================= PART 1: the gate alone ============================ */

    /* ---- 1. no request: chain passes, a grant is never ours ---- */
    reset_all();
    idle(3, false);
    CHECK(!pin_blocked, "idle: chain passes with no request");
    CHECK(out.breq_n, "idle: BREQ released");
    step(ASR, REL, false);                          /* somebody's BMEM          */
    step(ASR, ASR, false);                          /* somebody's grant         */
    CHECK(out.ingrant_n, "idle: the grant is not shown to the master");
    CHECK(!pin_blocked, "idle: the grant passes to the next slot");
    step(REL, REL, false);

    /* ---- 2. block BEFORE requesting ---- */
    reset_all();
    step(REL, REL, true);
    CHECK(pin_blocked, "request: step 1 blocks the chain");
    CHECK(out.breq_n, "request: step 1 does NOT assert BREQ yet");
    step(REL, REL, true);
    CHECK(!out.breq_n, "request: step 2 asserts BREQ, the block was seen in place");

    /* ---- 3. our grant: taken, chain stays blocked ---- */
    step(ASR, REL, true);                           /* BMEM: we are frozen in   */
    CHECK(out.ingrant_n, "ours: nothing shown before INGRANT arrives");
    step(ASR, ASR, true);                           /* INGRANT arrives          */
    CHECK(!out.ingrant_n, "ours: the grant is shown to the master");
    CHECK(pin_blocked, "ours: chain blocked");
    step(ASR, ASR, false);                          /* master granted: drops BREQ */
    CHECK(out.breq_n, "ours: BREQ released at once");
    CHECK(!out.ingrant_n && pin_blocked, "ours: grant held, chain still blocked");
    step(REL, REL, false);                          /* BDRY: BCU ends the grant */
    CHECK(out.ingrant_n, "ours: released when INGRANT goes high");
    CHECK(!pin_blocked, "ours: chain passes again, no request left");

    /* ---- 4. freeze: BMEM fell before our BREQ was out ---- */
    reset_all();
    step(REL, REL, true);                           /* block written            */
    step(ASR, REL, true);                           /* BMEM: somebody else's round */
    CHECK(!out.breq_n, "freeze: our BREQ does go out during that round");
    step(ASR, ASR, true);                           /* its grant reaches us     */
    CHECK(out.ingrant_n, "freeze: not ours, we asked after BMEM");
    CHECK(!pin_blocked, "freeze: passed on to the next slot");
    CHECK(out.breq_n, "freeze: BREQ taken back while the chain is open");
    step(REL, REL, true);                           /* round over: block again  */
    CHECK(pin_blocked, "freeze: chain blocked again");
    CHECK(out.breq_n, "freeze: BREQ waits until the block is seen");
    step(REL, REL, true);
    CHECK(!out.breq_n, "freeze: BREQ back on the bus");
    step(ASR, REL, true);                           /* the NEXT round           */
    step(ASR, ASR, true);
    CHECK(!out.ingrant_n, "freeze: the next round's grant is ours");
    step(ASR, ASR, false);
    step(REL, REL, false);

    /* ---- 5. BMEM cycles with no grant (the CPU's own memory cycles) ---- */
    reset_all();
    idle(2, true);                                  /* BREQ on the bus          */
    step(ASR, REL, true);
    step(REL, REL, true);                           /* a memory cycle, no grant */
    step(ASR, REL, true);
    step(REL, REL, true);
    CHECK(pin_blocked && !out.breq_n, "cpu cycles: still blocked, still requesting");
    step(ASR, REL, true);                           /* now the DMA round        */
    step(ASR, ASR, true);
    CHECK(!out.ingrant_n, "cpu cycles: the grant that finally comes is ours");
    step(ASR, ASR, false);
    step(REL, REL, false);

    /* ---- 6. never block into a passing grant ---- */
    reset_all();
    step(ASR, REL, false);
    step(ASR, ASR, false);                          /* somebody's grant passing */
    step(ASR, ASR, true);                           /* we want the bus now      */
    CHECK(!pin_blocked, "inflight: the block is NOT raised while INGRANT is low");
    CHECK(out.breq_n, "inflight: so BREQ is not asserted either");
    step(REL, REL, true);
    CHECK(pin_blocked, "inflight: blocked once the grant is over");
    CHECK(out.breq_n, "inflight: BREQ waits one more step");
    step(REL, REL, true);
    CHECK(!out.breq_n, "inflight: BREQ asserted behind the confirmed block");

    /* ---- 7. request withdrawn before the grant ---- */
    reset_all();
    idle(2, true);
    step(ASR, REL, true);                           /* frozen in                */
    step(ASR, REL, false);                          /* the master gave up       */
    CHECK(out.breq_n, "withdrawn: BREQ released");
    CHECK(!pin_blocked, "withdrawn: chain opened before the grant arrives");
    step(ASR, ASR, false);
    CHECK(out.ingrant_n, "withdrawn: the grant is not ours");
    CHECK(!pin_blocked, "withdrawn: and it passes on");
    step(REL, REL, false);

    /* ---- 8. shown, but the master will not run a cycle ---- */
    reset_all();
    idle(2, true);
    step(ASR, REL, true);
    step(ASR, ASR, true);
    CHECK(!out.ingrant_n, "declined: grant shown");
    nd_bus_grant_gate_declined(&g, &out);
    apply_pin(ASR);
    check_safety("safety: after a declined grant");
    CHECK(out.ingrant_n, "declined: grant taken away from the master");
    CHECK(!pin_blocked, "declined: chain opened, the grant goes on");
    step(REL, REL, false);

    /* ================= PART 2: the real master behind the gate =========== */
    {
        nd_bus_master_cfg cfg;
        int steps;

        cfg.timeout_ticks = 0u;        /* the BCU model never hangs */
        cfg.binput_hold   = false;
        cfg.early_rereq   = false;
        cfg.min_gap_ticks = 0u;

        /* ---- 9. a memory READ through the gate ---- */
        reset_all();
        bcu_reset();
        breq_pin = REL;
        nd_bus_master_init(&master, &cfg);

        steps = run_word(false, 0u);
        CHECK(steps > 0, "read: the word completed");
        CHECK(!master_out.dma_err, "read: no error");
        CHECK_EQ(master_out.dma_rdata, MEM_WORD, "read: data from memory");
        CHECK_EQ(bcu.addr_seen, MEM_ADDR, "read: memory saw our address");
        CHECK(!bcu.grant_was_passed, "read: our grant never reached the next slot");
        loki_step(false, false, 0u);
        loki_step(false, false, 0u);
        CHECK(!pin_blocked, "read: chain passes again after the word");
        CHECK(breq_pin, "read: BREQ released after the word");

        /* ---- 10. a memory WRITE through the gate ---- */
        steps = run_word(true, 0x1234u);
        CHECK(steps > 0, "write: the word completed");
        CHECK(bcu.saw_write, "write: memory saw the write direction");
        CHECK_EQ(bcu.data_written, 0x1234u, "write: memory got the data");
        CHECK(!bcu.grant_was_passed, "write: our grant never reached the next slot");
        loki_step(false, false, 0u);
        loki_step(false, false, 0u);

        /* ---- 11. a card behind LOKI is already being served ---- *
         * Its round starts first: BMEM falls before our BREQ is on the bus.
         * LOKI must pass that grant on and get its own word in the next round. */
        reset_all();
        bcu_reset();
        breq_pin = REL;
        nd_bus_master_init(&master, &cfg);
        bcu.other_requests = true;

        steps = run_word(false, 0u);
        CHECK(steps > 0, "other first: our word still completed");
        CHECK(bcu.grant_was_passed, "other first: the first grant went on to the next slot");
        CHECK(!bcu.other_requests, "other first: the card behind us was served");
        CHECK_EQ(master_out.dma_rdata, MEM_WORD, "other first: our data is right");
    }

    TD_DONE();
}
