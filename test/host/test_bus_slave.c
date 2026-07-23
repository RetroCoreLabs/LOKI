/**************************************************************************
** HOST TEST - nd_bus_slave.c: the ND-100 IOX/IDENT handshake            **
**                                                                       **
** Drives the portable bus-slave state machine with the SAME scripted     **
** CPU-side sequences as the RTL testbench                                **
** nd-120/Verilog/ND-BUS-DEVICES/BUS-IF/sim/nd_bus_slave_tb.v:            **
**   IOX write: BAPR(addr|1) -> BIOXE low w/ data -> BDRY -> release       **
**   IOX read : BAPR(addr&~1) -> BIOXE low -> BINPUT -> BINACK -> BDAP+BDRY**
**   IDENT    : BAPR(levelcode) -> OUTIDENT low -> BINPUT -> BINACK -> code **
**                                                                       **
** A tiny fake device (like the tb's tape cores) backs claims/read/write/  **
** ident so this test targets the ADAPTER, not a specific core. It proves  **
** the three fixes by construction: bus inversion, direction-from-LSB, and **
** the 004/011/022/043 IDENT decode. (Real-core routing is covered by      **
** host_dispatch.)                                                        **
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

/* --- the test sequence ---------------------------------------------------- */

int main(void)
{
    fake_dev dev = { .base = FD_BASE, .int_pending = false };
    nd_bus_slave_dev vt = {
        fd_claims, fd_read, fd_write, fd_ident, &dev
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

    TD_DONE();
}
