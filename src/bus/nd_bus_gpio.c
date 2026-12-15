/**************************************************************************
** ND BUS GPIO BACKEND - see nd_bus_gpio.h. BIT-BANGED, UNVALIDATED.      **
**                                                                        **
** Mechanical primitives (GPIO init, 3-chunk BD read/write, BINT/daisy/OE **
** control) are transcribed from docs/ARCHITECTURE.md "Read Sequence" /  **
** "Write Sequence" / "Bus Drive Enable Control" and nd_bus_pins.h. The    **
** sample() protocol DECODE and drive() IDENT/DMA paths are staged for     **
** hardware bring-up (marked TODO(hw)) - they depend on daisy-chain + phase **
** timing that must be verified on the Tang-20K rig, not assumed.          **
**                                                                        **
** Bring-up order (matches the doc's validation ladder):                  **
**   1. sniff  - init pins, read triggers, NO driving. Prove capture.      **
**   2. IOX rd - drive() data-out path (this file has it). Prove we answer.**
**   3. IOX wr - sample() write-data decode.                               **
**   4. IDENT  - daisy capture + ident drive.                             **
**   5. DMA    - bus-master cycles: nd_bus_gpio_dma_hal(), opt-in with     **
**               NDM_DMA_VIA_PINS (SM3 in the PIO version).                **
** Later: replace the bit-bang with the PIO SMs (SM_SIGNAL/ADDR/DATA) for  **
** timing; the seam and everything above it stay identical.                **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include "nd_bus_gpio.h"

#if NDM_ENABLE_BUSGPIO

#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/structs/io_bank0.h"   /* the raw edge bits: BERROR latch */

#include "nd_bus_pins.h"
#include "nd_bus_arbiter.h"        /* ownership interlock: no drive without the bus */
#include "nd_bus_ident_gate.h"     /* IDENT chain: block or pass, never both        */
#include "nd_bus_grant_gate.h"     /* DMA grant chain: take or pass, never both     */
#include "nd_intmap.h"             /* interrupt_bits (bit N = level N) -> 4-bit mask */
#include "nd_bus_master.h"         /* the DMA master: request, grant, address, data  */

/* --- low-level pin helpers --------------------------------------------- *
 * DBUS (GPIO12..19) is bidirectional: INPUT while reading an input latch,
 * OUTPUT while loading an output latch. It idles as INPUT (high-Z) so it never
 * fights the bus. */

static inline void dbus_dir_in(void)
{
    unsigned g;
    for (g = NDB_PIN_DBUS_BASE; g < NDB_PIN_DBUS_BASE + NDB_PIN_DBUS_COUNT; g++)
        gpio_set_dir(g, GPIO_IN);
}

static inline void dbus_dir_out(void)
{
    unsigned g;
    for (g = NDB_PIN_DBUS_BASE; g < NDB_PIN_DBUS_BASE + NDB_PIN_DBUS_COUNT; g++)
        gpio_set_dir(g, GPIO_OUT);
}

static inline uint8_t dbus_read(void)
{
    return (uint8_t)((gpio_get_all() >> NDB_PIN_DBUS_BASE) & 0xFFu);
}

static inline void dbus_put(uint8_t b)
{
    gpio_put_masked(NDB_DBUS_MASK, ((uint32_t)b) << NDB_PIN_DBUS_BASE);
}

/* Read the 24-bit BD value the input latches captured on the last /BAPR edge.
 * Only ONE input latch is /OE-enabled at a time, so the shared DBUS never has
 * two drivers (doc "Read Sequence" phase 2). Short settle waits stand in for
 * the ~3-5 ns latch propagation - generous here since this is the slow path. */
static uint32_t __not_in_flash_func(bd_read24)(void)
{
    uint8_t b0, b1, b2;

    dbus_dir_in();

    gpio_put(NDB_PIN_OE_IN_0, 0); busy_wait_us(1); b0 = dbus_read(); gpio_put(NDB_PIN_OE_IN_0, 1);
    gpio_put(NDB_PIN_OE_IN_1, 0); busy_wait_us(1); b1 = dbus_read(); gpio_put(NDB_PIN_OE_IN_1, 1);
    gpio_put(NDB_PIN_OE_IN_2, 0); busy_wait_us(1); b2 = dbus_read(); gpio_put(NDB_PIN_OE_IN_2, 1);

    return ((uint32_t)b2 << 16) | ((uint32_t)b1 << 8) | (uint32_t)b0;
}

/* Load the 3 output latches with a 24-bit value, then ENABLE the bus drivers.
 * TODO(hw): confirm the LE_OUT edge polarity on real 74LVC574 (this pulses
 * LOW->HIGH->LOW, capturing on the rising edge; the doc writes "HIGH-LOW"). */
static void __not_in_flash_func(bd_drive24)(uint32_t v)
{
    dbus_dir_out();

    dbus_put((uint8_t)(v & 0xFFu));
    gpio_put(NDB_PIN_LE_OUT_0, 1); gpio_put(NDB_PIN_LE_OUT_0, 0);
    dbus_put((uint8_t)((v >> 8) & 0xFFu));
    gpio_put(NDB_PIN_LE_OUT_1, 1); gpio_put(NDB_PIN_LE_OUT_1, 0);
    dbus_put((uint8_t)((v >> 16) & 0xFFu));
    gpio_put(NDB_PIN_LE_OUT_2, 1); gpio_put(NDB_PIN_LE_OUT_2, 0);

    dbus_dir_in();                    /* data now held in the latches; free DBUS */
    gpio_put(NDB_PIN_BD_OE_BUS, 0);   /* /BD_OE_BUS LOW = 74LVT245 drives the bus */
}

/* Release the bus (drivers high-Z). Pull-up restores /BD_OE_BUS HIGH anyway. */
static void __not_in_flash_func(bd_release)(void)
{
    gpio_put(NDB_PIN_BD_OE_BUS, 1);
}

/* Every bus input reaches its GPIO through a 74LVC14 Schmitt INVERTER (U10/U11).
 * The bus lines are active LOW, so at the GPIO: 1 = asserted, 0 = released. */
static inline bool trig_active(unsigned pin) { return gpio_get(pin) != 0; }

/* --- BERROR~: a hardware latch, not a sample ----------------------------- *
 * BERROR~ is a pulse of 50-76 ns (the CPU's bus timeout). No poll catches
 * that. The RP2350 does: every GPIO has an edge detector whose result is
 * kept in the RAW interrupt register (IO_BANK0 INTR) until it is cleared by
 * writing a 1 to it - whether or not any interrupt is enabled. No interrupt
 * is enabled here; the bit is only read and cleared.
 *   - the pin is behind the 74LVC14 inverter, so BERROR~ falling on the bus
 *     is a RISING edge at the pin: GPIO_IRQ_EDGE_RISE;
 *   - cleared when a cycle of ours begins, read while it runs and when it
 *     ends. This is the flip-flop ND's 3207 has: set by any BERROR~ during
 *     the card's own DMA cycle, cleared by the card.
 * Nobody else may acknowledge this event for this pin. The SDK's shared
 * GPIO interrupt handler only acknowledges events that are ENABLED, and
 * none is enabled for this pin, so it leaves the bit alone. */
#define BERROR_INTR_WORD   (NDB_PIN_BERROR_IN / 8u)
#define BERROR_INTR_BIT    ((uint32_t)GPIO_IRQ_EDGE_RISE << (4u * (NDB_PIN_BERROR_IN % 8u)))

static inline void berror_latch_clear(void)
{
    gpio_acknowledge_irq(NDB_PIN_BERROR_IN, GPIO_IRQ_EDGE_RISE);
}

/* A BERROR~ since the last clear - or BERROR~ low right now (it may have
 * been low already when the latch was cleared: then there is no new edge). */
static inline bool berror_latch_seen(void)
{
    return ((io_bank0_hw->intr[BERROR_INTR_WORD] & BERROR_INTR_BIT) != 0u) ||
           (gpio_get(NDB_PIN_BERROR_IN) != 0);
}

/* --- BMCL~ (master clear): the same pad latch ---------------------------- *
 * Master clear may be a short pulse too (the panel's MCL, IOC bit 5); the
 * level alone could miss it between two polls. Rising edge at the pin =
 * BMCL~ falling on the bus. See nd_master_clear.h for what is cleared. */
#define BMCL_INTR_WORD   (NDB_PIN_BMCL_IN / 8u)
#define BMCL_INTR_BIT    ((uint32_t)GPIO_IRQ_EDGE_RISE << (4u * (NDB_PIN_BMCL_IN % 8u)))

/* BMCL~ since the last call (read, then cleared). */
static inline bool bmcl_latch_take(void)
{
    if ((io_bank0_hw->intr[BMCL_INTR_WORD] & BMCL_INTR_BIT) == 0u)
        return false;
    gpio_acknowledge_irq(NDB_PIN_BMCL_IN, GPIO_IRQ_EDGE_RISE);
    return true;
}

static nd_bus_gpio_stats g_stats;
static bool              g_slave_was_busy = false;   /* a cycle of ours last poll */
static bool              g_mcl_held  = false;        /* BMCL~ asserted at the last look */
static bool              g_mcl_taken = false;        /* a master clear not yet taken    */

void nd_bus_gpio_get_stats(nd_bus_gpio_stats *out)
{
    if (out != NULL)
        *out = g_stats;
}

/* --- interrupt lines: LATCHED via LE_INT, gated by /OE_INT -------------- *
 * The 4 BINT levels are not dedicated GPIO. We keep the mask here (bit n = level
 * 10+n asserted), write it onto DBUS and pulse LE_INT to capture it into the 4th
 * 74LVC574 (U16); that latch drives BINT10..13 through the N-MOSFETs Q6-Q9
 * (DMG1012T, open drain): Qn = 1 -> BINT(10+n) pulled LOW = asserted. See the
 * DBUS interrupt/config-latch byte in docs/PIO-BUS-ENGINE.md (was PIO-BUS-ARBITER.md) sec 2a.
 *
 * /OE_INT (NDB_PIN_OE_INT, GPIO40) gates the latch OUTPUTS. A 74LVC574 powers
 * up with undefined contents, so the board holds /OE_INT HIGH (10k pull-up R11)
 * -> outputs Hi-Z -> 10k pull-downs (R17-R20) -> MOSFETs off -> every BINT line
 * released. Init therefore flushes mask 0 FIRST and only then enables the
 * outputs. See docs/HARDWARE.md "Design changes" (2026-11-28).
 *
 * TWO masks. g_int_want is what the firmware asked for (nd_bus_gpio_set_int).
 * g_int_mask is what is in the latch, i.e. on the bus. The IDENT chain gate
 * (nd_bus_ident_gate) moves a line from the first to the second only after the
 * IDENT chain is blocked: "block before asserting". Only nd_bus_gpio_poll()
 * writes the latch, so a flush can never race the BD-drive path on the DBUS. */
static uint8_t g_int_want = 0u;         /* interrupt mask the firmware wants       */
static uint8_t g_int_mask = 0u;         /* interrupt mask in the latch = on the bus */

/* IDENT chain gate state. g_chain_blocked mirrors NDB_PIN_OE_DAISY_IDENT. */
static nd_bus_ident_gate g_gate;
static bool              g_gate_ready    = false;
static bool              g_chain_blocked = false;
static bool              g_ident_shown   = false;  /* a search was shown to the slave last poll */

/* DMA grant chain gate state. g_grant_blocked mirrors NDB_PIN_OE_DAISY_GRANT.
 * BREQ~ is written by nd_bus_gpio_poll() only. */
static nd_bus_grant_gate g_grant_gate;
static bool              g_grant_blocked = false;

/* --- the DMA master on the real pins ------------------------------------ *
 * One nd_bus_master (the verified request/grant/address/data machine), one
 * word at a time. Device code talks to it through the nd_bus_hal returned by
 * nd_bus_gpio_dma_hal(); the bus work is done by nd_bus_gpio_poll(). */

/* A granted cycle that never ends (memory dead, bus not connected) must not
 * hold BD and BDAP~ for ever. On a real machine the CPU's bus timeout ends it
 * with BDRY~ + BERROR~ within microseconds; this is only the backstop, counted
 * in polls from the grant. Waiting FOR a grant is never timed: a controller
 * may queue behind others for as long as it takes. */
#define DMA_STUCK_POLLS  4096u

#define BD_RELEASED      0xFFFFFFu

static struct
{
    nd_bus_master master;
    bool     ready;

    /* the word in flight (dma_start .. dma_poll true) */
    bool     busy;
    bool     acked;
    bool     start_pulse;       /* dma_req to the master on the next poll      */
    uint32_t addr;
    bool     wr;
    uint16_t wdata;
    uint16_t rdata;
    bool     err;

    bool     go;                /* the arbiter let the master have the bus     */
    bool     grant_ours;        /* a grant that is ours was in at the last poll */
    bool     berror;            /* BERROR~ seen during this granted cycle      */
    uint32_t stuck_polls;       /* polls since the grant (backstop above)      */
    uint64_t polls;             /* free-running, for the HAL's ticks()         */
} g_dma;

/* Push the current mask through the LE_INT latch: drive DBUS, pulse LE_INT
 * LOW and back HIGH (U16 captures on that rising edge), then release DBUS back
 * to input so it does not fight a later read. LE_INT RESTS HIGH, like the
 * Olimex module's 2.2 k pull-up on GPIO3: a reset of the RP2350 lets the pin
 * go to where it already is, so it makes no edge and does not clock U16. */
static void __not_in_flash_func(int_latch_flush)(void)
{
    dbus_dir_out();
    dbus_put(g_int_mask);                       /* low nibble = the 4 levels */
    gpio_put(NDB_PIN_LE_INT, 0);
    gpio_put(NDB_PIN_LE_INT, 1);                /* rising edge: U16 takes the byte */
    dbus_dir_in();                              /* free the shared DBUS */
}

void nd_bus_gpio_set_int(uint16_t level, bool assert)
{
    uint8_t bit;
    if (level < 10u || level > 13u)             /* only 10..13 exist */
        return;
    bit = (uint8_t)(1u << (level - 10u));       /* level 10 -> bit0 ... 13 -> bit3 */

    /* Only record the wish. The next nd_bus_gpio_poll() blocks the IDENT chain
     * first and puts the line on the bus one poll later; a release goes out on
     * the next poll. */
    if (assert) g_int_want |= bit;
    else        g_int_want &= (uint8_t)~bit;
}

/* Gate the interrupt latch outputs. enable=false drives /OE_INT HIGH: the latch
 * outputs go Hi-Z and ALL four BINT lines are released at once, without touching
 * the stored mask (fail-safe / shutdown / bus-fault path). enable=true drives it
 * LOW so the latched mask reaches the bus again. */
void nd_bus_gpio_int_outputs(bool enable)
{
    gpio_put(NDB_PIN_OE_INT, enable ? 0 : 1);
}

/* --- init: everything to its SAFE state -------------------------------- */

/* An OUTPUT pin preset to a safe level. init_out() sets the level BEFORE
 * enabling the driver so the pin never glitches to the wrong state. */
static void init_out(unsigned pin, int level)
{
    gpio_init(pin);
    gpio_put(pin, level);
    gpio_set_dir(pin, GPIO_OUT);
}

static void init_in(unsigned pin)
{
    gpio_init(pin);
    gpio_set_dir(pin, GPIO_IN);
}

void nd_bus_gpio_init(void)
{
    unsigned g;

    /* DBUS idles as high-Z inputs. */
    for (g = NDB_PIN_DBUS_BASE; g < NDB_PIN_DBUS_BASE + NDB_PIN_DBUS_COUNT; g++)
        init_in(g);

    /* Trigger sniffs + non-critical sniffs: inputs. */
    init_in(NDB_PIN_BAPR_IN);  init_in(NDB_PIN_BIOXE_IN);
    init_in(NDB_PIN_BDAP_IN);  init_in(NDB_PIN_BDRY_IN);
    init_in(NDB_PIN_BMEM_IN);  init_in(NDB_PIN_BINACK_IN);
    init_in(NDB_PIN_BMCL_IN);  init_in(NDB_PIN_BINPUT_IN);
    init_in(NDB_PIN_INGRANT_IN); init_in(NDB_PIN_INIDENT_IN);

    /* Input-latch /OE: HIGH = latch outputs high-Z (not driving the shared DBUS). */
    init_out(NDB_PIN_OE_IN_0, 1); init_out(NDB_PIN_OE_IN_1, 1); init_out(NDB_PIN_OE_IN_2, 1);

    /* Output-latch LE: idle LOW (no capture); master /BD_OE_BUS HIGH = drivers OFF. */
    init_out(NDB_PIN_LE_OUT_0, 0); init_out(NDB_PIN_LE_OUT_1, 0); init_out(NDB_PIN_LE_OUT_2, 0);
    init_out(NDB_PIN_BD_OE_BUS, 1);

    /* Bus control drives: released (open-drain HIGH = not asserting). */
    init_out(NDB_PIN_BAPR_OUT, 1); init_out(NDB_PIN_BDRY_OUT, 1);
    init_out(NDB_PIN_BINPUT_OUT, 1); init_out(NDB_PIN_BDAP_OUT, 1);
    init_out(NDB_PIN_BREQ_OUT, 1);

    /* Interrupts. Order matters - the latch powers up with RANDOM contents:
     *   1. /OE_INT HIGH: keep the latch outputs off (matches the R11 pull-up,
     *      so the pin never glitches LOW while it becomes an output);
     *   2. LE_INT idle HIGH (its pull-up's level: no edge, no capture), mask
     *      cleared, flushed into the latch;
     *   3. only now enable the latch outputs - the bus sees "all released". */
    init_out(NDB_PIN_OE_INT, 1);
    init_out(NDB_PIN_LE_INT, 1);
    g_int_want = 0u;
    g_int_mask = 0u;
    int_latch_flush();
    nd_bus_gpio_int_outputs(true);

    /* Daisy chains: default LOW = hardware pass-through ENABLED. The poll
     * blocks the IDENT chain while an interrupt is asserted and the GRANT
     * chain while a DMA request is out (ident_chain_apply / grant_chain_apply
     * below); the two gate modules decide. */
    init_out(NDB_PIN_OE_DAISY_GRANT, 0); init_out(NDB_PIN_OE_DAISY_IDENT, 0);
    g_chain_blocked = false;
    g_gate_ready    = false;
    g_ident_shown   = false;
    g_grant_blocked = false;
    g_dma.ready     = false;    /* the master is (re)built on the next poll */
    g_dma.busy      = false;
    g_dma.acked     = false;
    g_dma.start_pulse = false;
    g_dma.go        = false;
    g_dma.grant_ours = false;
    g_dma.berror    = false;
    g_dma.stuck_polls = 0u;
    g_slave_was_busy = false;
    g_stats.dma_berror   = 0u;
    g_stats.dma_stuck    = 0u;
    g_stats.slave_berror = 0u;
    g_stats.master_clears   = 0u;
    g_stats.mcl_dma_dropped = 0u;
    init_in(NDB_PIN_BERROR_IN);
    berror_latch_clear();
    /* Forget a BMCL~ edge from before we were listening; one still held is
     * seen by its level in the first poll. */
    gpio_acknowledge_irq(NDB_PIN_BMCL_IN, GPIO_IRQ_EDGE_RISE);
    g_mcl_held  = false;
    g_mcl_taken = false;
}

/* --- the poll: pins -> nd_bus_slave -> pins ----------------------------- *
 * The classification and response logic is NO LONGER here - it is the verified
 * nd_bus_slave state machine (a port of NDBus.cpp / ND_BUS_SLAVE.v). This file
 * is now only the pin plumbing: read the raw signal levels, step the machine,
 * drive its outputs. That deletes the three decode bugs the hand-rolled version
 * had (missing bus inversion, direction-from-/BINPUT, IDENT & 0x3F). */

static nd_bus_slave   g_slave;
static bool           g_slave_ready = false;
static nd_bus_arbiter g_arb;          /* the anti-collision bus-ownership referee */

/* Put the IDENT chain where the gate wants it. U14 (74AHCT125): pin LOW =
 * BINIDENT~ passes to BOUTIDENT~, pin HIGH = blocked.
 *   - Opening is always safe: BOUTIDENT~ then follows BINIDENT~, at worst late.
 *   - Blocking while a search pulse is passing would cut that pulse short for
 *     the cards behind us. So BINIDENT~ is read again right here, and if it is
 *     low the pin is left alone until the next poll. What remains is the time
 *     between this read and the write below.
 * g_chain_blocked is fed back to the gate as "the pin at the last sample", so
 * the gate only counts a block that was really written. */
static void __not_in_flash_func(ident_chain_apply)(bool want_block)
{
    if (want_block == g_chain_blocked)
        return;
    if (want_block && trig_active(NDB_PIN_INIDENT_IN))
        return;                         /* search in flight: not now */

    gpio_put(NDB_PIN_OE_DAISY_IDENT, want_block ? 1 : 0);
    g_chain_blocked = want_block;
}

/* The same for the DMA grant chain (the other half of U14): pin LOW =
 * INGRANT~ passes to OUTGRANT~, pin HIGH = blocked. Never raised while a
 * grant is passing through. */
static void __not_in_flash_func(grant_chain_apply)(bool want_block)
{
    if (want_block == g_grant_blocked)
        return;
    if (want_block && trig_active(NDB_PIN_INGRANT_IN))
        return;                         /* grant in flight: not now */

    gpio_put(NDB_PIN_OE_DAISY_GRANT, want_block ? 1 : 0);
    g_grant_blocked = want_block;
}

/* Drive an active-low control line: level==true releases (HIGH), false asserts
 * (LOW). The bus outputs are open drain (74LVC14A U12 -> N-MOSFETs Q1-Q5), so
 * HIGH = float = released.
 * These are WIRED-OR lines (BAPR/BDRY/BINPUT/BDAP/BREQ) - we may NEVER actively
 * drive them HIGH, only release; see the wired-OR banner in nd_bus_pins.h. The
 * poll below only calls this while the arbiter says we own the bus. */
static inline void drive_ctrl_n(unsigned pin, bool level_n)
{
    gpio_put(pin, level_n ? 1 : 0);
}

/* Put one owner's lines on the bus, in an order that is safe at every
 * intermediate point:
 *   1. RELEASE the strobes that go away        (BAPR~ off before the address
 *      leaves BD; BDAP~/BDRY~ off before the data leaves BD)
 *   2. change BD                               (drive the new value or let go)
 *   3. ASSERT the strobes that come on          (BINPUT~ = direction first, then
 *      BAPR~ / BDAP~ / BDRY~: BD is valid before the strobe that announces it)
 * drive_bd false = BD drivers off. The *_n arguments are wire levels. */
static void __not_in_flash_func(apply_bus)(bool drive_bd, uint32_t bd_n,
                                           bool bapr_n, bool binput_n,
                                           bool bdap_n, bool bdry_n)
{
    if (bapr_n)   drive_ctrl_n(NDB_PIN_BAPR_OUT,   true);
    if (bdap_n)   drive_ctrl_n(NDB_PIN_BDAP_OUT,   true);
    if (bdry_n)   drive_ctrl_n(NDB_PIN_BDRY_OUT,   true);
    if (binput_n) drive_ctrl_n(NDB_PIN_BINPUT_OUT, true);

    if (drive_bd)
        bd_drive24(bd_n);
    else
        bd_release();

    if (!binput_n) drive_ctrl_n(NDB_PIN_BINPUT_OUT, false);
    if (!bapr_n)   drive_ctrl_n(NDB_PIN_BAPR_OUT,   false);
    if (!bdap_n)   drive_ctrl_n(NDB_PIN_BDAP_OUT,   false);
    if (!bdry_n)   drive_ctrl_n(NDB_PIN_BDRY_OUT,   false);
}

/* Re-clock the input latches U1-U3 with what is on BD right now: pulse the
 * CAPTURE bit of U16 (bit 5) 0 -> 1 -> 0. LATCH_CLK = BAPR_IN XOR CAPTURE
 * (U19), and BAPR~ is released in a data phase, so the leading edge of the
 * pulse is the clock edge. The interrupt mask in the same latch is written
 * back unchanged with every byte. See nd_bus_pins.h (NDB_INTLATCH_CAPTURE)
 * for the rules; the caller must still hold the data on the bus. */
static void __not_in_flash_func(capture_strobe)(void)
{
    const uint8_t mask = (uint8_t)(g_int_mask & NDB_INTLATCH_BINT_MASK);

    dbus_dir_out();
    dbus_put((uint8_t)(mask | NDB_INTLATCH_CAPTURE));
    gpio_put(NDB_PIN_LE_INT, 0);
    gpio_put(NDB_PIN_LE_INT, 1);                /* U16 takes CAPTURE = 1 */
    dbus_put(mask);
    gpio_put(NDB_PIN_LE_INT, 0);
    gpio_put(NDB_PIN_LE_INT, 1);                /* U16 takes CAPTURE = 0 */
    dbus_dir_in();
}

/* (Re)build the DMA master for the real pins. */
static void dma_master_reset(void)
{
    nd_bus_master_cfg cfg;

    /* No local timeout in the master: its counter also runs while it waits
     * for a grant, and a wait is not an error. The stuck-cycle backstop is
     * DMA_STUCK_POLLS, counted from the grant. */
    cfg.timeout_ticks = 0u;
    /* Hold BINPUT~ (direction) until BDRY~, as ND's 3207 does (it drops BDAP~,
     * BINPUT~ and its BD drivers together on BDRY~). Holding it longer than a
     * memory that latches direction at BAPR~ needs costs nothing. */
    cfg.binput_hold   = true;
    cfg.early_rereq   = false;
    /* Re-request gap: about 1.4 us between granted cycles (nd_bus_master.h).
     * One poll is already longer than that (bd_read24 alone waits 3 us), so
     * one tick is enough here. A faster backend must compute it with
     * ND_DMA_MIN_GAP_TICKS() for its own step rate. */
    cfg.min_gap_ticks = 1u;

    nd_bus_master_init(&g_dma.master, &cfg);
    g_dma.go          = false;
    g_dma.grant_ours  = false;
    g_dma.berror      = false;
    g_dma.stuck_polls = 0u;
    g_dma.ready       = true;
}

/* End the word in flight as an error and let go of the bus: the master back
 * to idle (its outputs all released; the poll applies them), and BREQ~ off
 * the pin at once. The grant gate takes its own copy of the request back on
 * the next poll - but a request left on the bus for even one poll could win
 * a grant that nobody would then use. */
static void dma_give_up(nd_bus_master_out *mout)
{
    dma_master_reset();
    nd_bus_master_get_out(&g_dma.master, mout);
    gpio_put(NDB_PIN_BREQ_OUT, 1);
    g_dma.rdata = 0u;
    g_dma.err   = true;
    g_dma.acked = true;
}

/* --- the nd_bus_hal a device's DMA engine drives -------------------------- */

static bool gpio_dma_start(void *ctx, uint32_t address, bool is_write, uint16_t wdata)
{
    (void)ctx;
    if (g_dma.busy)
        return false;                    /* one word at a time */

    g_dma.addr        = address & 0xFFFFFFu;
    g_dma.wr          = is_write;
    g_dma.wdata       = wdata;
    g_dma.busy        = true;
    g_dma.acked       = false;
    g_dma.start_pulse = true;            /* taken by the next poll */
    return true;
}

static bool gpio_dma_poll(void *ctx, uint16_t *out_rdata, bool *out_err)
{
    (void)ctx;
    if (!g_dma.busy || !g_dma.acked)
        return false;                    /* the bus work is in nd_bus_gpio_poll */

    if (out_rdata) *out_rdata = g_dma.rdata;
    if (out_err)   *out_err   = g_dma.err;
    g_dma.busy  = false;
    g_dma.acked = false;
    return true;
}

static bool gpio_dma_busy(void *ctx)
{
    (void)ctx;
    return g_dma.busy;
}

static uint64_t gpio_dma_ticks(void *ctx)
{
    (void)ctx;
    return g_dma.polls;                  /* one tick = one nd_bus_gpio_poll */
}

static const nd_bus_hal g_dma_hal = {
    .dma_start = gpio_dma_start,
    .dma_poll  = gpio_dma_poll,
    .dma_busy  = gpio_dma_busy,
    .ticks     = gpio_dma_ticks
};

const nd_bus_hal *nd_bus_gpio_dma_hal(void)
{
    return &g_dma_hal;
}

/* --- master clear (BMCL~), see nd_master_clear.h ------------------------ *
 * Everything of ours off the bus in a safe order (strobes, then BD), BREQ~
 * released, interrupt mask 0 into U16, both chains open (pass through), and
 * every machine back to its start: slave, arbiter, both chain gates, the DMA
 * master. The DMA word in flight is DROPPED: no completion - the caller
 * resets the DMA engine (nd_devices_master_clear). */
static void gpio_master_clear(const nd_bus_slave_dev *dev)
{
    apply_bus(false, BD_RELEASED, true, true, true, true);
    gpio_put(NDB_PIN_BREQ_OUT, 1);

    g_int_want = 0u;
    g_int_mask = 0u;
    int_latch_flush();

    gpio_put(NDB_PIN_OE_DAISY_IDENT, 0);
    gpio_put(NDB_PIN_OE_DAISY_GRANT, 0);
    g_chain_blocked = false;
    g_grant_blocked = false;
    g_ident_shown   = false;
    nd_bus_ident_gate_init(&g_gate);
    nd_bus_grant_gate_init(&g_grant_gate);
    g_gate_ready = true;

    nd_bus_slave_init(&g_slave, dev);
    nd_bus_arbiter_init(&g_arb);
    g_slave_ready    = true;
    g_slave_was_busy = false;

    if (g_dma.busy)
        g_stats.mcl_dma_dropped++;
    dma_master_reset();
    g_dma.busy        = false;
    g_dma.acked       = false;
    g_dma.start_pulse = false;
    g_dma.go          = false;
    g_dma.grant_ours  = false;
    g_dma.berror      = false;
    g_dma.stuck_polls = 0u;

    g_mcl_taken = true;
    g_stats.master_clears++;
}

/* BMCL~: the level now, and the pad latch for a pulse between two polls.
 * An edge counts as held for this poll, so one assertion is not cleared
 * twice; an edge while held is a new assertion. True while held. */
static bool gpio_mcl_service(const nd_bus_slave_dev *dev)
{
    const bool level = trig_active(NDB_PIN_BMCL_IN);
    const bool edge  = bmcl_latch_take();

    if (edge || (level && !g_mcl_held))
        gpio_master_clear(dev);
    g_mcl_held = level || edge;
    return g_mcl_held;
}

bool nd_bus_gpio_take_master_clear(void)
{
    const bool taken = g_mcl_taken;

    g_mcl_taken = false;
    return taken;
}

bool nd_bus_gpio_master_clear_held(void)
{
    return g_mcl_held;
}

void __not_in_flash_func(nd_bus_gpio_poll)(const nd_bus_slave_dev *dev)
{
    nd_bus_slave_in   in;
    nd_bus_slave_out  out;
    nd_ident_gate_in  gate_in;
    nd_ident_gate_out gate_out;
    nd_grant_gate_in  grant_in;
    nd_grant_gate_out grant_out;
    nd_bus_master_in  min;
    nd_bus_master_out mout;
    bool              ident_asked;
    bool              master_cycle;

    /* One-time bind of the device layer to the handshake machine. */
    if (!g_slave_ready || g_slave.dev != dev)
    {
        nd_bus_slave_init(&g_slave, dev);
        nd_bus_arbiter_init(&g_arb);
        g_slave_ready = true;
    }
    if (!g_gate_ready)
    {
        nd_bus_ident_gate_init(&g_gate);
        nd_bus_grant_gate_init(&g_grant_gate);
        g_gate_ready = true;
    }
    if (!g_dma.ready)
        dma_master_reset();
    g_dma.polls++;

    /* BMCL~ first. While it is held nothing of ours goes on the bus and no
     * cycle is answered or started (gpio_master_clear released it all). */
    if (gpio_mcl_service(dev))
        return;

    /* Sample the bus control inputs. nd_bus_slave wants the WIRE level (1 =
     * released/high, 0 = asserted/low). The GPIOs sit behind the 74LVC14
     * inverters (U10/U11), so a GPIO reads 1 when the line is ASSERTED: invert
     * here to get the wire level back. (BD is different: the input latches do
     * not invert, and the machine inverts BD itself.) BINIDENT~ (the ident
     * daisy input arriving at this slot) does NOT go to the slave directly:
     * the chain gate below decides whether a search is ours. */
    in.bapr_n     = !trig_active(NDB_PIN_BAPR_IN);
    in.bmem_n     = !trig_active(NDB_PIN_BMEM_IN);
    in.bioxe_n    = !trig_active(NDB_PIN_BIOXE_IN);
    in.binack_n   = !trig_active(NDB_PIN_BINACK_IN);
    gate_in.inident_n = !trig_active(NDB_PIN_INIDENT_IN);

    /* What the input latches hold, RAW (active low). After a BAPR~ that is
     * the ADDRESS: the latches are clocked in hardware on the BAPR~ falling
     * edge, however late this poll comes. The DATA word of an IOX write is
     * fetched further down, and only when it is wanted. */
    in.bd_out_n = bd_read24() & 0xFFFFFFu;

    /* --- IDENT chain gate (nd_bus_ident_gate) --------------------------- *
     * Decides: chain blocked or passing, which BINT lines may be on the bus,
     * and whether this search is ours. The slave only ever sees a search for
     * which the chain has been blocked since before its BAPR~, so we cannot
     * answer a search that also went on to the next slot. */
    gate_in.bapr_n           = in.bapr_n;
    gate_in.bioxe_n          = in.bioxe_n;
    gate_in.bd_out_n         = in.bd_out_n;
    gate_in.want_mask        = g_int_want;
    gate_in.chain_is_blocked = g_chain_blocked;
    nd_bus_ident_gate_step(&g_gate, &gate_in, &gate_out);

    in.outident_n = gate_out.ident_n;

    /* The slave puts the IDENT to the devices on the step where a search is
     * first shown to it (its falling edge). */
    ident_asked   = (!gate_out.ident_n) && !g_ident_shown;
    g_ident_shown = !gate_out.ident_n;

    /* --- IOX write: fetch the data word --------------------------------- *
     * The CPU puts the data on BD and then pulls BIOXE~; it holds the data
     * until we answer with BDRY~. The input latches still hold the ADDRESS
     * (their clock is BAPR~), so the data has to be clocked in by us: one
     * CAPTURE strobe, then read the latches again. Rules (nd_bus_pins.h):
     *   - address first. The slave must have taken the address out of the
     *     latches before the strobe overwrites it. If BAPR~ and BIOXE~ both
     *     fell since the last poll, the slave is stepped once for the
     *     address alone (BIOXE~ shown as still high) before the strobe.
     *   - only when the data is wanted: BIOXE~ just fell AND the address is
     *     a WRITE to a register one of our devices claims. Not for a read,
     *     not for somebody else's address, not for IDENT: then the address
     *     stays in the latches.
     *   - before BDRY~: BDRY~ goes out at the end of this poll (apply_bus),
     *     so the CPU is still holding the data when the strobe comes. */
    if ((!in.bioxe_n) && g_slave.prev_bioxe_n)          /* BIOXE~ just fell */
    {
        if ((!in.bapr_n) && g_slave.prev_bapr_n)        /* and BAPR~ too    */
        {
            nd_bus_slave_in address_only = in;

            address_only.bioxe_n = true;
            nd_bus_slave_step(&g_slave, &address_only, &out);
        }
        if (g_slave.phase == ND_BUS_SLAVE_WRITE && g_slave.bus_claimed)
        {
            capture_strobe();
            in.bd_out_n = bd_read24() & 0xFFFFFFu;
        }
    }

    nd_bus_slave_step(&g_slave, &in, &out);

    /* --- BERROR~ during a cycle the CPU addressed to us ------------------ *
     * The CPU's bus timeout fired while we were answering: we were too slow
     * (or the cycle was never ours to answer). Nothing to undo - the CPU has
     * ended the cycle itself - but it must not go unnoticed: count it. The
     * latch is cleared in the poll that first sees the cycle and read in the
     * poll that sees it gone, so a pulse between two polls is not lost. */
    {
        const bool slave_busy = (g_slave.phase != ND_BUS_SLAVE_IDLE) || (g_slave.idcode > 0u);

        if (slave_busy && !g_slave_was_busy)
            berror_latch_clear();
        if (!slave_busy && g_slave_was_busy && berror_latch_seen())
            g_stats.slave_berror++;
        g_slave_was_busy = slave_busy;
    }

    /* --- release BINT with the answer, per device ------------------------ *
     * The device that just answered dropped ITS request inside ident(). If no
     * other device is pending on that level, the line must go now, with the
     * answer (ND-06.016.01 Fig. IV.2.3 draws BINT rising where the interface
     * is found) - not when the bus loop next compares interrupt bits. If
     * another device IS still pending there, the line stays low and LOKI
     * answers the next search for that one. Only ever releases: asserting a
     * line stays with nd_bus_gpio_set_int(), behind the chain block. */
    if (ident_asked && dev->int_bits != NULL)
    {
        const uint8_t still = nd_intmap_sum(dev->int_bits(dev->ctx));

        g_int_want &= still;
        nd_bus_ident_gate_release(&g_gate, g_int_want, &gate_out);
    }

    /* Shown a search, but no device has an ident code for it: pass it on. */
    if (!gate_out.ident_n && g_slave.idcode == 0u)
        nd_bus_ident_gate_declined(&g_gate, &gate_out);

    /* A search that is not ours is at our slot (BINIDENT~ low, but the gate
     * does not show it to the slave). The slave only saw that search's BAPR;
     * if the level code is also an IOX address we claim, it took it for the
     * start of an IOX cycle. Tell it the cycle was an IDENT. */
    if (!gate_in.inident_n && gate_out.ident_n)
        nd_bus_slave_cycle_not_ours(&g_slave);

    /* Chain pin first, interrupt lines second: a line that is new this poll
     * was only allowed because the block was seen in place a poll ago. */
    ident_chain_apply(gate_out.chain_block);
    if (gate_out.bus_mask != g_int_mask)
    {
        g_int_mask = gate_out.bus_mask;
        int_latch_flush();
    }

    /* --- the DMA master, part 1: request and grant ----------------------- *
     * The master (nd_bus_master) decides WHEN it wants the bus; the grant chain
     * gate (nd_bus_grant_gate) decides whether BREQ~ may be on the bus yet and
     * whether a grant that arrives is ours. BREQ~ is a request, not a drive of
     * the bus, so bus ownership does not gate it - but it goes out ONLY from
     * here, behind a grant chain that is already blocked. */
    nd_bus_master_get_out(&g_dma.master, &mout);

    grant_in.bmem_n           = in.bmem_n;
    grant_in.ingrant_n        = !trig_active(NDB_PIN_INGRANT_IN);
    grant_in.want_breq        = !mout.breq_n;
    grant_in.chain_is_blocked = g_grant_blocked;
    nd_bus_grant_gate_step(&g_grant_gate, &grant_in, &grant_out);

    /* Chain pin first, BREQ~ second: a request that is new this poll was only
     * allowed because the block was seen in place a poll ago. */
    grant_chain_apply(grant_out.chain_block);
    drive_ctrl_n(NDB_PIN_BREQ_OUT, grant_out.breq_n);

    /* --- the DMA master, part 2: one step of the cycle ------------------- */
    min.dma_req   = g_dma.start_pulse;
    min.dma_wr    = g_dma.wr;
    min.dma_addr  = g_dma.addr;
    min.dma_wdata = g_dma.wdata;
    g_dma.start_pulse = false;

    /* A grant that is ours has just come in: our cycle begins here. Clear the
     * BERROR~ latch, so that a timeout of somebody else's cycle while we were
     * waiting does not count against this word. */
    if ((!grant_out.ingrant_n) && !g_dma.grant_ours)
    {
        berror_latch_clear();
        g_dma.berror = false;
    }
    g_dma.grant_ours = !grant_out.ingrant_n;

    /* The master sees a grant only if it is OURS (the gate) and the arbiter has
     * handed it the bus (g_dma.go, from the last poll). Never the raw pin. */
    min.ingrant_n = g_dma.go ? grant_out.ingrant_n : true;
    min.bmem_n    = in.bmem_n;
    min.bdry_n    = !trig_active(NDB_PIN_BDRY_IN);

    /* Read data. Memory puts the word on BD and says so with BDRY~; it is held
     * while our BDAP~ is still low - and BDAP~ is still low right now, because
     * the master only lets go of it in the step below. The input latches hold
     * our own address (clocked by our BAPR~), so re-clock them with the CAPTURE
     * strobe and read the word. At every other time the master is told BD is
     * released: it must never take a stale latch value for data. */
    min.bd_in_n = BD_RELEASED;
    if (g_dma.master.state == ND_BUS_MASTER_DATA && !g_dma.master.wr && !min.bdry_n)
    {
        capture_strobe();
        min.bd_in_n = bd_read24() & 0xFFFFFFu;
    }

    nd_bus_master_step(&g_dma.master, &min);
    nd_bus_master_get_out(&g_dma.master, &mout);

    master_cycle = (g_dma.master.state == ND_BUS_MASTER_ADDR) ||
                   (g_dma.master.state == ND_BUS_MASTER_DATA) ||
                   (g_dma.master.state == ND_BUS_MASTER_END);

    /* BERROR~: the CPU's bus timeout ends a stuck cycle by pulling BERROR~ and
     * then BDRY~, both for some tens of ns. BDRY~ alone is therefore NOT
     * success, and neither pulse can be caught by sampling: read the latch
     * (cleared when the grant came in). */
    if (master_cycle && berror_latch_seen())
        g_dma.berror = true;

    if (mout.dma_ack)
    {
        g_dma.rdata  = mout.dma_rdata;
        g_dma.err    = mout.dma_err || g_dma.berror;
        g_dma.acked  = true;
        if (g_dma.berror)
            g_stats.dma_berror++;
        g_dma.berror = false;
        g_dma.stuck_polls = 0u;
    }
    else if (master_cycle && g_dma.berror && g_dma.master.state != ND_BUS_MASTER_END)
    {
        /* The CPU has ended our cycle: its BDRY~ pulse came with the BERROR~
         * and is over, and the grant is gone with it. The bus is no longer
         * ours. Let go of everything NOW - do not wait for a BDRY~ that has
         * already been and gone, and do not go on to BDAP~. (In END the
         * master has let go already and only waits for BDRY~ to be high.) */
        dma_give_up(&mout);
        master_cycle = false;
        g_stats.dma_berror++;
    }
    else if (master_cycle)
    {
        /* Backstop: a granted cycle that never ends and no BERROR~ either
         * (no CPU on the bus). Let go of everything and report an error; the
         * client decides what to do with the word. */
        if (++g_dma.stuck_polls >= DMA_STUCK_POLLS)
        {
            dma_give_up(&mout);
            master_cycle = false;
            g_stats.dma_stuck++;
        }
    }
    else
    {
        g_dma.stuck_polls = 0u;
    }

    /* --- bus-ownership interlock (nd_bus_arbiter) ----------------------- *
     * BD and the handshake strobes reach the bus ONLY for the owner the arbiter
     * names: SLAVE while a CPU cycle addressed to us is in progress, MASTER
     * while we hold a grant, nobody otherwise. So an IOX answer and a DMA cycle
     * can never drive the bus at once (docs/PIO-BUS-ENGINE.md (was PIO-BUS-ARBITER.md)).
     *
     * The master is "wanting the bus" for the arbiter only from the moment a
     * grant is OURS - not while BREQ~ is merely out. While we wait for a grant
     * the CPU is still running cycles, and one of them may be an IOX to us: the
     * slave must stay free to answer it. When the grant is ours no CPU cycle is
     * in progress, so the slave is idle and the master gets the bus at once. */
    {
        nd_arb_in  ai;
        nd_arb_out ao;

        /* Derive the slave's intent from its outputs + phase (the same mapping
         * validated in test/host/test_bus_arbiter_integration.c). */
        ai.slave_drive_bd   = (out.bd_in_n != BD_RELEASED);
        ai.slave_drive_ctrl = (!out.binput_n) || (!out.bdap_n) || (!out.bdry_n);
        ai.slave_active     = (g_slave.phase != ND_BUS_SLAVE_IDLE) ||
                              (g_slave.idcode > 0) ||
                              ai.slave_drive_bd || ai.slave_drive_ctrl;

        ai.master_active     = master_cycle;
        ai.master_want_bus   = master_cycle || !grant_out.ingrant_n;
        ai.master_drive_bd   = (mout.bd_out_n != BD_RELEASED);
        ai.master_drive_ctrl = (!mout.bapr_n) || (!mout.bdap_n) || (!mout.binput_n);
        ai.bapr_fall_at_us   = false;
        ai.int_pending       = false;

        nd_bus_arbiter_step(&g_arb, &ai, &ao);
        g_dma.go = ao.master_go;                 /* for the master's next step */

        if (ao.owner == ND_ARB_MASTER && ao.ctrl_drive_enable)
        {
            /* Our own DMA cycle: address + BAPR~, then data/BD-free + BDAP~.
             * BDRY~ belongs to memory in this cycle - never driven here. */
            apply_bus(ao.bd_oe_enable, mout.bd_out_n,
                      mout.bapr_n, mout.binput_n, mout.bdap_n, true);
        }
        else if (ao.owner == ND_ARB_SLAVE && ao.ctrl_drive_enable)
        {
            /* A CPU cycle addressed to us: IOX answer or IDENT code. BAPR~ and
             * BDAP~ belong to the CPU / a DMA master - never driven here. */
            apply_bus(ao.bd_oe_enable, out.bd_in_n,
                      true, out.binput_n, true, out.bdry_n);
        }
        else
        {
            /* Nobody owns the bus (or the owner drives nothing): all released. */
            apply_bus(false, BD_RELEASED, true, true, true, true);
        }
    }
}

#else  /* !NDM_ENABLE_BUSGPIO */

/* Keep the translation unit non-empty when the backend is compiled out. */
typedef int nd_bus_gpio_translation_unit_not_empty;

#endif /* NDM_ENABLE_BUSGPIO */
