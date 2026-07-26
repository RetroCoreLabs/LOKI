/**************************************************************************
** HOST TEST - nd_bus_master.c: the ND-100 DMA request/grant + memory ref **
**                                                                       **
** Co-simulates the ported DMA master against a BCU + memory model built   **
** from the RTL testbench nd_dma_master_tb.v (ND-06.016.01 chapter V).     **
** Both step once per "sysclk", each reading the other's registered        **
** outputs from the previous edge - the standard way to co-sim two          **
** synchronous modules on a shared clock.                                  **
**                                                                       **
** Covered (single-master subset of the RTL tb): the bus-request phase      **
** (BREQ -> BMEM freeze -> grant), a single-word write + readback, a         **
** 64-word block via re-requests, grant under a longer arbitration delay,    **
** the local timeout on dead memory + recovery, and EARLY_REREQ (queue a     **
** second word while the first is in flight). The two-master chain-priority  **
** + freeze-hand-off cases stay in the RTL tb (they need the daisy chain).   **
**                                                                       **
** Also covered (grant-wait timeout + cancel, ND_DMA_MASTER.v:302-317 /     **
** :153-177): (8) the local timeout aborting a BREQ that never gets INGRANT, **
** releasing the WHOLE bus; (9) TIMEOUT_TICKS=0 disabling the guard so the   **
** master would hang without the BCU (the real bound); (10)+(11) the Pico    **
** "cancelling" a transfer by re-initialising the master (== the sys_rst_n / **
** BMCL reset path) while waiting for a grant AND mid-drive, each releasing   **
** the bus cleanly. There is NO dedicated cancel input - these are the only   **
** stop paths the RTL offers (timeout or reset).                            **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "td_test.h"
#include "nd_bus_master.h"

#define BD_RELEASED 0xFFFFFFu

/* ---- BCU + memory model (port of the tb's M_* FSM) ---------------------- */

typedef enum { M_IDLE, M_ARB, M_WAITA, M_WAITD, M_DRIVE, M_REPLY, M_REL } m_state_t;

typedef struct
{
    m_state_t state;
    bool      enable;        /* 0 = memory dead (timeout test)   */
    uint8_t   arb_delay;     /* cycles from BREQ to BMEM         */
    uint8_t   cnt;
    uint32_t  addr;
    bool      write;
    /* driven outputs (registers, active low) */
    bool      bmem_n;
    bool      grant_head_n;  /* BCU OUTGRANT -> master INGRANT   */
    uint32_t  mem_bd_n;
    bool      bdry_n;
    bool      binput_in_data;   /* was BINPUT still asserted in the data phase? */
    /* Driver-skew emulation for reads: when set, the memory RELEASES BD (drops
     * its drivers to all-ones) on the SAME edge it asserts BDRY - the data
     * window closes AT/before the visible BDRY, exactly like the zero-delay RTL
     * (BDRY25/50 + EBD release early) and a skewed real backplane. A master that
     * strobes BD at the BDRY edge would then read FFFFFF -> 0x0000. */
    bool      early_release;
    uint16_t  mem[65536];
} bcu_model;

/* One model step. Inputs are the shared bus wires (active low), sampled from
 * the master's registered outputs this cycle. */
static void model_step(bcu_model *M, bool breq_bus_n, bool bapr_bus_n,
                       bool binput_bus_n, bool bdap_bus_n, uint32_t bd_bus_n)
{
    switch (M->state)
    {
    case M_IDLE:
        if (!breq_bus_n && M->enable)
        {
            M->cnt   = M->arb_delay;
            M->state = M_ARB;
        }
        break;
    case M_ARB:
        if (M->cnt != 0) M->cnt--;
        else
        {
            M->bmem_n       = false;   /* freeze requests, enable memory */
            M->grant_head_n = false;   /* start the grant search */
            M->state        = M_WAITA;
        }
        break;
    case M_WAITA:
        if (!bapr_bus_n)               /* address cycle */
        {
            M->addr  = (~bd_bus_n) & 0xFFFFFFu;
            M->write = (!binput_bus_n);   /* BINPUT low = write */
            M->binput_in_data = false;    /* fresh per transaction */
            M->state = M_WAITD;
        }
        break;
    case M_WAITD:
        if (!bdap_bus_n)               /* data cycle */
        {
            /* Record whether BINPUT is STILL asserted now (data phase). A
             * BINPUT_HOLD=0 master released it with BAPR; a HOLD=1 master
             * holds it to the BDRY leading edge. */
            M->binput_in_data = (!binput_bus_n);
            if (M->write)
            {
                M->mem[M->addr & 0xFFFFu] = (uint16_t)((~bd_bus_n) & 0xFFFFu);
                M->bdry_n       = false;   /* accepted */
                M->grant_head_n = true;    /* BDRY leading edge kills the grant */
                M->state        = M_REPLY;
            }
            else
            {
                /* Read: start driving the data onto BD now. */
                M->mem_bd_n = (~(uint32_t)M->mem[M->addr & 0xFFFFu]) & 0xFFFFFFu;
                if (M->early_release)
                {
                    /* Skew case: hold the data one beat, then close the window
                     * (release BD) AT the same edge BDRY asserts - see M_DRIVE. */
                    M->cnt   = 1;
                    M->state = M_DRIVE;
                }
                else
                {
                    /* Benign case: memory holds data through BDRY (real
                     * backplane) - BD is still driven when the master sees BDRY. */
                    M->bdry_n       = false;
                    M->grant_head_n = true;
                    M->state        = M_REPLY;
                }
            }
        }
        break;
    case M_DRIVE:                      /* read-only: drive data, then skew-release */
        if (M->cnt != 0)
        {
            M->cnt--;                  /* data window open, BDRY still high */
        }
        else
        {
            M->mem_bd_n     = BD_RELEASED; /* drivers off... */
            M->bdry_n       = false;       /* ...on the SAME edge BDRY asserts */
            M->grant_head_n = true;
            M->state        = M_REPLY;
        }
        break;
    case M_REPLY:
        if (bdap_bus_n)                /* master released BDAP */
        {
            M->bdry_n   = true;        /* trailing edge releases the bus */
            M->mem_bd_n = BD_RELEASED;
            M->bmem_n   = true;
            M->state    = M_REL;
        }
        break;
    case M_REL:
        M->state = M_IDLE;
        break;
    }
}

static void model_init(bcu_model *M)
{
    int i;
    M->state = M_IDLE;
    M->enable = true;
    M->arb_delay = 2;
    M->cnt = 0;
    M->addr = 0;
    M->write = false;
    M->bmem_n = true;
    M->grant_head_n = true;
    M->mem_bd_n = BD_RELEASED;
    M->bdry_n = true;
    M->binput_in_data = false;
    M->early_release = false;
    for (i = 0; i < 65536; i++)
        M->mem[i] = 0xDEAD;
}

/* ---- co-sim harness ----------------------------------------------------- */

typedef struct
{
    nd_bus_master A;
    bcu_model     M;
    /* pending client stimulus for the next clock */
    bool     req, wr;
    uint32_t addr;
    uint16_t wdata;
    /* last observed client outputs */
    nd_bus_master_out out;
} harness;

/* One shared clock: build the wired bus from pre-step registered outputs, then
 * step both modules (each sees the other's previous-edge outputs). */
static void clk(harness *H)
{
    nd_bus_master_out ao;
    nd_bus_master_in  ain;
    uint32_t bd_bus_n;

    nd_bus_master_get_out(&H->A, &ao);   /* master's registered outputs */

    /* Wired-AND (active-low) bus. Single master: breq/bapr/binput/bdap are just
     * the master's; BD is master AND memory. */
    bd_bus_n = ao.bd_out_n & H->M.mem_bd_n;

    ain.dma_req   = H->req;
    ain.dma_wr    = H->wr;
    ain.dma_addr  = H->addr;
    ain.dma_wdata = H->wdata;
    ain.ingrant_n = H->M.grant_head_n;
    ain.bmem_n    = H->M.bmem_n;
    ain.bd_in_n   = bd_bus_n;
    ain.bdry_n    = H->M.bdry_n;

    nd_bus_master_step(&H->A, &ain);
    model_step(&H->M, ao.breq_n, ao.bapr_n, ao.binput_n, ao.bdap_n, bd_bus_n);

    nd_bus_master_get_out(&H->A, &H->out);   /* refresh observed client outputs */
}

/* One word through the master (tb a_xfer): pulse req, clock until ack. */
static bool xfer(harness *H, bool wr, uint32_t addr, uint16_t wdata,
                 uint16_t *rdata, bool *err)
{
    int guard;

    H->req = true; H->wr = wr; H->addr = addr; H->wdata = wdata;
    clk(H);
    H->req = false;
    for (guard = 0; !H->out.dma_ack && guard < 500; guard++)
        clk(H);
    if (rdata) *rdata = H->out.dma_rdata;
    if (err)   *err   = H->out.dma_err;
    return H->out.dma_ack;
}

/* Complete one word (arming the recovery gap), then - with the BCU disabled so
 * ONLY the gap governs it - count the steps until the master re-asserts BREQ for
 * the next word. Returns the step count, or -1 if it never asserts. */
static int measure_next_breq(harness *H, uint8_t gap)
{
    nd_bus_master_cfg c;
    nd_bus_master_out o;
    int s;

    c.timeout_ticks = 4096u;      /* long, so it can't fire during the count */
    c.binput_hold   = false;
    c.early_rereq   = false;
    c.min_gap_ticks = gap;
    nd_bus_master_init(&H->A, &c);
    model_init(&H->M);

    xfer(H, true, 013000u, 0x1111, NULL, NULL);    /* completes -> gap_cnt = gap */
    H->M.enable = false;                            /* no further grants */

    H->req = true; H->wr = true; H->addr = 013001u; H->wdata = 0x2222;
    clk(H);
    H->req = false;
    for (s = 0; s < 80; s++)
    {
        nd_bus_master_get_out(&H->A, &o);
        if (!o.breq_n) return s;                     /* BREQ asserted */
        clk(H);
    }
    return -1;
}

/* ---- tests -------------------------------------------------------------- */

int main(void)
{
    static harness H;   /* static: 128 KB memory[] off the stack */
    nd_bus_master_cfg cfg;
    uint16_t rd;
    bool err, ok;
    int i, guard;

    /* Master A config from the tb: TIMEOUT 200, HOLD 0, EARLY_REREQ 1. */
    cfg.timeout_ticks = 200;
    cfg.binput_hold   = false;
    cfg.early_rereq   = true;
    cfg.min_gap_ticks = 32;

    memset(&H, 0, sizeof H);
    nd_bus_master_init(&H.A, &cfg);
    model_init(&H.M);

    /* 1: single-word WRITE then READ back (proves request/grant + both phases
     *    + BD inversion end to end). */
    ok = xfer(&H, true, 001234u, 0123456u, NULL, &err);
    CHECK(ok, "write completed (ack)");
    CHECK(!err, "write no error");
    CHECK_EQ(H.M.mem[01234u], 0123456u, "memory word written");
    CHECK(!H.M.binput_in_data, "HOLD=0: BINPUT released before the data phase");

    ok = xfer(&H, false, 001234u, 0, &rd, &err);
    CHECK(ok, "read completed (ack)");
    CHECK(!err, "read no error");
    CHECK_EQ(rd, 0123456u, "readback value correct");

    /* 2: 64-word block via re-requests (the device word-counter role). */
    for (i = 0; i < 64; i++)
        xfer(&H, true, 02000u + (uint32_t)i, (uint16_t)(0xA000 + i), NULL, NULL);
    for (i = 0; i < 64; i++)
    {
        xfer(&H, false, 02000u + (uint32_t)i, 0, &rd, NULL);
        CHECK_EQ(rd, (uint16_t)(0xA000 + i), "block readback correct");
    }

    /* 3: grant under a longer arbitration delay (bus busy). */
    H.M.arb_delay = 9;
    ok = xfer(&H, true, 04000u, 0x5A5A, NULL, NULL);
    CHECK(ok, "delayed-grant write completed");
    CHECK_EQ(H.M.mem[04000u], 0x5A5A, "delayed-grant write landed");
    H.M.arb_delay = 2;

    /* 4: dead memory -> local timeout error, BREQ released. */
    H.M.enable = false;
    ok = xfer(&H, false, 05000u, 0, &rd, &err);
    CHECK(ok, "timeout produced an ack");
    CHECK(err, "timeout flagged as error");
    CHECK(H.out.breq_n, "BREQ released after timeout");
    H.M.enable = true;

    /* 5: recovery after timeout - a normal transfer works again. */
    ok = xfer(&H, true, 06000u, 0xC0DE, NULL, &err);
    CHECK(ok, "post-timeout transfer completed");
    CHECK(!err, "post-timeout transfer no error");
    CHECK_EQ(H.M.mem[06000u], 0xC0DE, "post-timeout write landed");

    /* 6: EARLY_REREQ - queue word 2 while word 1 is still in flight; both land.
     *    Mirrors the tb: assert req for word 1, then (still busy) change the
     *    address/data and keep req high one more cycle to buffer word 2. */
    H.req = true; H.wr = true; H.addr = 010000u; H.wdata = 0x1A1A;
    clk(&H);
    H.addr = 010001u; H.wdata = 0x2B2B;   /* word 1 in flight: queue word 2 */
    clk(&H);
    H.req = false;
    for (i = 0, guard = 0; i < 2 && guard < 1000; guard++)
    {
        clk(&H);
        if (H.out.dma_ack) i++;
    }
    CHECK_EQ(i, 2, "early re-request produced two acks");
    CHECK_EQ(H.M.mem[010000u], 0x1A1A, "early re-request word 1 landed");
    CHECK_EQ(H.M.mem[010001u], 0x2B2B, "early re-request word 2 landed");

    /* 7: BINPUT_HOLD=1 variant (was untested). Re-init the same harness with the
     *    hold config; a write must still land AND BINPUT must remain asserted
     *    through the data phase - the differential against test 1's HOLD=0. */
    cfg.binput_hold = true;
    cfg.early_rereq = false;
    nd_bus_master_init(&H.A, &cfg);
    model_init(&H.M);
    ok = xfer(&H, true, 011000u, 0x9C9C, NULL, &err);
    CHECK(ok, "HOLD=1 write completed");
    CHECK(!err, "HOLD=1 write no error");
    CHECK_EQ(H.M.mem[011000u], 0x9C9C, "HOLD=1 write landed");
    CHECK(H.M.binput_in_data, "HOLD=1: BINPUT held through the data phase");
    /* readback still correct with the hold variant */
    xfer(&H, false, 011000u, 0, &rd, NULL);
    CHECK_EQ(rd, 0x9C9C, "HOLD=1 readback correct");

    /* ===================================================================== *
     * Grant-wait timeout + cancel (the analysis questions). These exercise
     * ND_DMA_MASTER.v:302-317 (local hang guard) and :153-177 (reset path).
     * ===================================================================== */

    /* 8: BREQ waits on a grant that NEVER comes -> the local timeout aborts it,
     *    it does not hang forever. Dead memory = INGRANT never arrives. We also
     *    assert the WHOLE bus is released on the abort, not just BREQ. */
    cfg.timeout_ticks = 200;
    cfg.binput_hold   = false;
    cfg.early_rereq   = false;
    cfg.min_gap_ticks = 32;
    nd_bus_master_init(&H.A, &cfg);
    model_init(&H.M);
    H.M.enable = false;                       /* BCU never grants the token */

    H.req = true; H.wr = false; H.addr = 07000u; H.wdata = 0;
    clk(&H);
    H.req = false;
    for (i = 0; i < 5; i++) clk(&H);          /* a few clocks into the wait */
    CHECK(H.out.dma_busy, "grant-wait: still busy while waiting for INGRANT");
    CHECK(!H.out.breq_n,  "grant-wait: BREQ asserted while waiting");
    CHECK(!H.out.dma_ack, "grant-wait: no ack yet (not timed out)");

    for (guard = 0; !H.out.dma_ack && guard < 400; guard++) clk(&H);
    CHECK(H.out.dma_ack, "grant-wait: local timeout produced an ack");
    CHECK(H.out.dma_err, "grant-wait: timeout flagged as error");
    CHECK(!H.out.dma_busy, "grant-wait: back to IDLE after timeout");
    CHECK(H.out.breq_n && H.out.bapr_n && H.out.bdap_n && H.out.binput_n,
          "grant-wait: all bus control lines released after timeout");
    CHECK_EQ(H.out.bd_out_n, BD_RELEASED, "grant-wait: BD released after timeout");
    H.M.enable = true;

    /* 9: TIMEOUT_TICKS=0 DISABLES the local guard. With dead memory the master
     *    then never self-recovers (in reality the BCU's memory-timeout is the
     *    real bound) - proves the safety net is opt-out and why the BCU guard
     *    matters. */
    cfg.timeout_ticks = 0;
    nd_bus_master_init(&H.A, &cfg);
    model_init(&H.M);
    H.M.enable = false;
    H.req = true; H.wr = false; H.addr = 07100u; H.wdata = 0;
    clk(&H);
    H.req = false;
    for (guard = 0; guard < 1000; guard++) clk(&H);
    CHECK(!H.out.dma_ack, "timeout=0: no self-recovery (would hang without the BCU)");
    CHECK(H.out.dma_busy, "timeout=0: still stuck busy waiting for a grant");
    CHECK(!H.out.breq_n,  "timeout=0: still asserting BREQ");
    H.M.enable = true;

    /* 10: CANCEL by re-initialising the master (== the sys_rst_n / BMCL reset
     *     path - the only way the Pico can drop an in-flight transfer, there is
     *     no cancel input). While waiting for a grant: must go IDLE and RELEASE
     *     the bus. */
    cfg.timeout_ticks = 200;
    nd_bus_master_init(&H.A, &cfg);
    model_init(&H.M);
    H.M.enable = false;                       /* stuck waiting for a grant */
    H.req = true; H.wr = true; H.addr = 07200u; H.wdata = 0xBEEF;
    clk(&H);
    H.req = false;
    for (i = 0; i < 4; i++) clk(&H);
    CHECK(H.out.dma_busy, "cancel-in-req: busy before cancel");

    nd_bus_master_init(&H.A, &cfg);           /* <-- the cancel (reset) */
    nd_bus_master_get_out(&H.A, &H.out);
    CHECK(!H.out.dma_busy, "cancel-in-req: IDLE after re-init");
    CHECK(H.out.breq_n && H.out.bapr_n && H.out.bdap_n && H.out.binput_n,
          "cancel-in-req: control lines released after cancel");
    CHECK_EQ(H.out.bd_out_n, BD_RELEASED, "cancel-in-req: BD released after cancel");
    H.M.enable = true;

    /* 11: CANCEL mid-grant, while the master is ACTIVELY DRIVING the bus (the
     *     riskier abort point). Re-init must still release BD + strobes cleanly. */
    nd_bus_master_init(&H.A, &cfg);
    model_init(&H.M);                         /* live memory (enable=true) */
    H.req = true; H.wr = true; H.addr = 07300u; H.wdata = 0xF00D;
    clk(&H);
    H.req = false;
    for (guard = 0; guard < 50; guard++)      /* advance to a driving phase */
    {
        if (!H.out.bapr_n || !H.out.bdap_n) break;
        clk(&H);
    }
    CHECK(!H.out.bapr_n || !H.out.bdap_n, "cancel-mid-grant: reached a bus-driving phase");

    nd_bus_master_init(&H.A, &cfg);           /* cancel while driving */
    nd_bus_master_get_out(&H.A, &H.out);
    CHECK(!H.out.dma_busy, "cancel-mid-grant: IDLE after re-init");
    CHECK(H.out.breq_n && H.out.bapr_n && H.out.bdap_n && H.out.binput_n,
          "cancel-mid-grant: all control lines released");
    CHECK_EQ(H.out.bd_out_n, BD_RELEASED, "cancel-mid-grant: BD released");

    /* ===================================================================== *
     * Recovery gap: a real-TIME interval (~1.4 us), NOT a tick count. The
     * firmware layer converts it for its step rate; here we test both the
     * conversion helper and the FSM mechanism it feeds. See BUS-SCENARIOS.md 8.
     * ===================================================================== */

    /* 12: ND_DMA_MIN_GAP_TICKS = ceil(1.4 us * step_rate), clamped to uint8_t.
     *     The point: the tick count is derived from the TIME, per timebase -
     *     never a copied constant. */
    CHECK_EQ(nd_dma_min_gap_ticks(1000000u),   2u,   "1.4us @ 1 MHz step -> 2 ticks (ceil)");
    CHECK_EQ(nd_dma_min_gap_ticks(125000u),    1u,   "1.4us @ 125 kHz (8us) step -> 1 tick");
    CHECK_EQ(nd_dma_min_gap_ticks(10000000u),  14u,  "1.4us @ 10 MHz step -> 14 ticks");
    CHECK_EQ(nd_dma_min_gap_ticks(200000000u), 255u, "1.4us @ 200 MHz clamps to uint8_t max");

    /* 13: the gap DEFERS the next word's BREQ by ~min_gap_ticks steps (the
     *     mechanism the converted interval feeds). gap 0 re-asserts promptly;
     *     a larger gap holds BREQ released longer. */
    CHECK(measure_next_breq(&H, 0u)  <= 2,  "gap=0: next BREQ asserts promptly");
    CHECK(measure_next_breq(&H, 20u) >= 15, "gap=20: next BREQ deferred by ~the gap");

    /* ===================================================================== *
     * Read-capture under driver skew (ND_DMA_MASTER.v ST_DATA capture). The
     * memory drops its BD drivers to all-ones (releases) on the SAME edge it
     * asserts BDRY - the data window closes AT/before the visible BDRY, as the
     * zero-delay RTL and a skewed backplane both do. The master MUST return the
     * LAST DRIVEN value it latched during the data window, NOT a fresh strobe of
     * the released bus (FFFFFF -> 0x0000). This is the "reads come back 0"
     * capture-timing bug. See nd_bus_master.c ND_BUS_MASTER_DATA + the FYI in
     * BUS-SCENARIOS.md sec 6. Existing read tests can't catch this: their memory
     * HOLDS data through BDRY, so capture and a naive edge-strobe agree.
     * ===================================================================== */

    /* 14: the skew case - only the last-driven capture survives it. */
    cfg.timeout_ticks = 200; cfg.binput_hold = false;
    cfg.early_rereq   = false; cfg.min_gap_ticks = 32;
    nd_bus_master_init(&H.A, &cfg);
    model_init(&H.M);
    H.M.mem[0x0555]   = 0x1234;
    H.M.early_release = true;              /* drop drivers AS BDRY asserts */
    ok = xfer(&H, false, 0x0555, 0, &rd, &err);
    CHECK(ok,  "skew-read: completed (ack)");
    CHECK(!err, "skew-read: no error");
    CHECK_EQ(rd, 0x1234, "skew-read: returned last-driven value, not the released bus (0)");

    /* 14b: baseline - the SAME address/value WITHOUT skew still reads correctly,
     *      so 14 is exercising the capture path, not masking a broken read. */
    model_init(&H.M);                       /* early_release back to false */
    H.M.mem[0x0555] = 0x1234;
    ok = xfer(&H, false, 0x0555, 0, &rd, NULL);
    CHECK_EQ(rd, 0x1234, "no-skew read still correct (baseline)");

    /* ===================================================================== *
     * Grant handshake + daisy chain (ND_DMA_MASTER.v grant gate + OUTGRANT).
     * These drive the RAW FSM directly so INGRANT/BMEM can be controlled
     * edge-by-edge, independent of the BCU co-sim model.
     * ===================================================================== */

    /* 15: GRANT ORDERING - the master must NOT advance past the request phase
     *     until it is actually granted: BMEM active AND the INGRANT token here
     *     AND its request frozen. Proves we never drive an address/strobe before
     *     the grant, and that once granted we CONSUME the token (OUTGRANT stays
     *     released) rather than passing it on while we hold the bus. */
    {
        nd_bus_master     gm;
        nd_bus_master_in  gin;
        nd_bus_master_out go;
        nd_bus_master_cfg gc;
        int s;

        gc.timeout_ticks = 4096u; gc.binput_hold = false;
        gc.early_rereq = false;   gc.min_gap_ticks = 0u;
        nd_bus_master_init(&gm, &gc);

        gin.dma_req = false; gin.dma_wr = true; gin.dma_addr = 010000u; gin.dma_wdata = 0x55;
        gin.ingrant_n = true; gin.bmem_n = true; gin.bd_in_n = BD_RELEASED; gin.bdry_n = true;

        gin.dma_req = true;  nd_bus_master_step(&gm, &gin);   /* IDLE -> REQ */
        gin.dma_req = false;

        /* no grant yet (no BMEM, no INGRANT): assert BREQ, drive nothing */
        for (s = 0; s < 3; s++)
        {
            nd_bus_master_step(&gm, &gin);
            nd_bus_master_get_out(&gm, &go);
            CHECK(!go.breq_n,  "grant-order: BREQ asserted to request the bus");
            CHECK(go.bapr_n,   "grant-order: NO address strobe before the grant");
            CHECK_EQ(go.bd_out_n, BD_RELEASED, "grant-order: BD not driven before grant");
            CHECK(go.dma_busy, "grant-order: still busy, waiting for the grant");
        }

        /* BMEM leading edge but token NOT here yet: freeze, still must not advance */
        gin.bmem_n = false;                        /* ingrant_n still released */
        nd_bus_master_step(&gm, &gin);
        nd_bus_master_get_out(&gm, &go);
        CHECK(go.bapr_n, "grant-order: BMEM alone (no INGRANT) does NOT grant us");

        /* token arrives: only NOW does the address phase begin */
        gin.ingrant_n = false;                     /* bmem_n stays low */
        nd_bus_master_step(&gm, &gin);
        nd_bus_master_get_out(&gm, &go);
        CHECK(!go.bapr_n,   "grant-order: address strobe only after BMEM+INGRANT+frozen");
        CHECK(go.breq_n,    "grant-order: BREQ dropped once granted");
        CHECK(go.outgrant_n,"grant-order: granted master CONSUMES the token (OUTGRANT not forwarded)");
    }

    /* 16: DAISY PASS-THROUGH - an INGRANT token arriving while we did NOT request
     *     the bus (never asserted BREQ) MUST be forwarded to OUTGRANT (the next
     *     controller slot down the chain), and we must take no bus cycle. This is
     *     the anti-starvation property of the grant daisy - the case the co-sim
     *     single-master model never exercised. */
    {
        nd_bus_master     gm;
        nd_bus_master_in  gin;
        nd_bus_master_out go;
        nd_bus_master_cfg gc;

        gc.timeout_ticks = 4096u; gc.binput_hold = false;
        gc.early_rereq = false;   gc.min_gap_ticks = 0u;
        nd_bus_master_init(&gm, &gc);

        gin.dma_req = false; gin.dma_wr = false; gin.dma_addr = 0; gin.dma_wdata = 0;
        gin.ingrant_n = true; gin.bmem_n = true; gin.bd_in_n = BD_RELEASED; gin.bdry_n = true;

        /* idle, no token: nothing to forward */
        nd_bus_master_step(&gm, &gin);
        nd_bus_master_get_out(&gm, &go);
        CHECK(go.outgrant_n, "daisy: idle + no INGRANT -> OUTGRANT released");
        CHECK(!go.dma_busy,  "daisy: idle, not busy");

        /* token arrives although we never requested it */
        gin.ingrant_n = false;
        nd_bus_master_step(&gm, &gin);
        nd_bus_master_get_out(&gm, &go);
        CHECK(!go.outgrant_n, "daisy: unrequested INGRANT is FORWARDED to OUTGRANT (next slot)");
        CHECK(go.breq_n,      "daisy: we never asserted BREQ");
        CHECK(!go.dma_busy,   "daisy: we do NOT seize the bus");
        CHECK(go.bapr_n && go.bdap_n, "daisy: we drive no bus cycle");
        CHECK_EQ(go.bd_out_n, BD_RELEASED, "daisy: BD stays released");

        /* token releases -> we stop forwarding */
        gin.ingrant_n = true;
        nd_bus_master_step(&gm, &gin);
        nd_bus_master_get_out(&gm, &go);
        CHECK(go.outgrant_n, "daisy: OUTGRANT released when INGRANT releases");
    }

    TD_DONE();
}
