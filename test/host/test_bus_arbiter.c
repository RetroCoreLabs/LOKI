/**************************************************************************
** HOST TEST - nd_bus_arbiter.c: the anti-collision bus-ownership interlock **
**                                                                        **
** Drives the arbiter through every role the card plays - IOX read, IOX     **
** write, IDENT, DMA write, DMA read, interrupt, grant latency - and, most  **
** importantly, two ADVERSARIAL scenarios where a misbehaving client tries  **
** to drive the bus out of turn. The invariant checker runs after EVERY     **
** step, so a single collision anywhere fails the test.                     **
**                                                                        **
** This is the golden-model validation the PIO interlock will mirror:       **
** docs/PIO-BUS-ENGINE.md (was PIO-BUS-ARBITER.md).                                         **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>

#include "td_test.h"
#include "nd_bus_arbiter.h"

static nd_bus_arbiter g_arb;

/* Effective drives AFTER gating - what actually reaches the pins. */
static bool eff_slave_bd(const nd_arb_in *in, const nd_arb_out *o)
{
    return o->owner == ND_ARB_SLAVE && in->slave_drive_bd;
}
static bool eff_master_bd(const nd_arb_in *in, const nd_arb_out *o)
{
    return o->owner == ND_ARB_MASTER && in->master_drive_bd;
}

/* Step once and enforce the global safety property no matter the scenario:
 *  - the arbiter's own invariant holds, and
 *  - the slave and master can NEVER both reach the BD transceiver together. */
static nd_arb_out step(const nd_arb_in *in)
{
    nd_arb_out o;
    nd_bus_arbiter_step(&g_arb, in, &o);
    CHECK(nd_bus_arbiter_invariant_ok(&o), "arbiter invariant holds every step");
    CHECK(!(eff_slave_bd(in, &o) && eff_master_bd(in, &o)),
          "BD is never driven by slave and master at once");
    return o;
}

static nd_arb_in zero_in(void)
{
    nd_arb_in in;
    memset(&in, 0, sizeof in);
    return in;
}

/* =====================================================================
 * CONFORMANCE VECTORS (docs/PIO-BUS-ENGINE.md (was PIO-BUS-ARBITER.md) 5a).
 *
 * A scripted input sequence with FROZEN expected outputs. It is the
 * executable contract the future PIO SM_ARB port must reproduce bit-for-bit.
 * Two uses:
 *   - CTest run (no args): replay and CHECK every output field against the
 *     golden below - so any change to the ownership timeline fails here first.
 *   - `host_bus_arbiter --emit-vectors`: print the CSV to stdout (redirect to
 *     a file to regenerate the contract after an INTENDED behaviour change).
 *
 * The sequence walks every transition: a full slave (IOX) cycle incl. the BD
 * data window, a full master (DMA) cycle incl. the read-data phase (BD OFF)
 * and the late-IOX anomaly flag, the IDLE tie (slave wins), the one-idle-gap
 * hand-off to master, and an orthogonal interrupt.
 * ===================================================================== */
typedef struct
{
    const char *tag;
    /* inputs */
    bool sa, sbd, sctrl, mwant, mact, mbd, mctrl, bapr, intp;
    /* expected outputs: owner 0=NONE 1=SLAVE 2=MASTER */
    uint8_t owner;
    bool bd, ctrl, mgo, anom, intdrv;
} vec_row;

static const vec_row VEC[] = {
    /* tag              sa sbd sct  mw ma mbd mct bap ip | own bd ct mg an id */
    { "iox-begin",       1, 0, 0,   0, 0, 0, 0,  0,  0,    1, 0, 0, 0, 0, 0 },
    { "iox-binput",      1, 0, 1,   0, 0, 0, 0,  0,  0,    1, 0, 1, 0, 0, 0 },
    { "iox-data",        1, 1, 1,   0, 0, 0, 0,  0,  0,    1, 1, 1, 0, 0, 0 },
    { "iox-release",     0, 0, 0,   0, 0, 0, 0,  0,  0,    0, 0, 0, 0, 0, 0 },
    { "dma-request",     0, 0, 0,   1, 0, 0, 0,  0,  0,    2, 0, 0, 1, 0, 0 },
    { "dma-address",     0, 0, 0,   1, 1, 1, 1,  0,  0,    2, 1, 1, 1, 0, 0 },
    { "dma-readdata",    0, 0, 0,   1, 1, 0, 1,  0,  0,    2, 0, 1, 1, 0, 0 },
    { "dma-late-iox",    0, 0, 0,   1, 1, 1, 1,  1,  0,    2, 1, 1, 1, 1, 0 },
    { "dma-done",        0, 0, 0,   0, 0, 0, 0,  0,  0,    0, 0, 0, 0, 0, 0 },
    { "tie-slave-wins",  1, 0, 0,   1, 0, 0, 0,  0,  0,    1, 0, 0, 0, 0, 0 },
    { "tie-hold",        1, 0, 0,   1, 0, 0, 0,  0,  0,    1, 0, 0, 0, 0, 0 },
    { "idle-gap",        0, 0, 0,   1, 0, 0, 0,  0,  0,    0, 0, 0, 0, 0, 0 },
    { "master-after",    0, 0, 0,   1, 0, 0, 0,  0,  0,    2, 0, 0, 1, 0, 0 },
    { "drain",           0, 0, 0,   0, 0, 0, 0,  0,  0,    0, 0, 0, 0, 0, 0 },
    { "interrupt",       0, 0, 0,   0, 0, 0, 0,  0,  1,    0, 0, 0, 0, 0, 1 },
};
#define VEC_N ((int)(sizeof VEC / sizeof VEC[0]))

static nd_arb_in row_in(const vec_row *r)
{
    nd_arb_in in = zero_in();
    in.slave_active      = r->sa;
    in.slave_drive_bd    = r->sbd;
    in.slave_drive_ctrl  = r->sctrl;
    in.master_want_bus   = r->mwant;
    in.master_active     = r->mact;
    in.master_drive_bd   = r->mbd;
    in.master_drive_ctrl = r->mctrl;
    in.bapr_fall_at_us   = r->bapr;
    in.int_pending       = r->intp;
    return in;
}

/* Replay the vector script through a FRESH arbiter. emit=true dumps the CSV
 * contract; emit=false checks each output field against the frozen golden. */
static void run_vectors(bool emit)
{
    nd_bus_arbiter a;
    int i;

    nd_bus_arbiter_init(&a);

    if (emit)
        printf("step,tag,sa,sbd,sctrl,mwant,mact,mbd,mctrl,bapr,intp,"
               "owner,bd_oe,ctrl,master_go,anomaly,int_drive\n");

    for (i = 0; i < VEC_N; i++)
    {
        const vec_row *r = &VEC[i];
        nd_arb_in  in = row_in(r);
        nd_arb_out o;

        nd_bus_arbiter_step(&a, &in, &o);

        if (emit)
        {
            printf("%d,%s,%d,%d,%d,%d,%d,%d,%d,%d,%d,%u,%d,%d,%d,%d,%d\n",
                   i, r->tag, r->sa, r->sbd, r->sctrl, r->mwant, r->mact,
                   r->mbd, r->mctrl, r->bapr, r->intp,
                   (unsigned)o.owner, o.bd_oe_enable, o.ctrl_drive_enable,
                   o.master_go, o.anomaly_missed_iox, o.int_drive);
            continue;
        }

        /* Golden check - each field, tagged by row so a diff is legible. */
        CHECK_EQ(o.owner,              r->owner,  r->tag);
        CHECK_EQ(o.bd_oe_enable,       r->bd,     r->tag);
        CHECK_EQ(o.ctrl_drive_enable,  r->ctrl,   r->tag);
        CHECK_EQ(o.master_go,          r->mgo,    r->tag);
        CHECK_EQ(o.anomaly_missed_iox, r->anom,   r->tag);
        CHECK_EQ(o.int_drive,          r->intdrv, r->tag);
        /* The safety property still holds on every scripted step. */
        CHECK(nd_bus_arbiter_invariant_ok(&o), r->tag);
    }
}

int main(int argc, char **argv)
{
    nd_arb_in  in;
    nd_arb_out o;

    /* Contract-dump mode: print the conformance-vector CSV and exit (no
     * verdict line - this is the artifact the PIO port diffs against). */
    if (argc > 1 && strcmp(argv[1], "--emit-vectors") == 0)
    {
        run_vectors(true);
        return 0;
    }

    nd_bus_arbiter_init(&g_arb);

    /* ================= IOX READ - slave drives BD in its window ========= */
    in = zero_in(); in.slave_active = true;                 /* BAPR: cycle begins */
    o = step(&in);
    CHECK(o.owner == ND_ARB_SLAVE, "iox-read: slave owns the bus");
    CHECK(!o.bd_oe_enable, "iox-read: no BD drive before the data window");

    in.slave_drive_ctrl = true;                             /* BINPUT asserted */
    o = step(&in);
    CHECK(!o.bd_oe_enable, "iox-read: still no BD drive during handshake");
    CHECK(o.ctrl_drive_enable, "iox-read: control drive permitted (BINPUT)");

    in.slave_drive_bd = true;                               /* BINACK: drive data */
    o = step(&in);
    CHECK(o.bd_oe_enable, "iox-read: BD transceiver enabled to return data");
    CHECK(o.owner == ND_ARB_SLAVE, "iox-read: owner still slave while driving");

    in = zero_in();                                         /* BIOXE rise: release */
    o = step(&in);
    CHECK(o.owner == ND_ARB_NONE, "iox-read: bus released, nobody owns");
    CHECK(!o.bd_oe_enable, "iox-read: BD transceiver off after release");

    /* ================= IOX WRITE - we accept, never drive BD =========== */
    in = zero_in(); in.slave_active = true; in.slave_drive_ctrl = true; /* BDRY */
    o = step(&in);
    CHECK(o.owner == ND_ARB_SLAVE, "iox-write: slave owns the bus");
    CHECK(!o.bd_oe_enable, "iox-write: BD transceiver stays OFF on a write");
    CHECK(o.ctrl_drive_enable, "iox-write: control drive permitted (BDRY accept)");
    in = zero_in(); o = step(&in);                          /* release */
    CHECK(o.owner == ND_ARB_NONE, "iox-write: released");

    /* ================= IDENT - slave drives the ident code ============= */
    in = zero_in(); in.slave_active = true;                 /* OUTIDENT poll begins */
    o = step(&in);
    in.slave_drive_bd = true; in.slave_drive_ctrl = true;   /* drive code + BINPUT */
    o = step(&in);
    CHECK(o.owner == ND_ARB_SLAVE, "ident: slave owns the bus");
    CHECK(o.bd_oe_enable, "ident: BD transceiver enabled for the ident code");
    in = zero_in(); o = step(&in);
    CHECK(o.owner == ND_ARB_NONE, "ident: released after the poll");

    /* ================= DMA WRITE - master, with grant latency ========== */
    in = zero_in(); in.master_want_bus = true;              /* engine has a word */
    o = step(&in);
    CHECK(o.owner == ND_ARB_MASTER, "dma-write: master armed on request");
    CHECK(o.master_go, "dma-write: master permitted to run/request");
    CHECK(!o.bd_oe_enable, "dma-write: nothing driven while awaiting grant");

    /* grant latency: engine requested but not yet running (no drive) */
    in.master_active = false; o = step(&in);
    CHECK(!o.bd_oe_enable, "dma-write: still no drive during grant latency");

    /* granted: address phase drives BD */
    in.master_active = true; in.master_drive_bd = true; in.master_drive_ctrl = true;
    o = step(&in);
    CHECK(o.bd_oe_enable, "dma-write: BD driven for the address strobe");
    CHECK(o.owner == ND_ARB_MASTER, "dma-write: master owns while driving");

    /* data-out phase still drives BD */
    o = step(&in);
    CHECK(o.bd_oe_enable, "dma-write: BD driven for the write data word");

    /* engine done */
    in = zero_in(); o = step(&in);
    CHECK(o.owner == ND_ARB_NONE, "dma-write: bus released after the word");

    /* ================= DMA READ - master drives addr, NOT data ========= */
    in = zero_in(); in.master_want_bus = true; o = step(&in);   /* request */
    in.master_active = true; in.master_drive_bd = true; in.master_drive_ctrl = true;
    o = step(&in);                                              /* address phase */
    CHECK(o.bd_oe_enable, "dma-read: BD driven for the address strobe");
    /* read-data phase: we do NOT drive BD (the memory does) */
    in.master_drive_bd = false;
    o = step(&in);
    CHECK(!o.bd_oe_enable, "dma-read: BD transceiver OFF while reading data in");
    CHECK(o.owner == ND_ARB_MASTER, "dma-read: master still owns during read phase");
    in = zero_in(); o = step(&in);
    CHECK(o.owner == ND_ARB_NONE, "dma-read: released");

    /* ================= INTERRUPT - orthogonal, never grabs the bus ===== */
    in = zero_in(); in.int_pending = true;
    o = step(&in);
    CHECK(o.int_drive, "interrupt: BINT asserted");
    CHECK(o.owner == ND_ARB_NONE, "interrupt: does not take bus ownership");
    CHECK(!o.bd_oe_enable, "interrupt: never enables the BD transceiver");

    /* ================= GRANT vs SLAVE - DMA waits behind an IOX ========= *
     * Bus IDLE, a slave cycle AND a DMA request appear together: the slave
     * must win and the master must be held OFF for the whole slave cycle. */
    in = zero_in(); in.slave_active = true; in.master_want_bus = true;
    o = step(&in);
    CHECK(o.owner == ND_ARB_SLAVE, "grant-vs-slave: slave wins the tie");
    CHECK(!o.master_go, "grant-vs-slave: master held OFF during the slave cycle");
    /* keep both asserted across several steps - master must stay blocked */
    o = step(&in);
    CHECK(!o.master_go, "grant-vs-slave: master still blocked mid-slave-cycle");
    /* slave finishes; master may now proceed */
    in.slave_active = false;                     /* master_want_bus still true */
    o = step(&in);                               /* IDLE this step (recovery gap) */
    CHECK(o.owner == ND_ARB_NONE, "grant-vs-slave: one idle gap after slave");
    o = step(&in);                               /* now the master arms */
    CHECK(o.owner == ND_ARB_MASTER, "grant-vs-slave: master proceeds after slave");
    CHECK(o.master_go, "grant-vs-slave: master permitted once slave released");
    in = zero_in(); step(&in);                   /* drain */

    /* ================= COLLISION A - rogue master during an IOX ========= *
     * A misbehaving DMA engine asserts EVERY drive flag throughout a slave
     * read. The arbiter must refuse it the whole time. */
    in = zero_in(); in.slave_active = true;                 /* slave cycle running */
    o = step(&in);
    {
        int k;
        for (k = 0; k < 5; k++)
        {
            in.slave_active     = true;
            in.slave_drive_bd   = (k == 2);                 /* slave's real data window */
            /* rogue master screaming for the bus the entire time: */
            in.master_want_bus  = true;
            in.master_active    = true;
            in.master_drive_bd  = true;
            in.master_drive_ctrl = true;
            o = step(&in);                                  /* step() checks no double-drive */
            CHECK(o.owner != ND_ARB_MASTER, "collision-A: master never seizes the bus");
            CHECK(!o.master_go, "collision-A: master never permitted during the IOX");
            CHECK(!eff_master_bd(&in, &o), "collision-A: rogue master BD drive blocked");
        }
    }
    /* slave releases; the (still-wanting) master may finally run */
    in = zero_in(); in.master_want_bus = true; in.master_active = true;
    o = step(&in);                                          /* idle recovery gap */
    o = step(&in);
    CHECK(o.owner == ND_ARB_MASTER, "collision-A: master runs only after slave done");
    in = zero_in(); step(&in);

    /* ================= COLLISION B - late IOX during our DMA =========== *
     * We are bus master; a CPU IOX addressed at us arrives. It cannot be
     * answered (we hold the bus) - the arbiter flags it, never drives twice. */
    in = zero_in(); in.master_want_bus = true; in.master_active = true;
    o = step(&in);
    CHECK(o.owner == ND_ARB_MASTER, "collision-B: we are master");
    /* the intruding IOX: slave signals arrive mid-transfer */
    in.master_drive_bd  = true;                             /* our data-out phase */
    in.bapr_fall_at_us  = true;                             /* incoming IOX strobe */
    in.slave_active     = true;
    in.slave_drive_bd   = true;                             /* rogue slave drive */
    o = step(&in);
    CHECK(o.owner == ND_ARB_MASTER, "collision-B: master keeps the bus");
    CHECK(o.anomaly_missed_iox, "collision-B: the un-answerable IOX is flagged");
    CHECK(!eff_slave_bd(&in, &o), "collision-B: intruding slave BD drive blocked");
    in = zero_in(); step(&in);

    /* ================= CONFORMANCE VECTORS (the frozen contract) ======== *
     * Replay the scripted sequence and check every output field against the
     * golden table - the same rows `--emit-vectors` dumps for the PIO port. */
    run_vectors(false);

    TD_DONE();
}
