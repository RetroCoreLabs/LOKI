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

/* Trigger sniffs are active-LOW (74LVC14 buffers, bus lines negated HIGH). */
static inline bool trig_active(unsigned pin) { return gpio_get(pin) == 0; }

/* --- interrupt lines ---------------------------------------------------- */

void nd_bus_gpio_set_int(uint16_t level, bool assert)
{
    unsigned pin;
    switch (level)
    {
    case 10: pin = NDB_PIN_BINT10; break;
    case 11: pin = NDB_PIN_BINT11; break;
    case 12: pin = NDB_PIN_BINT12; break;
    case 13: pin = NDB_PIN_BINT13; break;
    default: return;
    }
    /* Open-drain via 74LVC07: GPIO LOW -> bus asserted LOW; GPIO HIGH -> released. */
    gpio_put(pin, assert ? 0 : 1);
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

    /* Interrupts: all released. */
    init_out(NDB_PIN_BINT10, 1); init_out(NDB_PIN_BINT11, 1);
    init_out(NDB_PIN_BINT12, 1); init_out(NDB_PIN_BINT13, 1);

    /* Daisy chains: default LOW = hardware pass-through ENABLED (never block the
     * chain unless we are deliberately capturing an IDENT/GRANT). */
    init_out(NDB_PIN_OE_DAISY_GRANT, 0); init_out(NDB_PIN_OE_DAISY_IDENT, 0);
}

/* --- the poll: pins -> nd_bus_slave -> pins ----------------------------- *
 * The classification and response logic is NO LONGER here - it is the verified
 * nd_bus_slave state machine (a port of NDBus.cpp / ND_BUS_SLAVE.v). This file
 * is now only the pin plumbing: read the raw signal levels, step the machine,
 * drive its outputs. That deletes the three decode bugs the hand-rolled version
 * had (missing bus inversion, direction-from-/BINPUT, IDENT & 0x3F). */

static nd_bus_slave g_slave;
static bool         g_slave_ready = false;

/* Drive an active-low control line: level==true releases (HIGH), false asserts
 * (LOW). The bus outputs are open-drain via 74LVC07, so HIGH = float = released. */
static inline void drive_ctrl_n(unsigned pin, bool level_n)
{
    gpio_put(pin, level_n ? 1 : 0);
}

void __not_in_flash_func(nd_bus_gpio_poll)(const nd_bus_slave_dev *dev)
{
    nd_bus_slave_in  in;
    nd_bus_slave_out out;

    /* One-time bind of the device layer to the handshake machine. */
    if (!g_slave_ready || g_slave.dev != dev)
    {
        nd_bus_slave_init(&g_slave, dev);
        g_slave_ready = true;
    }

    /* Sample the raw bus signal levels. nd_bus_slave wants the WIRE level (1 =
     * released/high, 0 = asserted/low) - gpio_get returns exactly that, so NO
     * inversion here (the machine inverts BD itself). Map OUTIDENT <- the ident
     * daisy input pin (/INIDENT arriving at this slot). */
    in.bapr_n     = gpio_get(NDB_PIN_BAPR_IN)    != 0;
    in.bioxe_n    = gpio_get(NDB_PIN_BIOXE_IN)   != 0;
    in.binack_n   = gpio_get(NDB_PIN_BINACK_IN)  != 0;
    in.outident_n = gpio_get(NDB_PIN_INIDENT_IN) != 0;

    /* BD 0-23 as driven by the CPU, RAW (active low). TODO(hw): the input
     * latches (74LVC574) capture BD on a clock edge; whether that edge is /BAPR
     * only (address) or is re-struck in the /BIOXE data phase (needed for the
     * WRITE data word) is a HARDWARE-DESIGN question that must be validated on
     * the Tang-20K rig - see docs/design/ND-100-BUS-PROTOCOL.md sec 2. The
     * handshake LOGIC below is correct regardless; only the moment this read
     * reflects address vs data is the open item. */
    in.bd_out_n = bd_read24() & 0xFFFFFFu;

    nd_bus_slave_step(&g_slave, &in, &out);

    /* Drive the response. BD: drive the 24-bit value unless released (all ones),
     * in which case high-Z the drivers so we never fight the bus. */
    if (out.bd_in_n != 0xFFFFFFu)
        bd_drive24(out.bd_in_n);
    else
        bd_release();

    /* Handshake control lines (open-drain, active low). */
    drive_ctrl_n(NDB_PIN_BINPUT_OUT, out.binput_n);
    drive_ctrl_n(NDB_PIN_BDAP_OUT,   out.bdap_n);
    drive_ctrl_n(NDB_PIN_BDRY_OUT,   out.bdry_n);
}

#else  /* !NDM_ENABLE_BUSGPIO */

/* Keep the translation unit non-empty when the backend is compiled out. */
typedef int nd_bus_gpio_translation_unit_not_empty;

#endif /* NDM_ENABLE_BUSGPIO */
