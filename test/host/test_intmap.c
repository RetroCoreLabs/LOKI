/**************************************************************************
** HOST TEST - nd_intmap.c: interrupt_bits -> logger sum / lowest level    **
**                                                                        **
** Pins the ND program-level packing the core-1 bus loop feeds to the      **
** bus-debug IRQ event: interrupt_bits carry "bit N = level N" for levels   **
** 10..13; the logger wants a 4-bit sum (level 10 -> bit 0 .. level 13 ->   **
** bit 3) plus the LOWEST asserted level. Every expected value below is     **
** worked out by hand, not by re-running the mapping, so this is a genuine  **
** check of the bit positions and the "lowest wins" order, not a tautology. **
***************************************************************************/
#include <stdint.h>

#include "td_test.h"
#include "nd_intmap.h"

int main(void)
{
    /* --- sum: each single level maps to exactly one output bit ---------- */
    CHECK_EQ(nd_intmap_sum(0u),            0u, "no levels -> sum 0");
    CHECK_EQ(nd_intmap_sum(1u << 10), 1u << 0, "level 10 -> bit 0");
    CHECK_EQ(nd_intmap_sum(1u << 11), 1u << 1, "level 11 -> bit 1");
    CHECK_EQ(nd_intmap_sum(1u << 12), 1u << 2, "level 12 -> bit 2");
    CHECK_EQ(nd_intmap_sum(1u << 13), 1u << 3, "level 13 -> bit 3");

    /* Two levels together -> both bits set. 10+13 -> 0b1001 = 0x9. */
    CHECK_EQ(nd_intmap_sum((1u << 10) | (1u << 13)), 0x9u,
             "levels 10+13 -> bits 0|3 = 0x9");
    /* All four -> 0b1111 = 0xF. */
    CHECK_EQ(nd_intmap_sum((1u << 10) | (1u << 11) | (1u << 12) | (1u << 13)),
             0xFu, "all four levels -> 0xF");

    /* Bits OUTSIDE 10..13 must be ignored - nothing below level 10 or above
     * level 13 is an interrupt source here. Set every low bit and level 14/15;
     * only the level-12 bit inside the window may survive. */
    CHECK_EQ(nd_intmap_sum(0x03FFu),        0u,
             "bits 0..9 ignored (none in the 10..13 window)");
    CHECK_EQ(nd_intmap_sum((1u << 12) | (1u << 14) | (1u << 15) | 0x00FFu),
             1u << 2, "levels 14/15 and low bits ignored, only level 12 counts");

    /* --- lowest level: numerically smallest asserted level wins --------- */
    CHECK_EQ(nd_intmap_lowest_level(0u),          0u, "no levels -> 0 sentinel");
    CHECK_EQ(nd_intmap_lowest_level(1u << 10),   10u, "only level 10 -> 10");
    CHECK_EQ(nd_intmap_lowest_level(1u << 13),   13u, "only level 13 -> 13");
    /* 11+13 asserted -> lowest is 11. */
    CHECK_EQ(nd_intmap_lowest_level((1u << 11) | (1u << 13)), 11u,
             "levels 11+13 -> lowest 11");
    /* All four -> lowest is 10. */
    CHECK_EQ(nd_intmap_lowest_level((1u << 10) | (1u << 11) |
                                    (1u << 12) | (1u << 13)), 10u,
             "all four -> lowest 10");
    /* Only out-of-window bits set -> still the 0 sentinel. */
    CHECK_EQ(nd_intmap_lowest_level((1u << 9) | (1u << 14)), 0u,
             "out-of-window bits -> 0 sentinel");

    TD_DONE();
}
