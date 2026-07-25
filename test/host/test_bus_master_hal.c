/**************************************************************************
** HOST TEST - nd_bus_master_hal.c: DMA HAL over the real bus master      **
**                                                                       **
** Drives the nd_bus_hal that a device's nd_dma_engine would use, exactly **
** as the engine does (dma_start once, then dma_poll each tick), and       **
** verifies each word traverses the FULL nd_bus_master request/grant/data **
** handshake into the shared nd_ndmem window. This is the pin-free proof   **
** that nd_bus_master is wired into a real DMA path (not dead code).       **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>

#include "td_test.h"
#include "nd_bus_master_hal.h"
#include "nd_ndmem.h"
#include "nd_bus_hal.h"

/* Move one word exactly as nd_dma_engine does: start, then poll to completion. */
static bool hal_xfer(const nd_bus_hal *hal, uint32_t addr, bool is_write,
                     uint16_t wdata, uint16_t *rdata, bool *err)
{
    int guard;
    CHECK(hal->dma_start(NULL, addr, is_write, wdata), "dma_start accepted");
    for (guard = 0; guard < 8192; guard++)
        if (hal->dma_poll(NULL, rdata, err))
            return true;
    return false;   /* never completed (should not happen: master times out) */
}

int main(void)
{
    const nd_bus_hal *hal;
    uint16_t rd;
    bool     err, ok;
    int      i;

    nd_ndmem_init();
    nd_bus_master_hal_init();
    hal = nd_bus_master_hal_get();

    CHECK(!hal->dma_busy(NULL), "idle after init");

    /* 1: WRITE a word through the master; it must land in nd_ndmem. */
    err = true;
    ok  = hal_xfer(hal, 0x0100, /*is_write=*/true, 0xBEEF, NULL, &err);
    CHECK(ok, "write transfer completed");
    CHECK(!err, "write no bus error");
    CHECK_EQ(nd_ndmem_read(0x0100), 0xBEEF, "written word is in nd_ndmem");
    CHECK(!hal->dma_busy(NULL), "idle again after write");

    /* 2: READ it back through the master; rdata must match. */
    rd = 0; err = true;
    ok = hal_xfer(hal, 0x0100, /*is_write=*/false, 0, &rd, &err);
    CHECK(ok, "read transfer completed");
    CHECK(!err, "read no bus error");
    CHECK_EQ(rd, 0xBEEF, "read returns the written word");

    /* 3: a short block - back-to-back words via re-requests (the engine loop). */
    for (i = 0; i < 8; i++)
        hal_xfer(hal, 0x0200 + (uint32_t)i, true, (uint16_t)(0xA000 + i), NULL, NULL);
    for (i = 0; i < 8; i++)
    {
        rd = 0;
        hal_xfer(hal, 0x0200 + (uint32_t)i, false, 0, &rd, NULL);
        CHECK_EQ(rd, (uint16_t)(0xA000 + i), "block word round-trips through the master");
    }

    /* 4: a word the console harness poked directly into nd_ndmem is visible to a
     *    master READ (proves the DMA target IS the shared window). */
    nd_ndmem_write(0x0400, 0x1234);
    rd = 0;
    hal_xfer(hal, 0x0400, false, 0, &rd, NULL);
    CHECK_EQ(rd, 0x1234, "master read sees a harness-poked word (shared memory)");

    TD_DONE();
}
