/**************************************************************************
** ND BUS GPIO BACKEND - see nd_bus_gpio.h. BIT-BANGED, UNVALIDATED.      **
**                                                                        **
** Mechanical primitives (GPIO init, 3-chunk BD read/write, BINT/daisy/OE **
** control) are transcribed from CONTROLLER-DESIGN.md "Read Sequence" /    **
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
**   5. DMA    - bus-master cycles (SM3 in the PIO version).               **
** Later: replace the bit-bang with the PIO SMs (SM_SIGNAL/ADDR/DATA) for  **
** timing; the seam and everything above it stay identical.                **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include "nd_bus_gpio.h"

#if NDM_ENABLE_BUSGPIO

#include "pico/stdlib.h"
#include "hardware/gpio.h"

#include "nd_bus_pins.h"
#include "nd_bus_arbiter.h"        /* ownership interlock: no drive without the bus */
#include "nd_bus_ident_gate.h"     /* IDENT chain: block or pass, never both        */
#include "nd_bus_grant_gate.h"     /* DMA grant chain: take or pass, never both     */
#include "nd_intmap.h"             /* interrupt_bits (bit N = level N) -> 4-bit mask */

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

/* --- interrupt lines: LATCHED via LE_INT, gated by /OE_INT -------------- *
 * The 4 BINT levels are not dedicated GPIO. We keep the mask here (bit n = level
 * 10+n asserted), write it onto DBUS and pulse LE_INT to capture it into the 4th
 * 74LVC574 (U16); that latch drives BINT10..13 through the 74LVC06 inverting
 * open-drain buffers (U13): Qn = 1 -> BINT(10+n) pulled LOW = asserted. See the
 * DBUS interrupt/config-latch byte in docs/design/PIO-BUS-ARBITER.md sec 2a.
 *
 * /OE_INT (NDB_PIN_OE_INT, GPIO40) gates the latch OUTPUTS. A 74LVC574 powers
 * up with undefined contents, so the board holds /OE_INT HIGH (10k pull-up R11)
 * -> outputs Hi-Z -> 10k pull-downs (R17-R20) -> 74LVC06 off -> every BINT line
 * released. Init therefore flushes mask 0 FIRST and only then enables the
 * outputs. See CONTROLLER-DESIGN.md DESIGN UPDATE banner (2026-11-28).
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
 * g_dma_want is the request (nd_bus_gpio_dma_request); g_dma_granted says a
 * grant that is ours is in. BREQ~ is written by nd_bus_gpio_poll() only. */
static nd_bus_grant_gate g_grant_gate;
static bool              g_grant_blocked = false;
static bool              g_dma_want      = false;
static bool              g_dma_granted   = false;

/* Push the current mask through the LE_INT latch: drive DBUS, pulse LE_INT
 * (LOW->HIGH->LOW, capture on the rising edge like the LE_OUT latches), then
 * release DBUS back to input so it does not fight a later read. */
static void __not_in_flash_func(int_latch_flush)(void)
{
    dbus_dir_out();
    dbus_put(g_int_mask);                       /* low nibble = the 4 levels */
    gpio_put(NDB_PIN_LE_INT, 1);
    gpio_put(NDB_PIN_LE_INT, 0);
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
     *   2. LE_INT idle LOW (no capture), mask cleared, flushed into the latch;
     *   3. only now enable the latch outputs - the bus sees "all released". */
    init_out(NDB_PIN_OE_INT, 1);
    init_out(NDB_PIN_LE_INT, 0);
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
    g_dma_want      = false;
    g_dma_granted   = false;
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

/* --- DMA bus request ---------------------------------------------------- *
 * Only records the wish. The poll blocks the grant chain first and asserts
 * BREQ~ one poll later (nd_bus_grant_gate.h has the rules). */
void nd_bus_gpio_dma_request(bool want)
{
    g_dma_want = want;
}

bool nd_bus_gpio_dma_granted(void)
{
    return g_dma_granted;
}

/* Drive an active-low control line: level==true releases (HIGH), false asserts
 * (LOW). The bus outputs are open-drain via 74LVC07, so HIGH = float = released.
 * These are WIRED-OR lines (BAPR/BDRY/BINPUT/BDAP/BREQ) - we may NEVER actively
 * drive them HIGH, only release; see the wired-OR banner in nd_bus_pins.h. The
 * poll below only calls this while the arbiter says we own the bus. */
static inline void drive_ctrl_n(unsigned pin, bool level_n)
{
    gpio_put(pin, level_n ? 1 : 0);
}

void __not_in_flash_func(nd_bus_gpio_poll)(const nd_bus_slave_dev *dev)
{
    nd_bus_slave_in   in;
    nd_bus_slave_out  out;
    nd_ident_gate_in  gate_in;
    nd_ident_gate_out gate_out;
    nd_grant_gate_in  grant_in;
    nd_grant_gate_out grant_out;
    bool              ident_asked;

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

    /* BD 0-23 as driven by the CPU, RAW (active low). TODO(hw): the input
     * latches (74LVC574) capture BD on a clock edge; whether that edge is /BAPR
     * only (address) or is re-struck in the /BIOXE data phase (needed for the
     * WRITE data word) is a HARDWARE-DESIGN question that must be validated on
     * the Tang-20K rig - see docs/design/ND-100-BUS-PROTOCOL.md sec 2. The
     * handshake LOGIC below is correct regardless; only the moment this read
     * reflects address vs data is the open item. */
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

    nd_bus_slave_step(&g_slave, &in, &out);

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

    /* --- DMA grant chain gate (nd_bus_grant_gate) ------------------------ *
     * Decides: grant chain blocked or passing, whether BREQ~ may be on the
     * bus, and whether a grant that arrives is ours. BREQ~ is a request, not
     * a drive of the bus, so it is not gated by bus ownership below - but it
     * goes out ONLY from here, behind a grant chain that is already blocked.
     * TODO(hw): there is no real-pins DMA master yet. When it lands it must
     * take its grant from nd_bus_gpio_dma_granted() (never the raw INGRANT~
     * pin) and ask through the arbiter (master_want_bus / master_go). */
    grant_in.bmem_n           = !trig_active(NDB_PIN_BMEM_IN);
    grant_in.ingrant_n        = !trig_active(NDB_PIN_INGRANT_IN);
    grant_in.want_breq        = g_dma_want;
    grant_in.chain_is_blocked = g_grant_blocked;
    nd_bus_grant_gate_step(&g_grant_gate, &grant_in, &grant_out);

    /* Chain pin first, BREQ~ second: a request that is new this poll was only
     * allowed because the block was seen in place a poll ago. */
    grant_chain_apply(grant_out.chain_block);
    drive_ctrl_n(NDB_PIN_BREQ_OUT, grant_out.breq_n);
    g_dma_granted = !grant_out.ingrant_n;

    /* --- bus-ownership interlock (nd_bus_arbiter) ----------------------- *
     * The slave's response only reaches the shared BD transceiver / control
     * lines when the arbiter grants SLAVE ownership. This is the anti-collision
     * gate (docs/design/PIO-BUS-ARBITER.md): when the real-pins DMA-master
     * backend lands it feeds its intents into the SAME arbiter (the master_*
     * fields below), so a DMA cycle and an IOX answer can never drive the bus at
     * once. Until then the master side is dormant, so this is behaviour-
     * preserving - owner is SLAVE for the whole slave cycle, NONE when idle. */
    {
        nd_arb_in  ai;
        nd_arb_out ao;

        /* Derive the slave's intent from its outputs + phase (the same mapping
         * validated in test/host/test_bus_arbiter_integration.c). */
        ai.slave_drive_bd   = (out.bd_in_n != 0xFFFFFFu);
        ai.slave_drive_ctrl = (!out.binput_n) || (!out.bdap_n) || (!out.bdry_n);
        ai.slave_active     = (g_slave.phase != ND_BUS_SLAVE_IDLE) ||
                              (g_slave.idcode > 0) ||
                              ai.slave_drive_bd || ai.slave_drive_ctrl;

        /* No real-pins DMA master on the physical bus yet - TODO(hw). The
         * virtual DMA path (nd_bus_master_hal + nd_ndmem) has its own memory and
         * never touches these pins, so it does not contend here. */
        ai.master_want_bus   = false;
        ai.master_active     = false;
        ai.master_drive_bd   = false;
        ai.master_drive_ctrl = false;
        ai.bapr_fall_at_us   = false;
        ai.int_pending       = false;

        nd_bus_arbiter_step(&g_arb, &ai, &ao);

        /* BD transceiver: enabled ONLY when the arbiter says an owner drives it
         * (here, SLAVE). Otherwise high-Z so we never fight the bus. */
        if (ao.bd_oe_enable)
            bd_drive24(out.bd_in_n);
        else
            bd_release();

        /* Handshake control lines (open-drain, active low): driven only while we
         * own the bus, else released (HIGH) so we never assert BDRY/BDAP/BINPUT
         * out of turn. */
        if (ao.ctrl_drive_enable)
        {
            drive_ctrl_n(NDB_PIN_BINPUT_OUT, out.binput_n);
            drive_ctrl_n(NDB_PIN_BDAP_OUT,   out.bdap_n);
            drive_ctrl_n(NDB_PIN_BDRY_OUT,   out.bdry_n);
        }
        else
        {
            drive_ctrl_n(NDB_PIN_BINPUT_OUT, true);   /* released */
            drive_ctrl_n(NDB_PIN_BDAP_OUT,   true);
            drive_ctrl_n(NDB_PIN_BDRY_OUT,   true);
        }
    }
}

#else  /* !NDM_ENABLE_BUSGPIO */

/* Keep the translation unit non-empty when the backend is compiled out. */
typedef int nd_bus_gpio_translation_unit_not_empty;

#endif /* NDM_ENABLE_BUSGPIO */
