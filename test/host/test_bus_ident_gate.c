/**************************************************************************
** HOST TEST - nd_bus_ident_gate.c: the IDENT chain gate                  **
**                                                                       **
** Drives the gate with scripted bus steps and plays the caller's part     **
** (nd_bus_gpio.c): it holds the chain pin, feeds its level back, and      **
** refuses to raise the block while BINIDENT~ is low.                     **
**                                                                       **
** After EVERY step it checks the safety property: the slave is shown a    **
** search only if the chain pin has been blocked without a gap since       **
** before that search's BAPR~. If that ever fails, LOKI could answer a     **
** search that also went on to the next slot.                             **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>

#include "td_test.h"
#include "nd_bus_ident_gate.h"

/* Raw (active-low) BD for a logical value. */
#define INV(x)  ((~(uint32_t)(x)) & 0xFFFFFFu)

/* Wire levels: 1 = released/high, 0 = asserted/low. */
#define REL true
#define ASR false

/* Level codes the CPU puts on BD in the IDENT address cycle (octal). */
#define PL10 0004u
#define PL11 0011u
#define PL12 0022u
#define PL13 0043u

/* Interrupt mask bits (bit n = level 10+n). */
#define M10 0x1u
#define M11 0x2u
#define M12 0x4u
#define M13 0x8u

static nd_bus_ident_gate g;
static nd_ident_gate_out out;

static bool pin_blocked;      /* the chain pin, as the caller holds it        */
static bool prev_bapr = REL;  /* for the harness's own BAPR~ edge detection   */
static bool gap_since_bapr;   /* pin was open at or after the last BAPR~ fall */

static void reset_all(void)
{
    nd_bus_ident_gate_init(&g);
    pin_blocked    = false;
    prev_bapr      = REL;
    gap_since_bapr = true;
}

/* The caller's pin rule: opening is always allowed, blocking only while
 * BINIDENT~ is high. */
static void apply_pin(bool inident_n)
{
    if (out.chain_block == pin_blocked)
        return;
    if (out.chain_block && !inident_n)
        return;
    pin_blocked = out.chain_block;
}

static void check_safety(const char *where)
{
    if (!pin_blocked)
        gap_since_bapr = true;
    if (!out.ident_n)
        CHECK(pin_blocked && !gap_since_bapr, where);
}

/* One bus step, as nd_bus_gpio_poll() does it. */
static void step(bool bapr_n, bool bioxe_n, bool inident_n, uint32_t logical_bd,
                 uint8_t want_mask)
{
    nd_ident_gate_in in;

    if (!bapr_n && prev_bapr)             /* BAPR~ falling: a new freeze point */
        gap_since_bapr = !pin_blocked;
    prev_bapr = bapr_n;

    in.bapr_n           = bapr_n;
    in.bioxe_n          = bioxe_n;
    in.inident_n        = inident_n;
    in.bd_out_n         = INV(logical_bd);
    in.want_mask        = want_mask;
    in.chain_is_blocked = pin_blocked;

    nd_bus_ident_gate_step(&g, &in, &out);
    apply_pin(inident_n);
    check_safety("safety: a search is shown only behind an unbroken block");
}

/* The slave was shown the search but had no ident code. */
static void declined(bool inident_n)
{
    nd_bus_ident_gate_declined(&g, &out);
    apply_pin(inident_n);
    check_safety("safety: after a declined search");
}

/* Idle bus steps. */
static void idle(int n, uint8_t want_mask)
{
    int i;
    for (i = 0; i < n; i++)
        step(REL, REL, REL, 0u, want_mask);
}

/* A complete IDENT search for one level code; returns true if it was shown to
 * the slave (i.e. it was ours) at the step where BINIDENT~ fell. */
static bool search(uint32_t level_code, uint8_t want_mask)
{
    bool shown;

    step(ASR, REL, REL, level_code, want_mask);     /* BAPR~ falls: level code */
    step(REL, REL, REL, level_code, want_mask);     /* BAPR~ back high         */
    step(REL, REL, ASR, level_code, want_mask);     /* BINIDENT~ arrives       */
    shown = !out.ident_n;
    return shown;
}

static void end_search(uint8_t want_mask)
{
    step(REL, REL, REL, 0u, want_mask);             /* BINIDENT~ goes high     */
}

int main(void)
{
    /* ---------------- level code table ---------------- */
    CHECK_EQ(nd_bus_ident_level(PL10), 10u, "table: 004 -> level 10");
    CHECK_EQ(nd_bus_ident_level(PL11), 11u, "table: 011 -> level 11");
    CHECK_EQ(nd_bus_ident_level(PL12), 12u, "table: 022 -> level 12");
    CHECK_EQ(nd_bus_ident_level(PL13), 13u, "table: 043 -> level 13");
    CHECK_EQ(nd_bus_ident_level(0013u), 0u, "table: level number itself is not a code");

    /* ---------------- 1. no interrupt: chain passes, nothing is ours -------- */
    reset_all();
    idle(3, 0u);
    CHECK(!pin_blocked, "idle: chain passes with no interrupt");
    CHECK_EQ(out.bus_mask, 0u, "idle: no interrupt line asserted");
    CHECK(!search(PL11, 0u), "idle: a search is not shown to the slave");
    CHECK(!pin_blocked, "idle: chain still passes during the search");
    end_search(0u);

    /* ---------------- 2. block BEFORE asserting ---------------------------- */
    reset_all();
    step(REL, REL, REL, 0u, M11);
    CHECK(pin_blocked, "raise: step 1 blocks the chain");
    CHECK_EQ(out.bus_mask, 0u, "raise: step 1 does NOT assert the line yet");
    step(REL, REL, REL, 0u, M11);
    CHECK_EQ(out.bus_mask, M11, "raise: step 2 asserts it, the block was seen in place");

    /* ---------------- 3. our level: answer, chain stays blocked ------------- */
    CHECK(search(PL11, M11), "ours: search for level 11 is shown to the slave");
    CHECK(pin_blocked, "ours: chain stays blocked while answering");
    step(REL, REL, ASR, PL11, M11);
    CHECK(!out.ident_n && pin_blocked, "ours: still ours, still blocked, a step later");
    end_search(M11);
    CHECK(out.ident_n, "ours: released to the slave when BINIDENT~ goes high");
    CHECK(pin_blocked, "ours: still blocked afterwards, the line is still asserted");

    /* ---------------- 4. another level: pass on, then block again ----------- */
    CHECK(!search(PL12, M11), "other: search for level 12 is NOT shown to the slave");
    CHECK(!pin_blocked, "other: chain opened so the search goes on");
    end_search(M11);
    CHECK(pin_blocked, "other: chain blocked again after the search");

    /* A new line may not go on the bus until the block is confirmed again. */
    reset_all();
    idle(2, M11);
    (void)search(PL12, M11);                        /* pass on: chain opens     */
    step(REL, REL, ASR, PL12, (uint8_t)(M11 | M13)); /* level 13 wanted mid-search */
    CHECK_EQ(out.bus_mask, M11, "other: no new line while the chain is open");
    end_search((uint8_t)(M11 | M13));               /* block written again      */
    CHECK_EQ(out.bus_mask, M11, "other: still not, the block is only just back");
    idle(1, (uint8_t)(M11 | M13));
    CHECK_EQ(out.bus_mask, (uint8_t)(M11 | M13), "other: new line once the block is seen again");

    /* ---------------- 5. freeze at BAPR~ ----------------------------------- */
    /* 5a. the interrupt is raised after BAPR~: not ours, wait for the next one. */
    reset_all();
    idle(2, M13);                                   /* level 13 on the bus      */
    step(ASR, REL, REL, PL11, M13);                 /* BAPR~: code for level 11 */
    step(REL, REL, REL, PL11, (uint8_t)(M13 | M11)); /* level 11 raised too late */
    CHECK_EQ(out.bus_mask, (uint8_t)(M13 | M11), "freeze: the late line does go on the bus");
    step(REL, REL, ASR, PL11, (uint8_t)(M13 | M11));
    CHECK(out.ident_n, "freeze: but this search is not ours");
    CHECK(!pin_blocked, "freeze: and it is passed on");
    end_search((uint8_t)(M13 | M11));
    idle(1, (uint8_t)(M13 | M11));
    CHECK(search(PL11, (uint8_t)(M13 | M11)), "freeze: the NEXT search for level 11 is ours");
    end_search((uint8_t)(M13 | M11));

    /* 5b. chain blocked but not yet confirmed at BAPR~: not ours. */
    reset_all();
    step(REL, REL, REL, 0u, M11);                   /* block written this step  */
    step(ASR, REL, REL, PL11, M11);                 /* BAPR~ at once            */
    step(REL, REL, ASR, PL11, M11);
    CHECK(out.ident_n, "freeze: block not seen in place before BAPR~ -> not ours");
    end_search(M11);

    /* ---------------- 6. an IOX with the same address is not an IDENT ------- */
    reset_all();
    idle(2, M11);
    step(ASR, REL, REL, PL11, M11);                 /* BAPR~: address 011       */
    step(REL, ASR, REL, PL11, M11);                 /* BIOXE~: it is an IOX     */
    step(REL, REL, REL, PL11, M11);
    step(REL, REL, ASR, PL11, M11);                 /* a search with no BAPR~   */
    CHECK(out.ident_n, "iox: the flag from an IOX address does not survive");
    end_search(M11);

    /* ---------------- 7. shown, but no device has a code: pass on ----------- */
    reset_all();
    idle(2, M11);
    CHECK(search(PL11, M11), "declined: search shown");
    declined(ASR);
    CHECK(!pin_blocked, "declined: chain opened, the search goes on");
    declined(ASR);
    CHECK(!pin_blocked, "declined: repeating it changes nothing");
    end_search(M11);
    CHECK(pin_blocked, "declined: blocked again afterwards");

    /* ---------------- 8. interrupt released during our answer --------------- */
    reset_all();
    idle(2, M11);
    CHECK(search(PL11, M11), "release: search shown");
    step(REL, REL, ASR, PL11, 0u);                  /* device dropped its request */
    CHECK_EQ(out.bus_mask, 0u, "release: line released at once");
    CHECK(pin_blocked, "release: chain stays blocked until BINIDENT~ goes high");
    CHECK(!out.ident_n, "release: the answer goes on");
    end_search(0u);
    CHECK(!pin_blocked, "release: chain passes again after the search");

    /* ---------------- 8b. release WITH the answer ---------------------------- *
     * The device that answered dropped its request in the same step. The line
     * goes at once (not a step later); another line stays; the chain stays
     * blocked because the answer is still on the bus. */
    reset_all();
    idle(2, (uint8_t)(M11 | M13));
    CHECK(search(PL11, (uint8_t)(M11 | M13)), "with answer: search shown");
    nd_bus_ident_gate_release(&g, M13, &out);          /* level 11: nobody left */
    apply_pin(ASR);
    check_safety("safety: after releasing a line with the answer");
    CHECK_EQ(out.bus_mask, M13, "with answer: level 11 released in the same step");
    CHECK(pin_blocked, "with answer: chain still blocked");
    CHECK(!out.ident_n, "with answer: the answer goes on");
    end_search(M13);
    CHECK_EQ(out.bus_mask, M13, "with answer: level 13 untouched");
    CHECK(pin_blocked, "with answer: still blocked, level 13 is asserted");

    /* Another device still pending on the same level: nothing is released. */
    reset_all();
    idle(2, M11);
    CHECK(search(PL11, M11), "shared level: first search shown");
    nd_bus_ident_gate_release(&g, M11, &out);          /* still wanted */
    CHECK_EQ(out.bus_mask, M11, "shared level: line stays for the other device");
    end_search(M11);
    CHECK(search(PL11, M11), "shared level: the next search is ours again");
    nd_bus_ident_gate_release(&g, 0u, &out);           /* now nobody is left */
    CHECK_EQ(out.bus_mask, 0u, "shared level: released with the last answer");
    end_search(0u);
    CHECK(!pin_blocked, "shared level: chain passes when nothing is asserted");

    /* It only releases: it can never put a line on the bus. */
    reset_all();
    idle(2, M11);
    nd_bus_ident_gate_release(&g, 0xFu, &out);
    CHECK_EQ(out.bus_mask, M11, "release: never asserts a line");

    /* ---------------- 9. never block into a passing search ------------------ */
    reset_all();
    idle(1, 0u);
    (void)search(PL12, 0u);                         /* somebody else's search   */
    step(REL, REL, ASR, PL12, M11);                 /* we want level 11 now     */
    CHECK(!pin_blocked, "inflight: the block is NOT raised while BINIDENT~ is low");
    CHECK_EQ(out.bus_mask, 0u, "inflight: so the line is not asserted either");
    end_search(M11);
    CHECK(pin_blocked, "inflight: blocked once the search is over");
    CHECK_EQ(out.bus_mask, 0u, "inflight: line waits one more step");
    idle(1, M11);
    CHECK_EQ(out.bus_mask, M11, "inflight: line asserted behind the confirmed block");

    /* ---------------- 10. all four levels ----------------------------------- */
    reset_all();
    idle(2, (uint8_t)(M10 | M11 | M12 | M13));
    CHECK(search(PL10, 0xFu), "levels: 10 is ours");
    end_search(0xFu);
    CHECK(search(PL13, 0xFu), "levels: 13 is ours");
    end_search(0xFu);
    idle(1, 0u);
    CHECK(!pin_blocked, "levels: chain passes when the last line is released");

    TD_DONE();
}
