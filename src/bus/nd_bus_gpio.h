/**************************************************************************
** ND BUS GPIO BACKEND - the real-pins side of nd_bus_transport (Phase E) **
**                                                                        **
** Implements the SAME sample()/drive() seam as nd_bus_virtual, but over   **
** the physical ND-100 bus via the RP2350 GPIO + the 74LVC574 latch /      **
** 74LVT16245B driver front-end (see docs/BUS-INTERFACE-HW.md and        **
** nd_bus_pins.h). Nothing ABOVE the seam (nd_devices dispatch, the device  **
** cores) changes - only which transport the bus loop is handed.           **
**                                                                        **
** ============================ STATUS ================================== **
** SCAFFOLD, UNVALIDATED ON HARDWARE. No ND-bus pin is wired yet. This is  **
** the BIT-BANGED first implementation the doc calls out as the pre-PIO    **
** step ("Why PIO Can Replace Hardware Latches" is the OPTIMISATION; this   **
** proves SEQUENCING first, on a slow-clocked exerciser / Tang-20K rig).   **
** Mechanical parts (GPIO init, 3-chunk BD read/write, BINT/daisy/OE       **
** control) are transcribed from the doc's Read/Write Sequences and are    **
** believed correct; the IDENT-capture and DMA-master timing are left as   **
** explicit TODOs because they depend on daisy-chain timing that MUST be   **
** validated on real silicon (never assume - see project rules).           **
** ===================================================================== **
**                                                                        **
** Gated by the CMake option NDM_ENABLE_BUSGPIO (default OFF): the default **
** firmware build does not include this file, so it cannot affect the      **
** working virtual-harness build until deliberately enabled for bring-up.  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef ND_BUS_GPIO_H
#define ND_BUS_GPIO_H

#include "nd_bus_slave.h"
#include "nd_bus_hal.h"            /* the DMA seam a device core drives */

#ifdef __cplusplus
extern "C" {
#endif

/** Configure every ND-bus GPIO to its SAFE power-on state (all bus drivers
 *  off, interrupts released, daisy chain passing through, latches inactive)
 *  and prepare the backend. Call once before the bus loop starts. Safe to call
 *  even with nothing wired - it only sets local GPIO. */
void nd_bus_gpio_init(void);

/**
 * Run ONE ND-100 bus step over the real pins: sample the bus signal lines,
 * advance the verified nd_bus_slave handshake state machine against `dev` (the
 * device layer, e.g. nd_devices_bus_slave_dev()), and drive the resulting
 * response back onto the pins.
 *
 * REPLACES the old sample()/drive() transport: the real ND handshake is
 * multi-edge and fetches read data mid-cycle (at BINACK), so the decode CANNOT
 * be split into "sample a whole cycle, dispatch outside, drive later". The
 * classification/response logic is now nd_bus_slave (the byte-verified port of
 * NDBus.cpp / ND_BUS_SLAVE.v); this function is only the pin plumbing around it.
 *
 * Call once per bus-loop iteration. `dev` must be stable across calls.
 */
void nd_bus_gpio_poll(const nd_bus_slave_dev *dev);

/* ---- interrupt lines (called from the bus loop when int state changes) ---- *
 * LATCHED, not per-GPIO: the backend keeps a 4-bit mask (bit n = level 10+n),
 * writes it onto DBUS and pulses LE_INT into the 4th 74LVC574; the latch drives
 * BINT10..13 through the N-MOSFETs Q6-Q9, open drain (assert = bus line
 * pulled low; release = MOSFET off, bus pull-up wins). Levels outside 10..13
 * are ignored.
 *
 * This only RECORDS the wish; nd_bus_gpio_poll() puts it on the bus:
 *   assert  - poll 1 blocks the IDENT chain (NDB_PIN_OE_DAISY_IDENT), poll 2
 *             sees the block in place and asserts the line. Later if a search
 *             is passing through just then.
 *   release - the line is released on the next poll; the chain opens again
 *             when no line is asserted any more.
 * While a line is asserted LOKI answers an IDENT search for that level and
 * passes on every other search (nd_bus_ident_gate.h has the rules). */
void nd_bus_gpio_set_int(uint16_t level, bool assert);

/* Gate the interrupt latch outputs via /OE_INT (NDB_PIN_OE_INT, GPIO40).
 * false = latch outputs Hi-Z -> ALL BINT10..13 released at once (mask kept);
 * true  = latched mask drives the bus. nd_bus_gpio_init() leaves it enabled,
 * after first flushing an all-released mask (the latch powers up random). */
void nd_bus_gpio_int_outputs(bool enable);

/* ---- DMA: memory access as bus master ------------------------------------ *
 * The nd_bus_hal (dma_start / dma_poll / dma_busy / ticks) to hand to a
 * device's DMA engine. One word per dma_start; the bus work is done by
 * nd_bus_gpio_poll(), so keep polling: dma_poll() only reports.
 *
 * What a word does on the pins:
 *   1. the grant chain is blocked, then BREQ~ is asserted
 *   2. the grant that follows a BMEM~ edge after that is ours (any other
 *      grant is passed on to the next slot and BREQ~ is taken back for it)
 *   3. address on BD0-23 with BAPR~, BINPUT~ low for a memory write
 *   4. write: data on BD, then BDAP~. read: BD released, then BDAP~
 *   5. memory answers with BDRY~; for a read the word is taken off BD then
 *      (CAPTURE strobe on the input latches) while BDAP~ is still low
 *   6. BDAP~ released, wait for BDRY~ to go high, done
 * dma_poll() reports an error if BERROR~ was seen during the cycle (the
 * CPU's bus timeout) or if a granted cycle never ended. BERROR~ is a pulse
 * of 50-76 ns: it is taken from the pin's edge latch in the RP2350, not
 * sampled, and it ends the cycle at once - the CPU has taken the bus back.
 * Waiting for a grant is never an error. While the master waits, IOX and IDENT cycles addressed
 * to us are still answered; the bus arbiter keeps the two apart.
 * Rules for request and grant: nd_bus_grant_gate.h. */
const nd_bus_hal *nd_bus_gpio_dma_hal(void);

/* ---- counters ------------------------------------------------------------ *
 * Bus errors seen by the backend since nd_bus_gpio_init(). */
typedef struct nd_bus_gpio_stats
{
    uint32_t dma_berror;    /* DMA words ended by BERROR~ (the CPU's bus timeout)   */
    uint32_t dma_stuck;     /* DMA words given up: granted, no BDRY~, no BERROR~    */
    uint32_t slave_berror;  /* IOX/IDENT cycles to us during which BERROR~ came:    *
                             * we answered too slowly for the CPU                   */
    uint32_t master_clears;   /* BMCL~ seen: bus state and devices reset            */
    uint32_t mcl_dma_dropped; /* DMA words dropped by a master clear                */
} nd_bus_gpio_stats;

void nd_bus_gpio_get_stats(nd_bus_gpio_stats *out);

/* ---- master clear (BMCL~), see nd_master_clear.h ------------------------- *
 * The poll looks at BMCL~ (level, and the pad's edge latch for a short
 * pulse) before anything else. On a new one: every driver released, BREQ~
 * off, mask 0 into U16, both chains open, slave/arbiter/gates/DMA master
 * back to their start, the DMA word in flight DROPPED (no completion: the
 * caller resets the DMA engine). While BMCL~ is held the poll does nothing.
 * take: true once per master clear - run nd_devices_master_clear() then.
 * held: BMCL~ still asserted - do not tick the devices. */
bool nd_bus_gpio_take_master_clear(void);
bool nd_bus_gpio_master_clear_held(void);

#ifdef __cplusplus
}
#endif

#endif /* ND_BUS_GPIO_H */
