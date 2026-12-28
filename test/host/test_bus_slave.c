/**************************************************************************
** HOST TEST - nd_bus_slave.c: the ND-100 IOX/IDENT handshake            **
**                                                                       **
** Drives the portable bus-slave state machine with the SAME scripted     **
** CPU-side sequences as the RTL testbench                                **
** nd-120/Verilog/ND-BUS-DEVICES/BUS-IF/sim/nd_bus_slave_tb.v:            **
**   IOX write: BAPR(addr|1) -> BIOXE low w/ data -> BDRY -> release       **
**   IOX read : BAPR(addr&~1) -> BIOXE low -> BINPUT -> BINACK -> BDAP+BDRY**
**   IDENT    : BAPR(levelcode) -> OUTIDENT low -> code + BDRY (no BINPUT,  **
**              no BINACK: here the slave follows ND's 3207, not the tb)   **
**                                                                       **
** A tiny fake device (like the tb's tape cores) backs claims/read/write/  **
** ident so this test targets the ADAPTER, not a specific core. It proves  **
** the three fixes by construction: bus inversion, direction-from-LSB, and **
** the 004/011/022/043 IDENT decode. (Real-core routing is covered by      **
** host_dispatch.)                                                        **
**                                                                       **
** Test 9 exhausts the IDENT decode across ALL FOUR levels with distinct   **
** poll codes AND distinct identity codes (poll code != level != identity), **
** plus lookalike-but-invalid poll codes (012=10dec, 013=11dec) -> nothing. **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "td_test.h"
#include "bus_master_sim.h"   /* the scripted CPU-side bus master (bms_*) */

/* --- a minimal fake device at base 0430 (like the tb's tape cores) -------- *
 * Register map mirrors the line printer's shape: +2 = read status, +3 = write
 * control. Writing control bit0 arms a pending level-10 interrupt so the IDENT
 * path has something to answer (ident code 03). */
typedef struct
{
    uint16_t base;
    uint32_t last_write_addr;
    uint16_t last_write_data;
    bool     int_pending;
} fake_dev;

#define FD_BASE     0430u
#define FD_STATUS  (FD_BASE + 2u)   /* read  */
#define FD_CONTROL (FD_BASE + 3u)   /* write */
#define FD_IDENT    003u
#define FD_LEVEL    10u

static bool fd_claims(void *ctx, uint32_t addr)
{
    fake_dev *d = (fake_dev *)ctx;
    return addr >= d->base && addr <= (uint32_t)d->base + 3u;
}

static uint16_t fd_read(void *ctx, uint32_t addr)
{
    fake_dev *d = (fake_dev *)ctx;
    if (addr == FD_STATUS)
        return d->int_pending ? 0x0001u : 0x0000u;   /* status bit0 = pending  */
    if (addr == d->base)
        return 0x1234u;                              /* data register readback */
    return 0;
}

static void fd_write(void *ctx, uint32_t addr, uint16_t data)
{
    fake_dev *d = (fake_dev *)ctx;
    d->last_write_addr = addr;
    d->last_write_data = data;
    if (addr == FD_CONTROL && (data & 1u))
        d->int_pending = true;                       /* arm level-10 interrupt */
}

static uint16_t fd_ident(void *ctx, uint16_t level)
{
    fake_dev *d = (fake_dev *)ctx;
    return (level == FD_LEVEL && d->int_pending) ? FD_IDENT : 0u;
}

/* --- a device pending on ALL FOUR levels, each with a DISTINCT identity code -
 * Used to prove the whole IDENT-code story, not just the level-11 lookalike:
 *   - the POLL CODE on BD (CPU -> bus at BAPR) is 004/011/022/043 for levels
 *     10/11/12/13 - it is NOT the level integer (10/11/12/13 or 012/013 octal),
 *   - the IDENTITY CODE the device drives back (device -> bus) is a THIRD value
 *     that identifies the DEVICE, not the level (real examples: floppy DMA = 021,
 *     floppy PIO = 017),
 *   - an unrecognised poll code answers nothing.
 * Two distinct octal codes travel in one IDENT cycle; this device keeps them
 * distinct so a conflation would fail a CHECK. */
typedef struct { uint16_t last_level; } multi_dev;

#define MD_ID10  021u    /* level 10 (poll 004) -> identity 021 (floppy-DMA-like) */
#define MD_ID11  017u    /* level 11 (poll 011) -> identity 017 (floppy-PIO-like) */
#define MD_ID12  0155u   /* level 12 (poll 022) -> identity 0155                  */
#define MD_ID13  0177u   /* level 13 (poll 043) -> identity 0177                  */

static bool     md_claims(void *c, uint32_t a) { (void)c; (void)a; return false; }
static uint16_t md_read  (void *c, uint32_t a) { (void)c; (void)a; return 0; }
static void     md_write (void *c, uint32_t a, uint16_t d) { (void)c; (void)a; (void)d; }
static uint16_t md_ident (void *c, uint16_t level)
{
    ((multi_dev *)c)->last_level = level;    /* record what the slave decoded */
    switch (level)
    {
    case 10: return MD_ID10;
    case 11: return MD_ID11;
    case 12: return MD_ID12;
    case 13: return MD_ID13;
    default: return 0u;                       /* invalid / unowned level */
    }
}

/* --- the test sequence ---------------------------------------------------- */

int main(void)
{
    fake_dev dev = { .base = FD_BASE, .int_pending = false };
    nd_bus_slave_dev vt = {
        fd_claims, fd_read, fd_write, fd_ident, &dev, NULL, NULL
    };
    bms_sim S;
    uint16_t v, code;
    bool hit;

    memset(&S, 0, sizeof S);
    bms_init(&S, &vt);

    /* 1: claimed read of the data register. If inversion were wrong the
     *    address would not match and this would read 0 - so a correct 0x1234
     *    proves the ~BD de-inversion end to end. */
    v = bms_iox_read(&S, FD_BASE, /*expect_claimed=*/true);
    CHECK_EQ(v, 0x1234u, "claimed data read round-trips (proves inversion)");

    /* 2: status starts with no interrupt pending. */
    v = bms_iox_read(&S, FD_STATUS, true);
    CHECK_EQ(v & 1u, 0u, "no interrupt pending initially");

    /* 3: unclaimed address answers nothing and reads 0 (claim gate). */
    v = bms_iox_read(&S, 0500u, /*expect_claimed=*/false);
    CHECK_EQ(v, 0u, "unclaimed address reads 0");

    /* 4: WRITE arms the interrupt. Direction here comes from the LSB (0433 is
     *    odd) - the machine has no BINPUT input at all, proving fix #2. */
    bms_iox_write(&S, FD_CONTROL, 0x0001u);
    CHECK_EQ(dev.last_write_addr, FD_CONTROL, "write routed to control reg");
    CHECK_EQ(dev.last_write_data, 0x0001u, "write data round-trips");

    /* 5: status now shows the pending bit. */
    v = bms_iox_read(&S, FD_STATUS, true);
    CHECK_EQ(v & 1u, 1u, "interrupt pending after control write");

    /* 6: IDENT on level 10 (code 004) - our device answers with ident 03.
     *    Proves the 004->10 decode table (fix #3). */
    code = 0;
    hit  = bms_ident(&S, 0004u, &code);
    CHECK(hit, "IDENT level 10 hits");
    CHECK_EQ(code, FD_IDENT, "IDENT returns ident code 03");

    /* 7: IDENT on level 11 (code 011) - nobody home, no answer, reads back 0. */
    code = 0xFFFFu;
    hit  = bms_ident(&S, 0011u, &code);
    CHECK(!hit, "IDENT level 11 misses");
    CHECK_EQ(code, 0u, "IDENT miss leaves code 0");

    /* 8: a second write to an even/odd pair confirms READ vs WRITE never cross:
     *    reading the status did not trigger a write. */
    CHECK_EQ(dev.last_write_addr, FD_CONTROL, "reads never invoked write()");

    /* 9: IDENT across ALL FOUR levels with distinct poll and identity codes.
     *    Proves the full decode table (not just the 004->10 case in test 6) and
     *    that poll code != level != identity code. */
    {
        multi_dev md = { 0 };
        nd_bus_slave_dev mvt = { md_claims, md_read, md_write, md_ident, &md, NULL, NULL };
        static const struct { uint16_t poll, level, ident; } okv[] = {
            { 0004u, 10u, MD_ID10 },   /* NB poll 004 != level 10 */
            { 0011u, 11u, MD_ID11 },   /* the ONLY level whose poll code resembles it */
            { 0022u, 12u, MD_ID12 },   /* poll 022 != level 12 */
            { 0043u, 13u, MD_ID13 },   /* poll 043 != level 13 */
        };
        /* Codes that LOOK plausible but are NOT valid poll codes - notably 012
         * (=10 dec) and 013 (=11 dec), the trap of assuming poll_code == level. */
        static const uint16_t badv[] = { 0010u, 0012u, 0013u, 0000u, 0005u, 0044u };
        int k;

        bms_init(&S, &mvt);

        for (k = 0; k < 4; k++)
        {
            md.last_level = 0;
            code = 0;
            hit  = bms_ident(&S, okv[k].poll, &code);
            CHECK(hit, "IDENT: valid poll code hits");
            CHECK_EQ(md.last_level, okv[k].level, "IDENT: poll code decoded to the right level");
            CHECK_EQ(code, okv[k].ident, "IDENT: device drove its DISTINCT identity code");
            /* document the gotcha as runtime asserts: the three octal values
             * (poll, level, identity) are genuinely different. */
            CHECK(okv[k].poll != okv[k].level, "IDENT: poll code differs from the level number");
            CHECK(okv[k].ident != okv[k].level && okv[k].ident != okv[k].poll,
                  "IDENT: identity code differs from both level and poll code");
        }

        for (k = 0; k < (int)(sizeof badv / sizeof badv[0]); k++)
        {
            md.last_level = 0xFFFFu;
            code = 0xFFFFu;
            hit  = bms_ident(&S, badv[k], &code);
            CHECK(!hit, "IDENT: unrecognised poll code answers nothing");
            CHECK_EQ(md.last_level, 0u, "IDENT: unrecognised poll code decodes to level 0");
            CHECK_EQ(code, 0u, "IDENT: unrecognised poll code leaves BD released (reads 0)");
        }

        /* 9b: the poll code is decoded on the LOW 16 BITS (bus_address & 0xFFFF)
         *     to match ND_BUS_SLAVE.v [15:0]: junk in bits 16-23 must NOT defeat
         *     a valid poll. bms_ident only drives 16 bits, so drive a full 24-bit
         *     poll (0x11_0011 = level-11 code 011 with a dirty high byte) by hand
         *     and confirm it still decodes to level 11. */
        {
            int g;
            /* high byte 0xAB (bits 16-23, ignored) + low bits = poll code 011
             * octal (level 11). Without the & 0xFFFF this decodes to level 0. */
            uint32_t poll24 = ((uint32_t)0xABu << 16) | 0011u;
            md.last_level = 0xFFFFu;
            S.in.bd_out_n = (~poll24) & 0xFFFFFFu;
            S.in.bapr_n   = false;
            bms_step(&S); bms_step(&S);
            S.in.bapr_n   = true;
            S.in.bd_out_n = 0xFFFFFFu;
            bms_step(&S);
            S.in.outident_n = false;                             /* poll */
            for (g = 0; S.out.bdry_n && g < 10; g++) bms_step(&S);
            CHECK(!S.out.bdry_n, "IDENT: high-byte junk does not defeat the poll (16-bit mask)");
            CHECK_EQ(md.last_level, 11u, "IDENT: low-16 poll code 011 -> level 11 despite bits 16-23");
            code = (uint16_t)((~S.out.bd_in_n) & 0xFFFFu);
            CHECK_EQ(code, MD_ID11, "IDENT: identity code 017 returned for the masked poll");
            S.in.outident_n = true;
            bms_step(&S); bms_step(&S);
        }
    }

    /* 10: the IDENT answer is BD + BDRY at once - no BINPUT, no BINACK.
     *     Step by step, on the edge where the search arrives. */
    {
        multi_dev md = { 0 };
        nd_bus_slave_dev mvt = { md_claims, md_read, md_write, md_ident, &md, NULL, NULL };

        bms_init(&S, &mvt);
        bms_apr(&S, 0022u);                              /* level 12 */
        CHECK(S.out.bdry_n, "IDENT: nothing answered before the search arrives");

        S.in.outident_n = false;
        bms_step(&S);                                    /* the search arrives */
        CHECK(!S.out.bdry_n, "IDENT: BDRY in the very step the search arrives");
        CHECK_EQ((~S.out.bd_in_n) & 0xFFFFu, MD_ID12, "IDENT: code on BD in that same step");
        CHECK(S.out.binput_n, "IDENT: BINPUT not asserted");

        /* The CPU never sends BINACK in an IDENT. Hold the search a few steps:
         * the answer must simply stay. */
        bms_step(&S); bms_step(&S); bms_step(&S);
        CHECK(!S.out.bdry_n, "IDENT: answer held without any BINACK");
        CHECK_EQ((~S.out.bd_in_n) & 0xFFFFu, MD_ID12, "IDENT: code held");

        S.in.outident_n = true;
        bms_step(&S);
        CHECK(S.out.bdry_n, "IDENT: BDRY released when the search ends");
        CHECK_EQ(S.out.bd_in_n, 0xFFFFFFu, "IDENT: BD released when the search ends");
    }

    /* 11: a stray BINACK during an IDENT answer must not start an IOX read.
     *     This device sits at IOX address 004, which is also the level-10
     *     code, and it has a level-10 interrupt pending. The old code tested
     *     the IOX-read case first on BINACK and put read data (0x1234) on BD. */
    {
        fake_dev lowdev = { .base = 0004u, .int_pending = true };
        nd_bus_slave_dev lvt = { fd_claims, fd_read, fd_write, fd_ident, &lowdev, NULL, NULL };

        bms_init(&S, &lvt);
        bms_apr(&S, 0004u);                              /* level 10 = IOX addr 004 */
        S.in.outident_n = false;
        bms_step(&S);
        CHECK_EQ((~S.out.bd_in_n) & 0xFFFFu, FD_IDENT, "stray BINACK: ident code on BD");

        S.in.binack_n = false;                           /* a BINACK that means nothing */
        bms_step(&S); bms_step(&S);
        CHECK_EQ((~S.out.bd_in_n) & 0xFFFFu, FD_IDENT,
                 "stray BINACK: BD still the ident code, not IOX read data (0x1234)");
        CHECK(!S.out.bdry_n, "stray BINACK: BDRY still asserted");

        S.in.binack_n   = true;
        S.in.outident_n = true;
        bms_step(&S); bms_step(&S);
        CHECK(S.out.bdry_n, "stray BINACK: released normally afterwards");

        /* 11b: that IDENT's level code was also a claimed IOX address, so the
         *      address cycle left IOX state behind - and no BIOXE comes to
         *      clear it. It must end with the search. */
        CHECK(S.slave.phase == ND_BUS_SLAVE_IDLE,
              "cycle state: IDLE after an IDENT on a claimed address");
    }

    /* 12: the cycle state is IDLE unless a cycle is OURS. The bus arbiter
     *     reads phase != IDLE as "slave cycle in progress"; a state that
     *     sticks would keep the DMA master off the bus for good. */
    {
        fake_dev d2 = { .base = FD_BASE, .int_pending = false };
        nd_bus_slave_dev v2 = { fd_claims, fd_read, fd_write, fd_ident, &d2, NULL, NULL };

        bms_init(&S, &v2);
        CHECK(S.slave.phase == ND_BUS_SLAVE_IDLE, "cycle state: IDLE after init");

        /* an address nobody claims */
        bms_apr(&S, 0500u);
        CHECK(S.slave.phase == ND_BUS_SLAVE_IDLE,
              "cycle state: IDLE after a BAPR that is not for us");

        /* a claimed read: busy from BAPR until BIOXE goes high */
        bms_apr(&S, FD_BASE);
        CHECK(S.slave.phase == ND_BUS_SLAVE_READ, "cycle state: READ on a claimed address");
        S.in.bioxe_n = false;
        bms_step(&S);
        S.in.binack_n = false;
        bms_step(&S);
        CHECK(S.slave.phase == ND_BUS_SLAVE_READ, "cycle state: still READ in the data phase");
        S.in.binack_n = true;
        S.in.bioxe_n  = true;
        bms_step(&S);
        CHECK(S.slave.phase == ND_BUS_SLAVE_IDLE, "cycle state: IDLE when BIOXE goes high");

        /* a claimed address followed by a BAPR for somebody else: the old
         * state must not survive the new address cycle */
        bms_apr(&S, FD_BASE);
        bms_apr(&S, 0500u);
        CHECK(S.slave.phase == ND_BUS_SLAVE_IDLE,
              "cycle state: a new BAPR that is not for us clears it");

        /* an IDENT for a level we do not have: no BIOXE follows */
        bms_apr(&S, 0011u);
        S.in.outident_n = false;
        bms_step(&S);
        S.in.outident_n = true;
        bms_step(&S);
        CHECK(S.slave.phase == ND_BUS_SLAVE_IDLE, "cycle state: IDLE after an IDENT");
    }

    /* 13: a MEMORY cycle is never ours. BMEM is low at BAPR; the address is a
     *     memory address, even if its low bits equal one of our IOX addresses
     *     (ND's 3207 blocks its address comparator with BMEM). */
    {
        fake_dev d3 = { .base = FD_BASE, .int_pending = false };
        nd_bus_slave_dev v3 = { fd_claims, fd_read, fd_write, fd_ident, &d3, NULL, NULL };

        bms_init(&S, &v3);
        S.in.bmem_n = false;                             /* memory cycle */
        bms_apr(&S, FD_CONTROL);                         /* same bits as our write reg */
        CHECK(S.slave.phase == ND_BUS_SLAVE_IDLE, "memory cycle: not ours, state IDLE");
        CHECK(!S.slave.bus_claimed, "memory cycle: address not claimed");

        /* Even if a BIOXE followed (it does not on a real bus), nothing happens. */
        S.in.bd_out_n = (~(uint32_t)0x0001u) & 0xFFFFFFu;
        S.in.bioxe_n  = false;
        bms_step(&S); bms_step(&S);
        CHECK(S.out.bdry_n && S.out.binput_n, "memory cycle: no answer");
        CHECK(!d3.int_pending, "memory cycle: the device was not written");
        S.in.bioxe_n  = true;
        S.in.bd_out_n = 0xFFFFFFu;
        S.in.bmem_n   = true;
        bms_step(&S);

        /* The same address as a real IOX (BMEM high) is taken. */
        bms_iox_write(&S, FD_CONTROL, 0x0001u);
        CHECK(d3.int_pending, "memory cycle: the same address as an IOX is ours");
    }

    /* 14: an IDENT search that is NOT ours, on a level code that is also one
     *     of our IOX addresses. On the real pins the chain gate hides that
     *     search, so the slave sees only the BAPR - which looks like the start
     *     of an IOX read - and no BIOXE follows. The layer above reports it
     *     with nd_bus_slave_cycle_not_ours(). */
    {
        fake_dev d4 = { .base = 0020u, .int_pending = false };   /* claims 020..023 */
        nd_bus_slave_dev v4 = { fd_claims, fd_read, fd_write, fd_ident, &d4, NULL, NULL };

        bms_init(&S, &v4);
        bms_apr(&S, 0022u);                  /* level-12 code = our IOX address 022 */
        CHECK(S.slave.phase == ND_BUS_SLAVE_READ,
              "foreign IDENT: the BAPR alone looks like an IOX read for us");

        /* the search passes our slot, hidden from the slave: outident_n stays high */
        bms_step(&S);
        nd_bus_slave_cycle_not_ours(&S.slave);
        CHECK(S.slave.phase == ND_BUS_SLAVE_IDLE, "foreign IDENT: reported -> state IDLE");
        CHECK(!S.slave.bus_claimed, "foreign IDENT: reported -> address no longer claimed");
        nd_bus_slave_cycle_not_ours(&S.slave);
        CHECK(S.slave.phase == ND_BUS_SLAVE_IDLE, "foreign IDENT: repeating it is harmless");

        /* no stale state: a BIOXE with no address cycle before it gets no answer */
        S.in.bioxe_n = false;
        bms_step(&S); bms_step(&S);
        CHECK(S.out.binput_n && S.out.bdry_n, "foreign IDENT: a later BIOXE is not answered");
        S.in.bioxe_n = true;
        bms_step(&S);

        /* It must NOT kill a real IOX: once BIOXE is low the cycle is an IOX. */
        bms_apr(&S, 0020u);                  /* data register, read */
        S.in.bioxe_n = false;
        bms_step(&S);
        CHECK(!S.out.binput_n, "real IOX: BINPUT asserted");
        nd_bus_slave_cycle_not_ours(&S.slave);           /* a wrong report */
        CHECK(S.slave.phase == ND_BUS_SLAVE_READ,
              "real IOX: a report during the data phase is ignored");
        S.in.binack_n = false;
        bms_step(&S);
        CHECK(!S.out.bdry_n, "real IOX: still answered");
        CHECK_EQ((~S.out.bd_in_n) & 0xFFFFu, 0x1234u, "real IOX: with the right data");
        S.in.binack_n = true;
        S.in.bioxe_n  = true;
        bms_step(&S); bms_step(&S);
        CHECK(S.slave.phase == ND_BUS_SLAVE_IDLE, "real IOX: ends normally");
    }

    TD_DONE();
}
