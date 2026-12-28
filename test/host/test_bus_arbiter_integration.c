/**************************************************************************
** HOST TEST - arbiter composed with the REAL slave and REAL master        **
**                                                                        **
** test_bus_arbiter.c validates the arbiter against SYNTHETIC client        **
** signals. This test proves the composition: it derives the arbiter's      **
** inputs from the actual nd_bus_slave / nd_bus_master state (the same       **
** derivation the core-1 loop will use - increment 2 of                     **
** docs/PIO-BUS-ENGINE.md (was PIO-BUS-ARBITER.md)) and checks the       **
** safety invariant across                                               **
** a real IOX read with a DMA pending, a real granted DMA word, and a slave **
** cycle intruding mid-DMA.                                                 **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "td_test.h"
#include "nd_bus_arbiter.h"
#include "nd_bus_slave.h"
#include "nd_bus_master.h"

#define INV(x)  ((~(uint32_t)(x)) & 0xFFFFFFu)
#define RELEASED 0xFFFFFFu

/* ---- the derivation the firmware loop will reuse ----------------------- *
 * Map the real slave / master state to the arbiter's client-intent fields.  */
static void arb_from_slave(const nd_bus_slave *s, const nd_bus_slave_out *o,
                           nd_arb_in *in)
{
    in->slave_drive_bd   = (o->bd_in_n != RELEASED);
    in->slave_drive_ctrl = (!o->binput_n) || (!o->bdap_n) || (!o->bdry_n);
    in->slave_active     = (s->phase != ND_BUS_SLAVE_IDLE) || (s->idcode > 0) ||
                           in->slave_drive_bd || in->slave_drive_ctrl;
}
static void arb_from_master(const nd_bus_master *m, const nd_bus_master_out *o,
                            bool want_bus, nd_arb_in *in)
{
    in->master_active     = (m->state != ND_BUS_MASTER_IDLE);
    in->master_drive_bd   = (o->bd_out_n != RELEASED);
    in->master_drive_ctrl = (!o->bapr_n) || (!o->bdap_n);
    in->master_want_bus   = want_bus || in->master_active;
}

/* ---- a tiny slave-side device ----------------------------------------- */
static bool     dv_claims(void *c, uint32_t a){ (void)c; return a==0x40u||a==0x41u; }
static uint16_t dv_read  (void *c, uint32_t a){ (void)c; (void)a; return 0x1234u; }
static void     dv_write (void *c, uint32_t a, uint16_t d){ (void)c;(void)a;(void)d; }
static uint16_t dv_ident (void *c, uint16_t l){ (void)c; (void)l; return 0; }
static const nd_bus_slave_dev g_dev = { dv_claims, dv_read, dv_write, dv_ident, NULL, NULL, NULL };

int main(void)
{
    nd_bus_arbiter arb;
    nd_bus_slave   slv;
    nd_bus_slave_in  sin;
    nd_bus_slave_out sout;
    nd_arb_in  ain;
    nd_arb_out aout;
    int  i;
    bool saw_slave_bd = false;

    nd_bus_arbiter_init(&arb);
    nd_bus_slave_init(&slv, &g_dev);
    memset(&sin, 0, sizeof sin);
    sin.bapr_n = sin.bmem_n = sin.bioxe_n = sin.binack_n = sin.outident_n = true;
    sin.bd_out_n = RELEASED;

    /* ============ PART 0: bus traffic that is NOT ours ==================== *
     * Memory cycles, an IOX for another card and an IDENT all strobe BAPR,
     * and none of them ends with a BIOXE addressed to us. After each one the
     * slave must be idle again, so that a waiting DMA request gets the bus.
     * (The slave used to stay "busy" from any BAPR until a BIOXE went high:
     * after the first memory cycle the master was locked out for good.) */
    {
        /* {bapr,bmem,bioxe,outident,bd} per bus step */
        static const struct { int ba, bm, bi, id; uint32_t bd; const char *what; } seq[] = {
            { 0, 0, 1, 1, INV(0x123456), "memory cycle" },
            { 1, 0, 1, 1, RELEASED,      "memory cycle" },
            { 1, 1, 1, 1, RELEASED,      "memory cycle" },
            { 0, 0, 1, 1, INV(0x40),     "memory cycle on our IOX address bits" },
            { 1, 0, 1, 1, RELEASED,      "memory cycle on our IOX address bits" },
            { 1, 1, 1, 1, RELEASED,      "memory cycle on our IOX address bits" },
            { 0, 1, 1, 1, INV(0x200),    "IOX for another card" },
            { 1, 1, 1, 1, RELEASED,      "IOX for another card" },
            { 1, 1, 0, 1, RELEASED,      "IOX for another card" },
            { 1, 1, 1, 1, RELEASED,      "IOX for another card" },
            { 0, 1, 1, 1, INV(0011),     "IDENT" },
            { 1, 1, 1, 1, RELEASED,      "IDENT" },
            { 1, 1, 1, 0, RELEASED,      "IDENT" },
            { 1, 1, 1, 1, RELEASED,      "IDENT" },
        };
        for (i = 0; i < (int)(sizeof seq / sizeof seq[0]); i++)
        {
            sin.bapr_n     = seq[i].ba;
            sin.bmem_n     = seq[i].bm;
            sin.bioxe_n    = seq[i].bi;
            sin.binack_n   = true;
            sin.outident_n = seq[i].id;
            sin.bd_out_n   = seq[i].bd;
            nd_bus_slave_step(&slv, &sin, &sout);

            memset(&ain, 0, sizeof ain);
            arb_from_slave(&slv, &sout, &ain);
            CHECK(!ain.slave_active, seq[i].what);
            nd_bus_arbiter_step(&arb, &ain, &aout);
            CHECK(aout.owner == ND_ARB_NONE, "not ours: nobody owns the bus");
        }

        /* A DMA request now gets the bus at once. */
        memset(&ain, 0, sizeof ain);
        arb_from_slave(&slv, &sout, &ain);
        ain.master_want_bus = true;
        nd_bus_arbiter_step(&arb, &ain, &aout);
        CHECK(aout.owner == ND_ARB_MASTER && aout.master_go,
              "not ours: the DMA master is not locked out by foreign bus traffic");

        /* back to idle for the parts below */
        memset(&ain, 0, sizeof ain);
        nd_bus_arbiter_step(&arb, &ain, &aout);
        CHECK(aout.owner == ND_ARB_NONE, "not ours: arbiter idle again");
        sin.bmem_n = true;
    }

    /* ============ PART 1: real IOX read, DMA pending the whole time ====== *
     * The scripted CPU-side read sequence (mirrors bus_master_sim.h, one step
     * at a time). A DMA request is asserted throughout; the arbiter must keep
     * the master OFF for the entire slave cycle, then hand over once idle. */
    {
        /* {bapr,bioxe,binack,outident,bd} for each bus step of an IOX read. */
        static const struct { int ba, bi, bk, id; uint32_t bd; } seq[] = {
            { 0, 1, 1, 1, INV(0x40) },   /* BAPR asserted, addr on BD */
            { 0, 1, 1, 1, INV(0x40) },   /* hold */
            { 1, 1, 1, 1, RELEASED  },   /* BAPR released */
            { 1, 0, 1, 1, RELEASED  },   /* BIOXE asserted -> BINPUT */
            { 1, 0, 0, 1, RELEASED  },   /* BINACK asserted -> drive data */
            { 1, 1, 1, 1, RELEASED  },   /* BIOXE released -> release */
            { 1, 1, 1, 1, RELEASED  },   /* settle */
        };
        for (i = 0; i < (int)(sizeof seq / sizeof seq[0]); i++)
        {
            sin.bapr_n     = seq[i].ba;
            sin.bioxe_n    = seq[i].bi;
            sin.binack_n   = seq[i].bk;
            sin.outident_n = seq[i].id;
            sin.bd_out_n   = seq[i].bd;
            nd_bus_slave_step(&slv, &sin, &sout);

            memset(&ain, 0, sizeof ain);
            arb_from_slave(&slv, &sout, &ain);
            ain.master_want_bus = true;            /* DMA waiting the whole time */
            nd_bus_arbiter_step(&arb, &ain, &aout);

            CHECK(nd_bus_arbiter_invariant_ok(&aout), "int/read: invariant holds");
            /* While the slave cycle is genuinely in flight the master is locked
             * out entirely - owner==SLAVE proves it never seized the bus. (The
             * trailing settle steps, slave already idle, legitimately hand over
             * to the waiting DMA - that is the handoff checked just below.) */
            if (ain.slave_active)
            {
                CHECK(!aout.master_go, "int/read: DMA held OFF for the whole slave cycle");
                CHECK(aout.owner == ND_ARB_SLAVE, "int/read: slave owns while active");
            }
            if (aout.bd_oe_enable && aout.owner == ND_ARB_SLAVE)
                saw_slave_bd = true;
        }
        CHECK(saw_slave_bd, "int/read: slave actually drove BD to return the data");

        /* Slave now idle, DMA still pending: arbiter hands the bus over. */
        memset(&ain, 0, sizeof ain);
        ain.master_want_bus = true;
        nd_bus_arbiter_step(&arb, &ain, &aout);    /* idle recovery gap */
        nd_bus_arbiter_step(&arb, &ain, &aout);    /* now arms the master */
        CHECK(aout.owner == ND_ARB_MASTER, "int/read: master proceeds after the IOX");
        CHECK(aout.master_go, "int/read: master permitted once slave released");
    }

    /* ============ PART 2: a real granted DMA write, gated by the arbiter == *
     * Minimal BCU: grant is available, one BMEM leading edge freezes the
     * request, memory answers BDRY when the master presents BDAP. We check the
     * arbiter tracks MASTER ownership and only enables BD in the drive phases,
     * and (once) intrude a slave cycle to prove it is refused + flagged. */
    {
        nd_bus_master mst;
        nd_bus_master_in  min;
        nd_bus_master_out mout;         /* state AFTER the step */
        nd_bus_master_out mpre;         /* state BEFORE the step (for the BCU) */
        bool have_work     = true;
        bool saw_master_bd = false;
        bool did_intrude   = false;
        bool intrude_ok    = false;
        bool bmem_asserted = false;     /* the BCU has struck the memory strobe */

        nd_bus_master_init(&mst, NULL);            /* RTL defaults */

        for (i = 0; i < 400 && have_work; i++)
        {
            nd_bus_master_get_out(&mst, &mpre);    /* what the master shows now */

            memset(&min, 0, sizeof min);
            min.dma_req   = (i == 0);              /* pulse the request once */
            min.dma_wr    = true;
            min.dma_addr  = 0x0100u;
            min.dma_wdata = 0xBEEFu;
            min.ingrant_n = false;                 /* grant token available */
            min.bd_in_n   = RELEASED;

            /* BCU grant: the master only freezes its request on the BMEM leading
             * edge WHILE BREQ is already asserted. So hold BMEM released until we
             * see BREQ, then strike the edge and hold it for the memory cycle. */
            if (!mpre.breq_n)
                bmem_asserted = true;
            min.bmem_n = bmem_asserted ? false : true;

            /* memory asserts data-ready while the master presents data (BDAP). */
            min.bdry_n = mpre.bdap_n ? true : false;

            nd_bus_master_step(&mst, &min);
            nd_bus_master_get_out(&mst, &mout);

            memset(&ain, 0, sizeof ain);
            arb_from_master(&mst, &mout, have_work, &ain);

            /* Intrude ONE slave cycle the first time we truly own the bus as
             * master and are driving BD - it must be refused and flagged. */
            if (!did_intrude && ain.master_active && ain.master_drive_bd)
            {
                ain.bapr_fall_at_us = true;        /* an IOX addressed at us */
                ain.slave_active    = true;
                ain.slave_drive_bd  = true;        /* a rogue slave drive */
                did_intrude = true;
            }

            nd_bus_arbiter_step(&arb, &ain, &aout);

            CHECK(nd_bus_arbiter_invariant_ok(&aout), "int/dma: invariant holds");
            if (ain.master_active)
                CHECK(aout.owner == ND_ARB_MASTER, "int/dma: master owns while running");
            if (aout.bd_oe_enable)
            {
                CHECK(aout.owner == ND_ARB_MASTER, "int/dma: only master drives BD here");
                saw_master_bd = true;
            }
            if (did_intrude && !intrude_ok)
            {
                CHECK(aout.owner == ND_ARB_MASTER, "int/dma: master keeps bus vs intruding IOX");
                CHECK(aout.anomaly_missed_iox, "int/dma: the intruding IOX is flagged");
                CHECK(!(aout.owner == ND_ARB_SLAVE), "int/dma: slave never seizes mid-DMA");
                intrude_ok = true;
            }

            if (mout.dma_ack)
                have_work = false;
        }

        CHECK(!have_work, "int/dma: the real DMA word completed under the arbiter");
        CHECK(saw_master_bd, "int/dma: arbiter enabled BD for the master drive phases");
        CHECK(intrude_ok, "int/dma: the mid-DMA IOX intrusion was exercised");
    }

    TD_DONE();
}
