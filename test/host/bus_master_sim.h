/**************************************************************************
** HOST TEST HELPER - a scripted CPU-side ND-100 bus master              **
**                                                                       **
** Drives nd_bus_slave with the exact signal sequences the RTL testbench  **
** nd_bus_slave_tb.v uses (bus_apr / iox_write / iox_read / ident). Shared **
** by test_bus_slave.c (fake device) and test_bus_integration.c (the real **
** nd_devices registry), so both exercise the SAME handshake driver.      **
**                                                                       **
** INCLUDE ORDER: include "td_test.h" FIRST - these helpers use CHECK.    **
***************************************************************************/
#ifndef BUS_MASTER_SIM_H
#define BUS_MASTER_SIM_H

#include <stdint.h>
#include <stdbool.h>

#include "nd_bus_slave.h"

typedef struct
{
    nd_bus_slave     slave;
    nd_bus_slave_in  in;
    nd_bus_slave_out out;
} bms_sim;

static void bms_step(bms_sim *S)
{
    nd_bus_slave_step(&S->slave, &S->in, &S->out);
}

/* All CPU-driven lines released (active-low = high = true), BD idle. */
static void bms_idle(bms_sim *S)
{
    S->in.bapr_n     = true;
    S->in.bmem_n     = true;      /* IOX and IDENT cycles are not memory cycles */
    S->in.bioxe_n    = true;
    S->in.binack_n   = true;
    S->in.outident_n = true;
    S->in.bd_out_n   = 0xFFFFFFu;
}

static void bms_init(bms_sim *S, const nd_bus_slave_dev *dev)
{
    nd_bus_slave_init(&S->slave, dev);
    bms_idle(S);
}

/* Address phase: present ~addr (the CPU drives BD inverted/active-low), pulse
 * BAPR, then release. Proves the slave re-inverts. (tb bus_apr) */
static void bms_apr(bms_sim *S, uint16_t addr)
{
    S->in.bd_out_n = (~(uint32_t)addr) & 0xFFFFFFu;
    S->in.bapr_n   = false;
    bms_step(S);
    bms_step(S);
    S->in.bapr_n   = true;
    S->in.bd_out_n = 0xFFFFFFu;
    bms_step(S);
}

/* IOX write: addr|1 (LSB=1 => write), data on BD, BIOXE low, wait for BDRY. */
static void bms_iox_write(bms_sim *S, uint16_t addr, uint16_t data)
{
    int guard;

    bms_apr(S, (uint16_t)(addr | 1u));
    S->in.bd_out_n = (~(uint32_t)data) & 0xFFFFFFu;
    S->in.bioxe_n  = false;
    for (guard = 0; S->out.bdry_n && guard < 50; guard++)
        bms_step(S);
    CHECK(!S->out.bdry_n, "iox_write: BDRY asserted");
    S->in.bioxe_n  = true;
    S->in.bd_out_n = 0xFFFFFFu;
    bms_step(S);
    bms_step(S);
}

/* IOX read: addr&~1 (LSB=0 => read). expect_claimed drives the assertions. */
static uint16_t bms_iox_read(bms_sim *S, uint16_t addr, bool expect_claimed)
{
    int      guard;
    uint16_t data;

    bms_apr(S, (uint16_t)(addr & 0xFFFEu));
    S->in.bioxe_n = false;
    for (guard = 0; S->out.binput_n && guard < 20; guard++)
        bms_step(S);

    if (!expect_claimed)
    {
        CHECK(S->out.binput_n, "unclaimed read never asserts BINPUT");
        CHECK(S->out.bdry_n,   "unclaimed read never asserts BDRY");
        data = (uint16_t)((~S->out.bd_in_n) & 0xFFFFu);   /* released -> 0 */
        S->in.bioxe_n = true;
        bms_step(S);
        bms_step(S);
        return data;
    }

    CHECK(!S->out.binput_n, "iox_read: BINPUT asserted");
    S->in.binack_n = false;
    for (guard = 0; S->out.bdry_n && guard < 50; guard++)
        bms_step(S);
    CHECK(!S->out.bdry_n, "iox_read: BDRY asserted");
    CHECK(S->out.bdap_n, "iox_read: BDAP left released (only a DMA master drives it)");
    data = (uint16_t)((~S->out.bd_in_n) & 0xFFFFu);

    S->in.binack_n = true;
    S->in.bioxe_n  = true;
    bms_step(S);
    bms_step(S);
    return data;
}

/* IDENT PL<level>: levelcode 004/011/022/043. @return true on a hit.
 * The CPU side of an IDENT, as on a real ND-100 (ND-06.016.01 Fig. IV.2.3):
 * address cycle with the level code, then the search (OUTIDENT low), then
 * WAIT FOR BDRY and take the code, then end the search. The CPU sends NO
 * BINACK here - a slave that waits for one never answers. */
static bool bms_ident(bms_sim *S, uint16_t levelcode, uint16_t *out_code)
{
    int guard;

    bms_apr(S, levelcode);
    S->in.outident_n = false;
    for (guard = 0; S->out.bdry_n && guard < 10; guard++)
        bms_step(S);

    CHECK(S->out.binput_n, "ident: BINPUT is never asserted in an IDENT cycle");
    CHECK(S->out.bdap_n,   "ident: BDAP is never asserted in an IDENT cycle");

    if (!S->out.bdry_n)
    {
        *out_code = (uint16_t)((~S->out.bd_in_n) & 0xFFFFu);
        S->in.outident_n = true;                 /* CPU ends the search */
        bms_step(S);
        CHECK(S->out.bdry_n, "ident: BDRY released when OUTIDENT goes high");
        CHECK_EQ(S->out.bd_in_n, 0xFFFFFFu, "ident: BD released when OUTIDENT goes high");
        bms_step(S);
        return true;
    }

    CHECK_EQ(S->out.bd_in_n, 0xFFFFFFu, "ident miss: BD stays released");
    *out_code = 0;
    S->in.outident_n = true;
    bms_step(S);
    bms_step(S);
    return false;
}

#endif /* BUS_MASTER_SIM_H */
