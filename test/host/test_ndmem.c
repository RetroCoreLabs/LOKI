/**************************************************************************
** HOST TEST - nd_ndmem.c virtual ND memory + its DMA HAL                 **
**                                                                       **
** nd_ndmem.c is the "other side" of a DMA transfer in the virtual        **
** harness: a word-addressed RAM window plus the nd_bus_hal              **
** start/poll/busy handshake that nd_dma_engine drives one word per tick.  **
** All pure state - the only pico dependency is time_us_64() (the shim).   **
** So the bounds behaviour and the two-phase (start -> later poll) DMA     **
** contract are host-testable end to end here.                            **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>

#include "td_test.h"
#include "nd_ndmem.h"

/* Plain word read/write + the "out of range read = 0, write ignored" rule. */
static void test_memory_model(void)
{
    nd_ndmem_init();

    CHECK_EQ(nd_ndmem_read(0), 0, "zeroed after init");
    CHECK_EQ(nd_ndmem_read(ND_NDMEM_WORDS - 1), 0, "last word zeroed");

    nd_ndmem_write(0x10, 0xBEEF);
    CHECK_EQ(nd_ndmem_read(0x10), 0xBEEF, "word round-trips");

    /* Out of range: read returns 0, write is silently ignored (no OOB store). */
    CHECK_EQ(nd_ndmem_read(ND_NDMEM_WORDS), 0, "OOB read returns 0");
    nd_ndmem_write(ND_NDMEM_WORDS + 5, 0x1234);   /* must not crash / corrupt  */
    CHECK_EQ(nd_ndmem_read(0x10), 0xBEEF, "OOB write did not disturb memory");
}

/* The DMA HAL contract: start latches, busy goes true, poll completes ONCE
 * on a later call and returns the word (read) or has stored it (write). */
static void test_dma_read(void)
{
    const nd_bus_hal *hal = nd_ndmem_dma_hal();
    uint16_t rdata = 0;
    bool     err   = true;

    nd_ndmem_init();
    nd_ndmem_write(0x40, 0x5AA5);

    CHECK(!hal->dma_busy(NULL), "idle before start");
    CHECK(hal->dma_start(NULL, 0x40, /*is_write=*/false, 0), "read start accepted");
    CHECK(hal->dma_busy(NULL), "busy between start and poll");

    /* A second start while busy must be rejected (engine serialises the bus). */
    CHECK(!hal->dma_start(NULL, 0x41, false, 0), "start while busy rejected");

    CHECK(hal->dma_poll(NULL, &rdata, &err), "poll acks the transfer");
    CHECK_EQ(rdata, 0x5AA5, "poll returns the read word");
    CHECK(!err, "in-range read has no error");
    CHECK(!hal->dma_busy(NULL), "idle again after ack");
    CHECK(!hal->dma_poll(NULL, &rdata, &err), "second poll has nothing to ack");
}

static void test_dma_write_and_error(void)
{
    const nd_bus_hal *hal = nd_ndmem_dma_hal();
    uint16_t rdata = 0;
    bool     err   = false;

    nd_ndmem_init();

    /* Write path: start stores, poll acks. */
    CHECK(hal->dma_start(NULL, 0x60, /*is_write=*/true, 0x0F0F), "write start accepted");
    CHECK(hal->dma_poll(NULL, NULL, &err), "write poll acks");
    CHECK(!err, "in-range write has no error");
    CHECK_EQ(nd_ndmem_read(0x60), 0x0F0F, "word landed in memory");

    /* Out-of-range access flags a DMA error ("no memory contact"). */
    CHECK(hal->dma_start(NULL, ND_NDMEM_WORDS + 1, false, 0), "OOB start accepted");
    CHECK(hal->dma_poll(NULL, &rdata, &err), "OOB poll acks");
    CHECK(err, "OOB access flags a DMA error");
}

/* Two things the tests above leave open: the EXACT DMA bounds edge (a >= vs >
 * off-by-one would survive an OOB test that uses WORDS+1), and that the error
 * flag is PER-TRANSFER, not sticky (a `g_err |= ...` slip would leak one OOB
 * error into every later transfer). Pin both. */
static void test_dma_bounds_edge_and_err_reset(void)
{
    const nd_bus_hal *hal = nd_ndmem_dma_hal();
    uint16_t rdata = 0;
    bool     err   = false;

    nd_ndmem_init();

    /* Last VALID word: address == WORDS-1 must NOT error. */
    CHECK(hal->dma_start(NULL, ND_NDMEM_WORDS - 1, /*is_write=*/false, 0),
          "start at last valid word accepted");
    CHECK(hal->dma_poll(NULL, &rdata, &err), "poll acks last-valid read");
    CHECK(!err, "last valid word (WORDS-1) does NOT flag error");

    /* First INVALID word: address == WORDS must error (boundary of the >=). */
    err = false;
    CHECK(hal->dma_start(NULL, ND_NDMEM_WORDS, false, 0), "start at first OOB word accepted");
    CHECK(hal->dma_poll(NULL, &rdata, &err), "poll acks first-OOB read");
    CHECK(err, "first invalid word (WORDS) flags error - >= boundary is exact");

    /* An OOB WRITE also errors and must not corrupt in-range memory. */
    err = false;
    nd_ndmem_write(0x20, 0x7777);
    CHECK(hal->dma_start(NULL, ND_NDMEM_WORDS + 3, /*is_write=*/true, 0xFFFF),
          "OOB write start accepted");
    CHECK(hal->dma_poll(NULL, NULL, &err), "OOB write poll acks");
    CHECK(err, "OOB write flags error");
    CHECK_EQ(nd_ndmem_read(0x20), 0x7777, "OOB write left in-range memory intact");

    /* NOW an in-range transfer: the error flag must clear (not be sticky). */
    err = true;
    CHECK(hal->dma_start(NULL, 0x20, false, 0), "in-range read after OOB accepted");
    CHECK(hal->dma_poll(NULL, &rdata, &err), "in-range poll acks");
    CHECK(!err, "error flag is per-transfer - cleared after a prior OOB error");
    CHECK_EQ(rdata, 0x7777, "in-range read still returns the right word");
}

int main(void)
{
    test_memory_model();
    test_dma_read();
    test_dma_write_and_error();
    test_dma_bounds_edge_and_err_reset();
    TD_DONE();
}
