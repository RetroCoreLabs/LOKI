/**************************************************************************
** HOST GPIO / LATCH MODEL - see gpio_model.h.                            **
**                                                                       **
** Implements the shim gpio_* surface (shim/hardware/gpio.h) + busy_wait_us **
** over an in-memory model of the card's 74LVC574 latch front-end. Pin     **
** numbers come from the DEFINITIVE map nd_bus_pins.h - never hard-coded    **
** here - so this model tracks the same constants the firmware drives.      **
***************************************************************************/
#include <stdint.h>

#include "hardware/gpio.h"
#include "hardware/structs/io_bank0.h"
#include "pico/stdlib.h"
#include "gpio_model.h"
#include "nd_bus_pins.h"

#define GM_NPINS  48u          /* RP2350B GPIO0..47 (BB48R) - covers every pin used */

/* Per-pin state. dir_/outv_ are the Pico side; inv_ is what the ND-bus side
 * (the test) drives onto an INPUT pin. */
static int dir_[GM_NPINS];     /* GPIO_IN / GPIO_OUT                         */
static int outv_[GM_NPINS];    /* level the Pico drives (0/1)                */
static int inv_[GM_NPINS];     /* level the external ND-bus side drives (0/1) */

static int latch_in_[3];       /* 3x 74LVC574 input latch bytes (raw BD)     */
static int latch_out_[3];      /* 3x 74LVC574 output latch bytes (Pico->BD)  */
static int int_latch_;         /* 4th 74LVC574: interrupt mask (bit n=lvl 10+n) */
static int capture_bit_;       /* 4th 74LVC574 bit 5: CAPTURE (re-clocks U1-U3)  */
static uint32_t live_bd_;      /* what is on BD0-23 right now (raw, active low)  */
static int cap_strobes_;       /* input-latch clocks caused by the CAPTURE bit   */
static int order_bad_;         /* BD and strobes moved in the wrong order        */

/* The pads' edge detectors (IO_BANK0 INTR): set on every change of an input
 * pin, kept until gpio_acknowledge_irq(). */
io_bank0_hw_t gm_io_bank0;
static int int_first_enable_;  /* int_latch_ the first time /OE_INT went active, -1 = never */

/* The 4th latch's /OE_INT (GPIO40) has a 10k pull-UP on the board: the outputs
 * are only enabled while the Pico actively DRIVES the pin LOW. An input (or a
 * pin that was never initialised) reads as HIGH = outputs Hi-Z = all released. */
static int int_oe_active(void)
{
    return dir_[NDB_PIN_OE_INT] == GPIO_OUT && outv_[NDB_PIN_OE_INT] == 0;
}

/* Record the latch contents the first time the outputs become active - this is
 * what the backplane would see at that instant (the power-up hazard). */
static void int_note_enable(int was_active)
{
    if (!was_active && int_oe_active() && int_first_enable_ < 0)
        int_first_enable_ = int_latch_ & 0x0F;
}

/* The input latches U1-U3 are clocked by LATCH_CLK = BAPR_IN XOR CAPTURE
 * (U19, 74LVC1G86). BAPR_IN is the pin level behind the inverter: 1 = BAPR~
 * asserted on the bus. On a rising edge of LATCH_CLK the latches take what is
 * on BD at that moment. */
static int latch_clk(int bapr_in, int capture)
{
    return (bapr_in ? 1 : 0) ^ (capture ? 1 : 0);
}

static void latch_clock_edge(int old_clk, int new_clk)
{
    if (!old_clk && new_clk)
    {
        latch_in_[0] = (int)( live_bd_        & 0xFFu);
        latch_in_[1] = (int)((live_bd_ >> 8)  & 0xFFu);
        latch_in_[2] = (int)((live_bd_ >> 16) & 0xFFu);
    }
}

/* --- helpers ----------------------------------------------------------- */

static uint8_t dbus_pico_byte(void);

/* One of OUR strobes that says "BD is valid" is low on the bus right now:
 * BAPR~ (address), BDAP~ (write data), BDRY~ (read data / ident code). */
static int drives_low(unsigned pin)
{
    return dir_[pin] == GPIO_OUT && outv_[pin] == 0;   /* an input pin drives nothing */
}

static int strobe_out_low(void)
{
    return drives_low(NDB_PIN_BAPR_OUT) ||
           drives_low(NDB_PIN_BDAP_OUT) ||
           drives_low(NDB_PIN_BDRY_OUT);
}

/* Load one output latch byte. While the BD drivers are on and a strobe is
 * low, the value on BD must not change under that strobe. */
static void latch_out_load(int k)
{
    const int byte = dbus_pico_byte();

    if (byte != latch_out_[k] && drives_low(NDB_PIN_BD_OE_BUS) && strobe_out_low())
        order_bad_++;
    latch_out_[k] = byte;
}

/* The 8-bit byte the Pico is currently driving on the shared DBUS
 * (GPIO12..19), assembled from its output register - regardless of dir. */
static uint8_t dbus_pico_byte(void)
{
    uint8_t b = 0u;
    unsigned i;
    for (i = 0u; i < NDB_PIN_DBUS_COUNT; i++)
        if (outv_[NDB_PIN_DBUS_BASE + i])
            b |= (uint8_t)(1u << i);
    return b;
}

/* Resolve what a READER sees on the shared DBUS this instant. Only ONE source
 * may drive it: the Pico (dir OUT), or exactly one /OE-enabled input latch.
 * Anything else = the bus floats to its pull-up (0xFF). This is the model's
 * whole reason to exist - a chunk/arbitration bug shows up right here. */
static uint8_t dbus_resolve(void)
{
    int lows = 0, sel = -1;

    if (dir_[NDB_PIN_DBUS_BASE] == GPIO_OUT)   /* Pico driving the bus */
        return dbus_pico_byte();

    /* Pico dir IN: an input latch drives if its /OE (active low) is asserted. */
    if (outv_[NDB_PIN_OE_IN_0] == 0) { lows++; sel = 0; }
    if (outv_[NDB_PIN_OE_IN_1] == 0) { lows++; sel = 1; }
    if (outv_[NDB_PIN_OE_IN_2] == 0) { lows++; sel = 2; }

    if (lows == 1)
        return (uint8_t)latch_in_[sel];
    return 0xFFu;              /* none (or contention) -> pull-up ones */
}

/* Is a pin one of the shared DBUS bits? */
static int is_dbus(unsigned pin)
{
    return pin >= NDB_PIN_DBUS_BASE &&
           pin <  NDB_PIN_DBUS_BASE + NDB_PIN_DBUS_COUNT;
}

/* --- shim gpio_* surface ----------------------------------------------- */

void gpio_init(unsigned pin)
{
    if (pin >= GM_NPINS) return;
    dir_[pin]  = GPIO_IN;      /* pico-sdk powers a pin up as an input */
    outv_[pin] = (pin == NDB_PIN_LE_INT) ? 1 : 0;   /* the module's 2.2 k pull-up */
}

void gpio_set_dir(unsigned pin, unsigned out)
{
    int was_active;
    if (pin >= GM_NPINS) return;
    was_active = int_oe_active();
    dir_[pin] = out ? GPIO_OUT : GPIO_IN;
    if (pin == NDB_PIN_OE_INT)
        int_note_enable(was_active);   /* catches "made it an output while LOW" */
}

void gpio_put(unsigned pin, int level)
{
    int lvl, old, was_active;
    if (pin >= GM_NPINS) return;

    was_active = int_oe_active();
    lvl = level ? 1 : 0;
    old = outv_[pin];
    outv_[pin] = lvl;

    if (pin == NDB_PIN_OE_INT)
        int_note_enable(was_active);

    /* Order of BD against our own strobes (within one poll):
     *  - BAPR~ may only go low with the address already driven on BD;
     *  - the BD drivers may only go off after every strobe is released. */
    if (pin == NDB_PIN_BAPR_OUT && old == 1 && lvl == 0 && !drives_low(NDB_PIN_BD_OE_BUS))
        order_bad_++;
    if (pin == NDB_PIN_BD_OE_BUS && old == 0 && lvl == 1 && strobe_out_low())
        order_bad_++;

    /* 74LVC574 output latch: capture the DBUS byte on the LE rising edge
     * (nd_bus_gpio's bd_drive24 pulses LOW->HIGH->LOW; capture on 0->1). */
    if (old == 0 && lvl == 1)
    {
        if      (pin == NDB_PIN_LE_OUT_0) latch_out_load(0);
        else if (pin == NDB_PIN_LE_OUT_1) latch_out_load(1);
        else if (pin == NDB_PIN_LE_OUT_2) latch_out_load(2);
        /* 4th latch (U16): LE_INT captures the DBUS byte. Bits 0-3 = the
         * interrupt mask (bit n = BINT level 10+n), bit 5 = CAPTURE. A change
         * of CAPTURE moves LATCH_CLK and may clock the input latches. */
        else if (pin == NDB_PIN_LE_INT)
        {
            const uint8_t byte    = dbus_pico_byte();
            const int     new_cap = (byte & NDB_INTLATCH_CAPTURE) ? 1 : 0;
            const int     bapr    = inv_[NDB_PIN_BAPR_IN];
            const int     old_clk = latch_clk(bapr, capture_bit_);
            const int     new_clk = latch_clk(bapr, new_cap);

            int_latch_ = byte & 0x0F;
            if (!old_clk && new_clk)
                cap_strobes_++;
            capture_bit_ = new_cap;
            latch_clock_edge(old_clk, new_clk);
        }
    }
}

void gpio_put_masked(uint32_t mask, uint32_t value)
{
    unsigned pin;
    for (pin = 0u; pin < 32u; pin++)
        if (mask & (1u << pin))
            outv_[pin] = (value >> pin) & 1u;
}

int gpio_get(unsigned pin)
{
    if (pin >= GM_NPINS) return 1;      /* unmapped -> released/high */
    if (is_dbus(pin))
        return (dbus_resolve() >> (pin - NDB_PIN_DBUS_BASE)) & 1u;
    if (dir_[pin] == GPIO_OUT)
        return outv_[pin] ? 1 : 0;      /* reading back our own drive */
    return inv_[pin] ? 1 : 0;           /* input: what the ND side drives */
}

uint32_t gpio_get_all(void)
{
    uint32_t w = 0u;
    unsigned pin;
    for (pin = 0u; pin < 32u; pin++)    /* bank 0; DBUS (12..19) lives here */
        if (gpio_get(pin))
            w |= (1u << pin);
    return w;
}

void busy_wait_us(uint64_t delay_us)
{
    (void)delay_us;                     /* untimed model - sequencing only */
}

/* --- test-facing model API --------------------------------------------- */

void gm_reset(void)
{
    unsigned i;
    for (i = 0u; i < GM_NPINS; i++)
    {
        dir_[i]  = GPIO_IN;
        outv_[i] = 0;
        inv_[i]  = 1;           /* open-drain / pulled-up lines idle HIGH */
    }
    /* LE_INT (GPIO3) has a fixed 2.2 k pull-up on the Olimex module and none
     * on LOKI (R10 removed): undriven it is HIGH. outv_ doubles as the pin's
     * level for the edge detection in gpio_put(), so start it at 1 - making
     * the pin an output HIGH is then no edge, as on the board. */
    outv_[NDB_PIN_LE_INT] = 1;
    /* The bus control inputs reach their GPIO through a 74LVC14 inverter
     * (U10/U11): a RELEASED bus line reads 0 at the pin, an asserted one 1. */
    inv_[NDB_PIN_BAPR_IN]    = 0;  inv_[NDB_PIN_BIOXE_IN]   = 0;
    inv_[NDB_PIN_BDAP_IN]    = 0;  inv_[NDB_PIN_BDRY_IN]    = 0;
    inv_[NDB_PIN_BMEM_IN]    = 0;  inv_[NDB_PIN_BINACK_IN]  = 0;
    inv_[NDB_PIN_BMCL_IN]    = 0;  inv_[NDB_PIN_BINPUT_IN]  = 0;
    inv_[NDB_PIN_INGRANT_IN] = 0;  inv_[NDB_PIN_INIDENT_IN] = 0;
    inv_[NDB_PIN_BERROR_IN]  = 0;
    latch_in_[0]  = latch_in_[1]  = latch_in_[2]  = 0xFF;   /* released BD */
    latch_out_[0] = latch_out_[1] = latch_out_[2] = 0x00;
    /* A real 74LVC574 powers up with UNDEFINED contents. Model that with a
     * non-zero garbage mask so a firmware that enables /OE_INT before flushing
     * a clean mask is caught (gm_int_latch_at_first_enable() != 0). */
    int_latch_ = 0x0B;
    int_first_enable_ = -1;
    capture_bit_ = 0;
    live_bd_     = 0xFFFFFFu;   /* BD released */
    cap_strobes_ = 0;
    order_bad_   = 0;
    for (i = 0u; i < 6u; i++)
        gm_io_bank0.intr[i] = 0u;
}

void gpio_acknowledge_irq(unsigned pin, uint32_t event_mask)
{
    if (pin >= GM_NPINS) return;
    gm_io_bank0.intr[pin / 8u] &= ~(event_mask << (4u * (pin % 8u)));
}

void gm_set_pin(unsigned pin, int level)
{
    int old;
    if (pin >= GM_NPINS) return;
    old = inv_[pin];
    inv_[pin] = level ? 1 : 0;

    /* The pad's edge detector: a pulse too short for any poll still leaves
     * its mark here. */
    if (!old && inv_[pin])
        gm_io_bank0.intr[pin / 8u] |= (GPIO_IRQ_EDGE_RISE << (4u * (pin % 8u)));
    if (old && !inv_[pin])
        gm_io_bank0.intr[pin / 8u] |= (GPIO_IRQ_EDGE_FALL << (4u * (pin % 8u)));

    /* BAPR~ on the bus clocks the input latches (through U10 and U19). */
    if (pin == NDB_PIN_BAPR_IN)
        latch_clock_edge(latch_clk(old, capture_bit_),
                         latch_clk(inv_[pin], capture_bit_));
}

void gm_set_bus_bd(uint32_t bd_raw24)
{
    live_bd_ = bd_raw24 & 0xFFFFFFu;
}

int gm_capture_strobes(void)
{
    return cap_strobes_;
}

int gm_order_violations(void)
{
    return order_bad_;
}

uint32_t gm_output_latch(void)
{
    return ((uint32_t)(latch_out_[2] & 0xFF) << 16) |
           ((uint32_t)(latch_out_[1] & 0xFF) <<  8) |
            (uint32_t)(latch_out_[0] & 0xFF);
}

/* The 4-bit interrupt mask currently held in the LE_INT latch (bit n = level
 * 10+n asserted). This is what the FPGA would invert onto BINT10..13. */
uint8_t gm_int_latch(void)
{
    return (uint8_t)(int_latch_ & 0x0F);
}

int gm_int_outputs_enabled(void)
{
    return int_oe_active();
}

uint8_t gm_int_bus(void)
{
    /* /OE_INT HIGH -> latch Hi-Z -> 10k pull-downs -> MOSFETs Q6-Q9 off -> released. */
    return int_oe_active() ? (uint8_t)(int_latch_ & 0x0F) : 0u;
}

int gm_int_latch_at_first_enable(void)
{
    return int_first_enable_;
}

int gm_bus_driven(void)
{
    return outv_[NDB_PIN_BD_OE_BUS] == 0;   /* /BD_OE_BUS LOW = 245 driving */
}

int gm_ctrl(unsigned pin)
{
    if (pin >= GM_NPINS) return 1;
    return outv_[pin];
}
