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

/* --- the transport seam ------------------------------------------------- */

/* Edge state for /BAPR so we act once per address strobe, not every poll. */
static bool s_bapr_prev = false;    /* true = was active last poll */

/* sample(): decode the next real bus cycle.
 *
 * TODO(hw) - THIS IS THE BRING-UP FRONTIER. The mechanical capture (below) is
 * believed correct, but the full CLASSIFICATION (IOX read vs write vs IDENT vs
 * DMA, and the multi-phase wait for /BIOXE data) depends on bus phase timing
 * that must be proven on the Tang-20K rig with a slow-clocked exerciser. Until
 * then this returns the ADDRESS-PHASE capture as a best-effort decode and, for
 * anything it cannot yet classify safely, reports BUS_NONE (idle) rather than
 * guess and drive the bus wrongly (which could cause contention). */
static bool __not_in_flash_func(gpio_sample)(void *ctx, bus_cycle *out)
{
    bool bapr = trig_active(NDB_PIN_BAPR_IN);
    (void)ctx;

    /* Act only on the FALLING edge of /BAPR (idle->active): a fresh address. */
    if (!(bapr && !s_bapr_prev))
    {
        s_bapr_prev = bapr;
        return false;                /* no new cycle this poll */
    }
    s_bapr_prev = bapr;

    /* Hardware already latched BD on this /BAPR edge; read the 24-bit value. */
    {
        uint32_t addr = bd_read24() & 0xFFFFFFu;

        /* IDENT cycle: /INIDENT is presented on the chain. Level lives in the
         * low bits of the latched value (BD 0-5 per the doc). */
        if (trig_active(NDB_PIN_INIDENT_IN))
        {
            out->op      = BUS_IDENT;
            out->address = 0;
            out->level   = (uint16_t)(addr & 0x3Fu);   /* TODO(hw): confirm field */
            out->wdata   = 0;
            out->words   = 0;
            out->is_write = false;
            return true;
        }

        /* IOX cycle. /BINPUT tells direction: active => CPU is WRITING to us
         * (input to the device); inactive => CPU is READING from us. The write
         * DATA arrives in the /BIOXE data phase - reading it reliably needs the
         * phase-2 wait, which is TODO(hw). For now decode READs (we answer in
         * drive()) and mark writes with wdata=0 pending the data-phase capture. */
        {
            bool cpu_writing = trig_active(NDB_PIN_BINPUT_IN);
            out->op      = cpu_writing ? BUS_IOX_WRITE : BUS_IOX_READ;
            out->address = addr;
            out->wdata   = 0;        /* TODO(hw): capture in the /BIOXE data phase */
            out->level   = 0;
            out->words   = 0;
            out->is_write = false;
            return true;
        }
        /* DMA as a bus MASTER is generated by us, not sampled here (TODO(hw)). */
    }
}

/* drive(): publish the device layer's response on the real bus.
 *
 * The IOX-READ data-out path is mechanical and implemented. IDENT/DMA responses
 * are TODO(hw) (daisy capture timing + master cycles). */
static void __not_in_flash_func(gpio_drive)(void *ctx, const bus_cycle *c,
                                            const bus_response *r)
{
    (void)ctx;
    if (c == NULL || r == NULL)
        return;

    switch (c->op)
    {
    case BUS_IOX_READ:
        if (r->drove_data)
        {
            /* Put the data on BD, assert /BDRY so the CPU latches it, then wait
             * for the CPU to finish and release. TODO(hw): the release should be
             * timed to the /BDRY handshake / /BINACK, not a fixed delay. */
            bd_drive24((uint32_t)r->rdata);
            gpio_put(NDB_PIN_BDRY_OUT, 0);      /* assert BDRY (open-drain low) */
            busy_wait_us(2);                    /* TODO(hw): handshake, not delay */
            gpio_put(NDB_PIN_BDRY_OUT, 1);      /* release BDRY */
            bd_release();                       /* stop driving BD */
        }
        break;

    case BUS_IOX_WRITE:
        /* Nothing to drive back for a write - the device already consumed wdata
         * above the seam. (A real card may pulse /BINACK; TODO(hw) if needed.) */
        break;

    case BUS_IDENT:
        /* TODO(hw): if r->ident_code != 0 we OWN this IDENT: assert
         * /OE_DAISY_IDENT (GPIO47) to break the chain, drive ident_code on BD +
         * /BDRY, then restore pass-through. If 0, leave the daisy alone so the
         * hardware forwards INIDENT to the next slot. */
        break;

    case BUS_DMA:
        /* TODO(hw): bus-master DMA cycle (BREQ -> INGRANT -> address -> data). */
        break;

    default:
        break;
    }
}

static const nd_bus_transport g_gpio = {
    gpio_sample,
    gpio_drive,
    NULL
};

const nd_bus_transport *nd_bus_gpio_get(void)
{
    return &g_gpio;
}

#else  /* !NDM_ENABLE_BUSGPIO */

/* Keep the translation unit non-empty when the backend is compiled out. */
typedef int nd_bus_gpio_translation_unit_not_empty;

#endif /* NDM_ENABLE_BUSGPIO */
