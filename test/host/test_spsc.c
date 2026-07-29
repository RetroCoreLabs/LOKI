/**************************************************************************
** HOST TEST - nd_spsc.h lock-free single-producer/single-consumer ring   **
**                                                                       **
** nd_spsc is THE cross-core transport for the whole harness, and it is    **
** header-only pure logic - the only hardware touch is __dmb(), collapsed  **
** to a compiler barrier by the host shim. So the free-running-counter     **
** empty/full/wrap arithmetic (the subtle part - see the header's long     **
** comment) is fully host-testable here, single-threaded and              **
** deterministic. This is the reference for "a firmware .c compiles and    **
** runs on the host through the shim, unchanged".                         **
***************************************************************************/
#include <stdint.h>
#include <string.h>

#include "td_test.h"
#include "nd_spsc.h"

/* Drive one ring of 4 uint32 slots through its whole lifecycle. */
static void test_basic_add_remove(void)
{
    uint32_t storage[4];
    nd_spsc  q;
    uint32_t v;

    nd_spsc_init(&q, storage, sizeof(uint32_t), 4);

    CHECK_EQ(nd_spsc_level(&q), 0, "fresh ring is empty");
    CHECK(!nd_spsc_try_remove(&q, &v), "remove on empty returns false");

    v = 0x11u;
    CHECK(nd_spsc_try_add(&q, &v), "add into empty ring");
    CHECK_EQ(nd_spsc_level(&q), 1, "level 1 after one add");

    v = 0;
    CHECK(nd_spsc_try_remove(&q, &v), "remove the one element");
    CHECK_EQ(v, 0x11u, "value round-trips");
    CHECK_EQ(nd_spsc_level(&q), 0, "empty again");
}

/* Fill to capacity, prove full is rejected, then drain in FIFO order. */
static void test_full_and_fifo(void)
{
    uint32_t storage[4];
    nd_spsc  q;
    uint32_t v;
    int      i;

    nd_spsc_init(&q, storage, sizeof(uint32_t), 4);

    for (i = 0; i < 4; i++) {
        v = (uint32_t)(0x100 + i);
        CHECK(nd_spsc_try_add(&q, &v), "add up to capacity");
    }
    CHECK_EQ(nd_spsc_level(&q), 4, "level == capacity when full");

    v = 0xDEAD;
    CHECK(!nd_spsc_try_add(&q, &v), "add on a full ring is rejected");
    CHECK_EQ(nd_spsc_level(&q), 4, "rejected add did not change level");

    for (i = 0; i < 4; i++) {
        CHECK(nd_spsc_try_remove(&q, &v), "drain full ring");
        CHECK_EQ(v, (uint32_t)(0x100 + i), "FIFO order preserved");
    }
    CHECK(!nd_spsc_try_remove(&q, &v), "empty after full drain");
}

/* Interleave add/remove many times so the free-running counters wrap the
 * slot index repeatedly (capacity-1 mask) without ever falsely reading
 * empty-as-full or vice versa. */
static void test_wrap_around(void)
{
    uint32_t storage[4];
    nd_spsc  q;
    uint32_t v;
    int      i;

    nd_spsc_init(&q, storage, sizeof(uint32_t), 4);

    for (i = 0; i < 1000; i++) {
        v = (uint32_t)i;
        CHECK(nd_spsc_try_add(&q, &v), "steady-state add");
        CHECK(nd_spsc_try_remove(&q, &v), "steady-state remove");
        CHECK_EQ(v, (uint32_t)i, "value survives the wrap");
        CHECK_EQ(nd_spsc_level(&q), 0, "back to empty each iteration");
    }
}

/* The header's CENTRAL claim is that head/tail are free-running 32-bit counters
 * whose only wrap is at 2^32, so (head-tail) unsigned arithmetic stays correct
 * and head==tail is unambiguously "empty" even at a wrapped value. That boundary
 * is unreachable by iteration in finite test time, so we SEED the counters right
 * before 2^32 and drive a fill/drain straddling the wrap. Writing head/tail
 * directly is legitimate here: this test IS the golden model for those fields,
 * and the header documents them as plain free-running counters. */
static void test_counter_wrap_at_2p32(void)
{
    uint32_t storage[4];
    nd_spsc  q;
    uint32_t v;
    int      i;

    nd_spsc_init(&q, storage, sizeof(uint32_t), 4);
    q.head = 0xFFFFFFFEu;             /* two adds from the 2^32 wrap */
    q.tail = 0xFFFFFFFEu;

    CHECK_EQ(nd_spsc_level(&q), 0, "empty when head==tail at a pre-wrap value");

    /* Fill across the boundary: head runs FFFFFFFE, FFFFFFFF, 0, 1 -> 2. */
    for (i = 0; i < 4; i++) {
        v = (uint32_t)(0x900 + i);
        CHECK(nd_spsc_try_add(&q, &v), "add straddling the 2^32 wrap");
    }
    /* level = (0x00000002 - 0xFFFFFFFE) = 4 by unsigned wrap - NOT a huge number. */
    CHECK_EQ(nd_spsc_level(&q), 4, "full detected via unsigned (head-tail) across wrap");

    v = 0xBEEF;
    CHECK(!nd_spsc_try_add(&q, &v), "full still rejects when counters straddle wrap");

    /* Drain: FIFO order must survive the head/tail passing through 0. */
    for (i = 0; i < 4; i++) {
        CHECK(nd_spsc_try_remove(&q, &v), "drain across the wrap");
        CHECK_EQ(v, (uint32_t)(0x900 + i), "FIFO order preserved across 2^32 wrap");
    }
    CHECK_EQ(nd_spsc_level(&q), 0, "empty again with both counters past the wrap");
    CHECK(!nd_spsc_try_remove(&q, &v), "remove on empty post-wrap returns false");
}

int main(void)
{
    test_basic_add_remove();
    test_full_and_fifo();
    test_wrap_around();
    test_counter_wrap_at_2p32();
    TD_DONE();
}
