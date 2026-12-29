/**************************************************************************
** ND BUS PIO BACKEND ON THE RP2350 - see nd_bus_pio_hw.h.                **
**                                                                        **
** Three PIO blocks (RP2350B: a block reaches 32 pins from its GPIOBASE):  **
**   PIO0  base 0   ndb_load, ndb_dbus          DBUS, latch enables       **
**   PIO1  base 16  ndb_grant, ndb_cgate,       BREQ~, the two chain      **
**                  ndb_ichain                  enables                   **
**   PIO2  base 16  ndb_dma_cycle, ndb_berr,    strobes, BD drivers       **
**                  ndb_exec                                              **
** The pin mappings below must stay the same as pio_setup() in             **
** test/host/test_pio_bus.c: that is the configuration that was simulated. **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>

#include "pico/stdlib.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include "hardware/irq.h"
#include "hardware/sync.h"
#include "hardware/structs/io_bank0.h"   /* the raw edge bits: BMCL~ latch */

#include "nd_bus_pio_hw.h"
#include "nd_bus_pio.h"
#include "nd_bus_pins.h"
#include "nd_bus_engine.pio.h"

#define PIO_DATA    pio0
#define PIO_GRANT   pio1
#define PIO_CYCLE   pio2

/* Where each of the driver's state machines lives. */
typedef struct
{
    PIO  pio;
    uint sm;
    uint start;         /* address of its first instruction (the wrap target) */
} sm_slot;

static sm_slot g_sm[NDB_SM_COUNT];

#define BIT64(gpio)   (1ull << (gpio))

/* ---- the driver's interface --------------------------------------------- */

static bool ll_tx_put(void *ctx, ndb_sm sm, uint32_t word)
{
    (void)ctx;
    if (pio_sm_is_tx_fifo_full(g_sm[sm].pio, g_sm[sm].sm))
        return false;
    pio_sm_put(g_sm[sm].pio, g_sm[sm].sm, word);
    return true;
}

static bool ll_rx_get(void *ctx, ndb_sm sm, uint32_t *word)
{
    (void)ctx;
    if (pio_sm_is_rx_fifo_empty(g_sm[sm].pio, g_sm[sm].sm))
        return false;
    *word = pio_sm_get(g_sm[sm].pio, g_sm[sm].sm);
    return true;
}

/* Back to the first instruction with empty FIFOs and shift registers. The
 * JMP drives the side-set pins of the two state machines with a mandatory
 * side-set, so it must carry each one's IDLE level: ndb_load side 0 (LE_OUT
 * low), ndb_dbus side 1 (LE_INT high). A JMP with side 0 on ndb_dbus would
 * pull LE_INT low and its first instruction would raise it again with DBUS
 * not driven: U16 would take a stray byte onto the BINT lines.
 * X and Y keep their contents. */
static void ll_restart(void *ctx, ndb_sm sm)
{
    const sm_slot *s = &g_sm[sm];

    (void)ctx;
    pio_sm_set_enabled(s->pio, s->sm, false);
    pio_sm_clear_fifos(s->pio, s->sm);
    pio_sm_restart(s->pio, s->sm);
    if (sm == NDB_SM_DBUS)
        pio_sm_exec(s->pio, s->sm, pio_encode_jmp(s->start) | pio_encode_sideset(1u, 1u));   /* LE_INT stays high */
    else
        pio_sm_exec(s->pio, s->sm, pio_encode_jmp(s->start));
    pio_sm_set_enabled(s->pio, s->sm, true);
}

/* The whole engine back to idle (see nd_bus_pio_ll.reset_all). Stopped
 * first, so no state machine can set or take a flag while the flags are
 * cleared; restarted as ll_restart() does each one; started last. */
static void ll_reset_all(void *ctx)
{
    static const PIO blocks[3] = { PIO_DATA, PIO_GRANT, PIO_CYCLE };
    unsigned i, f;

    (void)ctx;
    for (i = 0u; i < NDB_SM_COUNT; i++)
        pio_sm_set_enabled(g_sm[i].pio, g_sm[i].sm, false);
    for (i = 0u; i < 3u; i++)
        for (f = 0u; f < 8u; f++)
            pio_interrupt_clear(blocks[i], f);
    for (i = 0u; i < NDB_SM_COUNT; i++)
    {
        const sm_slot *s = &g_sm[i];

        pio_sm_clear_fifos(s->pio, s->sm);
        pio_sm_restart(s->pio, s->sm);
        if (i == (unsigned)NDB_SM_DBUS)
            pio_sm_exec(s->pio, s->sm, pio_encode_jmp(s->start) | pio_encode_sideset(1u, 1u));   /* LE_INT stays high */
        else
            pio_sm_exec(s->pio, s->sm, pio_encode_jmp(s->start));
    }
    for (i = 0u; i < NDB_SM_COUNT; i++)
        pio_sm_set_enabled(g_sm[i].pio, g_sm[i].sm, true);
}

/* X of a state machine that is waiting (ndb_dbus at "wait 1 irq 1", with an
 * empty TX FIFO: the driver guarantees both). The word goes through the FIFO
 * and the output shift register, which the program reloads before use. */
static void ll_set_x(void *ctx, ndb_sm sm, uint32_t value)
{
    const sm_slot *s = &g_sm[sm];

    (void)ctx;
    pio_sm_put(s->pio, s->sm, value);
    pio_sm_exec(s->pio, s->sm, pio_encode_pull(false, false));
    pio_sm_exec(s->pio, s->sm, pio_encode_mov(pio_x, pio_osr));
}

static bool ll_flag(void *ctx, ndb_flag flag)
{
    (void)ctx;
    return pio_interrupt_get(PIO_CYCLE, (uint)flag);
}

static void ll_flag_clear(void *ctx, ndb_flag flag)
{
    (void)ctx;
    pio_interrupt_clear(PIO_CYCLE, (uint)flag);
}

static bool ll_pin(void *ctx, unsigned gpio)
{
    (void)ctx;
    return gpio_get(gpio);
}

/* C's wish for the IDENT chain, one word: 1 = blocked, 0 = open. ndb_ichain
 * applies it at the next BAPR~ falling edge. */
static bool ll_chain_request(void *ctx, bool block)
{
    const sm_slot *s = &g_sm[NDB_SM_ICHAIN];

    (void)ctx;
    if (pio_sm_is_tx_fifo_full(s->pio, s->sm))
        return false;
    pio_sm_put(s->pio, s->sm, block ? 1u : 0u);
    return true;
}

/* Open the IDENT chain now (the late re-open of a search that is not ours,
 * an engine reset). Stopped first, so the program cannot put an old wish
 * back between these steps: FIFO emptied, X = 0 (its "pull noblock" on an
 * empty FIFO then reloads 0), the pin open through SET, back to the start. */
static void ll_chain_open_now(void *ctx)
{
    const sm_slot *s = &g_sm[NDB_SM_ICHAIN];

    (void)ctx;
    pio_sm_set_enabled(s->pio, s->sm, false);
    pio_sm_clear_fifos(s->pio, s->sm);
    pio_sm_restart(s->pio, s->sm);
    pio_sm_exec(s->pio, s->sm, pio_encode_set(pio_x, 0u));
    pio_sm_exec(s->pio, s->sm, pio_encode_set(pio_pins, 0u));
    pio_sm_exec(s->pio, s->sm, pio_encode_jmp(s->start));
    pio_sm_set_enabled(s->pio, s->sm, true);
}

/* Every bus pin the PIO drives back to its idle level. Called by the driver
 * right after it restarted the state machines, so each one is stopped at its
 * first instruction and an instruction can be slipped in:
 *   ndb_load       DBUS back to inputs (and side 0: LE_OUT low)
 *   ndb_dbus       input latches off DBUS (and side 1: LE_INT high, its idle level)
 *   ndb_grant      BREQ~ released, grant chain passes
 *   ndb_dma_cycle  the four strobes released, BD drivers off
 * The IDENT chain enable is ndb_ichain's and is opened by the driver. */
static void ll_release_bus(void *ctx)
{
    (void)ctx;
    pio_sm_exec(g_sm[NDB_SM_LOAD].pio,  g_sm[NDB_SM_LOAD].sm,  pio_encode_mov(pio_pindirs, pio_null));
    pio_sm_exec(g_sm[NDB_SM_DBUS].pio,  g_sm[NDB_SM_DBUS].sm,  pio_encode_set(pio_pins, 0x7u) | pio_encode_sideset(1u, 1u));
    pio_sm_exec(g_sm[NDB_SM_GRANT].pio, g_sm[NDB_SM_GRANT].sm, pio_encode_set(pio_pins, 0x1u));
    pio_sm_exec(g_sm[NDB_SM_CYCLE].pio, g_sm[NDB_SM_CYCLE].sm,
                pio_encode_mov_not(pio_pins, pio_null) | pio_encode_sideset_opt(1u, 1u));
}

/* BMCL~ since the last call. The pad's edge detector keeps a rising edge in
 * the RAW interrupt register (IO_BANK0 INTR) until a 1 is written to it,
 * whether or not an interrupt is enabled. Our own handler is registered as a
 * raw one, so the SDK's shared GPIO handler never acknowledges it behind our back. The
 * pin is behind the 74LVC14: BMCL~ falling on the bus = rising at the pin.
 * Read, then cleared: two edges between two calls count as one, which is
 * what a master clear is anyway. Same mechanism as the polled backend's
 * BERROR~ latch (nd_bus_gpio.c). */
#define BMCL_INTR_WORD   (NDB_PIN_BMCL_IN / 8u)
#define BMCL_INTR_BIT    ((uint32_t)GPIO_IRQ_EDGE_RISE << (4u * (NDB_PIN_BMCL_IN % 8u)))

static bool ll_mcl_latched(void *ctx)
{
    (void)ctx;
    if ((io_bank0_hw->intr[BMCL_INTR_WORD] & BMCL_INTR_BIT) == 0u)
        return false;
    gpio_acknowledge_irq(NDB_PIN_BMCL_IN, GPIO_IRQ_EDGE_RISE);
    return true;
}

/* The falling edges of BIOXE~, BINIDENT~ and BDAP~ (rising at the pins), same latch. */
#define EDGE_WORD(gpio)  ((gpio) / 8u)
#define EDGE_BIT(gpio)   ((uint32_t)GPIO_IRQ_EDGE_RISE << (4u * ((gpio) % 8u)))

static unsigned ll_strobe_edges(void *ctx)
{
    unsigned seen = 0u;

    (void)ctx;
    if (io_bank0_hw->intr[EDGE_WORD(NDB_PIN_BIOXE_IN)] & EDGE_BIT(NDB_PIN_BIOXE_IN))
    {
        io_bank0_hw->intr[EDGE_WORD(NDB_PIN_BIOXE_IN)] = EDGE_BIT(NDB_PIN_BIOXE_IN);
        seen |= NDB_EDGE_BIOXE;
    }
    if (io_bank0_hw->intr[EDGE_WORD(NDB_PIN_INIDENT_IN)] & EDGE_BIT(NDB_PIN_INIDENT_IN))
    {
        io_bank0_hw->intr[EDGE_WORD(NDB_PIN_INIDENT_IN)] = EDGE_BIT(NDB_PIN_INIDENT_IN);
        seen |= NDB_EDGE_INIDENT;
    }
    if (io_bank0_hw->intr[EDGE_WORD(NDB_PIN_BDAP_IN)] & EDGE_BIT(NDB_PIN_BDAP_IN))
    {
        io_bank0_hw->intr[EDGE_WORD(NDB_PIN_BDAP_IN)] = EDGE_BIT(NDB_PIN_BDAP_IN);
        seen |= NDB_EDGE_BDAP;
    }
    return seen;
}

/* ndb_ichain's note of the last BAPR~ edge: entry 0 of its RX FIFO, a register. */
static uint32_t ll_bapr_lines(void *ctx)
{
    const sm_slot *s = &g_sm[NDB_SM_ICHAIN];

    (void)ctx;
    return s->pio->rxf_putget[s->sm][0];
}

static uint32_t ll_lock(void *ctx)
{
    (void)ctx;
    return save_and_disable_interrupts();
}

static void ll_unlock(void *ctx, uint32_t was)
{
    (void)ctx;
    restore_interrupts(was);
}

static const nd_bus_pio_ll g_ll = {
    .ctx           = NULL,
    .tx_put        = ll_tx_put,
    .rx_get        = ll_rx_get,
    .restart       = ll_restart,
    .reset_all     = ll_reset_all,
    .set_x         = ll_set_x,
    .flag          = ll_flag,
    .flag_clear    = ll_flag_clear,
    .pin           = ll_pin,
    .chain_request = ll_chain_request,
    .chain_open_now = ll_chain_open_now,
    .release_bus   = ll_release_bus,
    .mcl_latched   = ll_mcl_latched,
    .strobe_edges  = ll_strobe_edges,
    .bapr_lines    = ll_bapr_lines,
    .lock          = ll_lock,
    .unlock        = ll_unlock
};

/* ---- set-up ---------------------------------------------------------------- */

static void input_pin(uint gpio)
{
    gpio_init(gpio);                    /* SIO function, input, input buffer on:  *
                                         * the PIO reads the pad whatever the      *
                                         * function, and gpio_get() works too      */
    gpio_disable_pulls(gpio);           /* each is driven by a 74LVC14A */
}

static void slot(ndb_sm which, PIO pio, uint sm, uint offset, uint wrap_target)
{
    g_sm[which].pio   = pio;
    g_sm[which].sm    = sm;
    g_sm[which].start = offset + wrap_target;
    pio_sm_claim(pio, sm);
}

void nd_bus_pio_hw_init(void)
{
    static const uint inputs[] = {
        NDB_PIN_BAPR_IN, NDB_PIN_BIOXE_IN, NDB_PIN_BDAP_IN, NDB_PIN_BDRY_IN,
        NDB_PIN_BMEM_IN, NDB_PIN_BINACK_IN, NDB_PIN_BMCL_IN, NDB_PIN_BINPUT_IN,
        NDB_PIN_INGRANT_IN, NDB_PIN_INIDENT_IN, NDB_PIN_BERROR_IN
    };
    const uint64_t data_out  = BIT64(NDB_PIN_LE_OUT_0) | BIT64(NDB_PIN_LE_OUT_1) | BIT64(NDB_PIN_LE_OUT_2) |
                               BIT64(NDB_PIN_OE_IN_0) | BIT64(NDB_PIN_OE_IN_1) | BIT64(NDB_PIN_OE_IN_2) |
                               BIT64(NDB_PIN_LE_INT);
    const uint64_t data_high = BIT64(NDB_PIN_OE_IN_0) | BIT64(NDB_PIN_OE_IN_1) | BIT64(NDB_PIN_OE_IN_2) |
                               BIT64(NDB_PIN_LE_INT);      /* rests HIGH, like its pull-up: no edge */
    const uint64_t dbus      = (uint64_t)NDB_DBUS_MASK;
    const uint64_t grant_out = BIT64(NDB_PIN_BREQ_OUT) | BIT64(NDB_PIN_OE_DAISY_GRANT) | BIT64(NDB_PIN_OE_DAISY_IDENT);
    const uint64_t grant_high = BIT64(NDB_PIN_BREQ_OUT);
    const uint64_t cycle_out = BIT64(NDB_PIN_BAPR_OUT) | BIT64(NDB_PIN_BDRY_OUT) | BIT64(NDB_PIN_BINPUT_OUT) |
                               BIT64(NDB_PIN_BDAP_OUT) | BIT64(NDB_PIN_BD_OE_BUS);
    pio_sm_config c;
    uint off, gpio, i;

    /* 1. Inputs, and the one pin C keeps: /OE of the interrupt latch, HIGH =
     *    its outputs off. U16 powers up with anything in it; the outputs go
     *    on only after "no interrupt" has been written (step 6). */
    for (i = 0u; i < sizeof inputs / sizeof inputs[0]; i++)
        input_pin(inputs[i]);
    /* Forget a BMCL~ edge from before we were listening. A BMCL~ that is
     * still asserted is seen by its level in the first poll. */
    gpio_acknowledge_irq(NDB_PIN_BMCL_IN, GPIO_IRQ_EDGE_RISE);
    gpio_init(NDB_PIN_OE_INT);
    gpio_put(NDB_PIN_OE_INT, 1);
    gpio_set_dir(NDB_PIN_OE_INT, GPIO_OUT);

    /* 2. The pin windows. Must be set before a program is loaded. */
    pio_set_gpio_base(PIO_DATA, 0u);
    pio_set_gpio_base(PIO_GRANT, 16u);
    pio_set_gpio_base(PIO_CYCLE, 16u);

    /* 3. Programs and state machines (all still stopped). */

    /* ndb_load: OUT = DBUS, SIDE = LE_OUT_0..2 */
    off = (uint)pio_add_program(PIO_DATA, &ndb_load_program);
    slot(NDB_SM_LOAD, PIO_DATA, 0u, off, ndb_load_wrap_target);
    c = ndb_load_program_get_default_config(off);
    sm_config_set_out_pins(&c, NDB_PIN_DBUS_BASE, NDB_PIN_DBUS_COUNT);
    sm_config_set_sideset_pins(&c, NDB_PIN_LE_OUT_0);
    sm_config_set_out_shift(&c, true, false, 32u);
    pio_sm_init(PIO_DATA, 0u, g_sm[NDB_SM_LOAD].start, &c);

    /* ndb_dbus: OUT = DBUS, IN = DBUS + the four bus bits, SET = OE_IN_0..2,
     * SIDE = LE_INT, STATUS = IRQ flag 7 of this block */
    off = (uint)pio_add_program(PIO_DATA, &ndb_dbus_program);
    slot(NDB_SM_DBUS, PIO_DATA, 1u, off, ndb_dbus_wrap_target);
    c = ndb_dbus_program_get_default_config(off);
    sm_config_set_out_pins(&c, NDB_PIN_DBUS_BASE, NDB_PIN_DBUS_COUNT);
    sm_config_set_in_pins(&c, NDB_PIN_READ_BASE);
    sm_config_set_set_pins(&c, NDB_PIN_OE_IN_0, 3u);
    sm_config_set_sideset_pins(&c, NDB_PIN_LE_INT);
    sm_config_set_out_shift(&c, true, false, 16u);      /* jmp !osre: after the two U16 bytes */
    sm_config_set_in_shift(&c, true, true, 32u);        /* autopush */
    sm_config_set_mov_status(&c, STATUS_IRQ_SET, 7u);
    pio_sm_init(PIO_DATA, 1u, g_sm[NDB_SM_DBUS].start, &c);

    /* ndb_grant: SET = BREQ_OUT + OE_DAISY_GRANT, IN = BMEM alone, JMP = INGRANT */
    off = (uint)pio_add_program(PIO_GRANT, &ndb_grant_program);
    slot(NDB_SM_GRANT, PIO_GRANT, 0u, off, ndb_grant_wrap_target);
    c = ndb_grant_program_get_default_config(off);
    sm_config_set_set_pins(&c, NDB_PIN_BREQ_OUT, 2u);
    sm_config_set_in_pins(&c, NDB_PIN_BMEM_IN);
    sm_config_set_in_pin_count(&c, 1u);
    sm_config_set_jmp_pin(&c, NDB_PIN_INGRANT_IN);
    pio_sm_init(PIO_GRANT, 0u, g_sm[NDB_SM_GRANT].start, &c);

    /* ndb_cgate: no pins */
    off = (uint)pio_add_program(PIO_GRANT, &ndb_cgate_program);
    slot(NDB_SM_CGATE, PIO_GRANT, 1u, off, ndb_cgate_wrap_target);
    c = ndb_cgate_program_get_default_config(off);
    sm_config_set_out_shift(&c, true, false, 32u);
    pio_sm_init(PIO_GRANT, 1u, g_sm[NDB_SM_CGATE].start, &c);

    /* ndb_ichain: OUT and SET = OE_DAISY_IDENT, JMP = BAPR_IN (1 = BAPR~
     * low), IN from BAPR_IN (the note for C), no autopull (it pulls itself,
     * without blocking). Starts at its wrap target. */
    off = (uint)pio_add_program(PIO_GRANT, &ndb_ichain_program);
    slot(NDB_SM_ICHAIN, PIO_GRANT, 2u, off, ndb_ichain_wrap_target);
    c = ndb_ichain_program_get_default_config(off);
    sm_config_set_out_pins(&c, NDB_PIN_OE_DAISY_IDENT, 1u);
    sm_config_set_set_pins(&c, NDB_PIN_OE_DAISY_IDENT, 1u);
    sm_config_set_in_pins(&c, NDB_PIN_BAPR_IN);
    sm_config_set_jmp_pin(&c, NDB_PIN_BAPR_IN);
    sm_config_set_out_shift(&c, true, false, 32u);
    pio_sm_init(PIO_GRANT, 2u, g_sm[NDB_SM_ICHAIN].start, &c);

    /* ndb_dma_cycle: OUT = BAPR, BDRY, BINPUT, BDAP; SIDE = BD_OE_BUS;
     * IN from BDRY_IN (pin 29 of that window is BAPR_IN) */
    off = (uint)pio_add_program(PIO_CYCLE, &ndb_dma_cycle_program);
    slot(NDB_SM_CYCLE, PIO_CYCLE, 0u, off, ndb_dma_cycle_wrap_target);
    c = ndb_dma_cycle_program_get_default_config(off);
    sm_config_set_out_pins(&c, NDB_PIN_BAPR_OUT, 4u);
    sm_config_set_sideset_pins(&c, NDB_PIN_BD_OE_BUS);
    sm_config_set_in_pins(&c, NDB_PIN_BDRY_IN);
    sm_config_set_out_shift(&c, true, false, 32u);
    pio_sm_init(PIO_CYCLE, 0u, g_sm[NDB_SM_CYCLE].start, &c);

    /* ndb_berr: IN = BERROR_IN */
    off = (uint)pio_add_program(PIO_CYCLE, &ndb_berr_program);
    slot(NDB_SM_BERR, PIO_CYCLE, 1u, off, ndb_berr_wrap_target);
    c = ndb_berr_program_get_default_config(off);
    sm_config_set_in_pins(&c, NDB_PIN_BERROR_IN);
    pio_sm_init(PIO_CYCLE, 1u, g_sm[NDB_SM_BERR].start, &c);

    /* ndb_exec: SET = BDRY_OUT + BINPUT_OUT, SIDE = BD_OE_BUS, IN from
     * BIOXE_IN (pin 1 = BDAP_IN, pin 13 = BINACK_IN, pin 17 = INIDENT_IN), autopull, the TX
     * FIFO 8 words deep */
    off = (uint)pio_add_program(PIO_CYCLE, &ndb_exec_program);
    slot(NDB_SM_EXEC, PIO_CYCLE, 2u, off, ndb_exec_wrap_target);
    c = ndb_exec_program_get_default_config(off);
    sm_config_set_set_pins(&c, NDB_PIN_BDRY_OUT, 2u);
    sm_config_set_sideset_pins(&c, NDB_PIN_BD_OE_BUS);
    sm_config_set_in_pins(&c, NDB_PIN_BIOXE_IN);
    sm_config_set_out_shift(&c, true, true, 32u);
    sm_config_set_fifo_join(&c, PIO_FIFO_JOIN_TX);
    pio_sm_init(PIO_CYCLE, 2u, g_sm[NDB_SM_EXEC].start, &c);

    /* 4. Idle levels and directions in the PIO's own pin registers FIRST,
     *    then the pins are handed to the PIO: no pin changes level on the
     *    way. Until here the board's own resistors hold every enable off. */
    pio_sm_set_pins_with_mask64(PIO_DATA, 0u, data_high, data_out | dbus);
    pio_sm_set_pindirs_with_mask64(PIO_DATA, 0u, data_out, data_out | dbus);        /* DBUS: inputs */
    pio_sm_set_pins_with_mask64(PIO_GRANT, 0u, grant_high, grant_out);
    pio_sm_set_pindirs_with_mask64(PIO_GRANT, 0u, grant_out, grant_out);
    pio_sm_set_pins_with_mask64(PIO_CYCLE, 0u, cycle_out, cycle_out);               /* all released / off */
    pio_sm_set_pindirs_with_mask64(PIO_CYCLE, 0u, cycle_out, cycle_out);

    for (gpio = 0u; gpio < 48u; gpio++)
    {
        if (((data_out | dbus) >> gpio) & 1u)
            pio_gpio_init(PIO_DATA, gpio);
        else if ((grant_out >> gpio) & 1u)
            pio_gpio_init(PIO_GRANT, gpio);
        else if ((cycle_out >> gpio) & 1u)
            pio_gpio_init(PIO_CYCLE, gpio);
    }

    /* 5. No flag left over, then everything runs. */
    for (i = 0u; i < 8u; i++)
    {
        pio_interrupt_clear(PIO_DATA, i);
        pio_interrupt_clear(PIO_GRANT, i);
        pio_interrupt_clear(PIO_CYCLE, i);
    }
    pio_set_sm_mask_enabled(PIO_DATA, 0x3u, true);
    pio_set_sm_mask_enabled(PIO_CYCLE, 0x7u, true);
    pio_set_sm_mask_enabled(PIO_GRANT, 0x7u, true);

    /* 6. The driver: chain open, "no interrupt" into U16 (well under a
     *    microsecond). Only then the latch outputs go on. */
    nd_bus_pio_init(&g_ll);
    busy_wait_us(50u);
    gpio_put(NDB_PIN_OE_INT, 0);
}

/* ---- the interrupts ----------------------------------------------------------- *
 * Five causes, one handler, one step of the driver's state machine each:
 *   pads   BIOXE~, BINIDENT~, BMCL~ fell           IO_IRQ_BANK0
 *          BDAP~ too, only if the devices have memory: it falls in every
 *          memory cycle on the bus
 *   PIO0   ndb_dbus delivered a word (RX FIFO)     PIO0_IRQ_0
 *   PIO2   our DMA cycle ended (RX FIFO),
 *          an answer script ended (flag 3)         PIO2_IRQ_0
 * Priority 0, above configMAX_SYSCALL_INTERRUPT_PRIORITY: nothing in FreeRTOS
 * can hold it up, and so the handler may call nothing of FreeRTOS. All on one
 * priority: they do not interrupt each other. */
static void bus_isr(void)
{
    nd_bus_pio_event();
}

/* The vector table is shared by both cores, so core 0 comes here too, for its
 * own pins (the ESP32 link). The pads' enables are per core. */
static void bus_pad_isr(void)
{
    if (get_core_num() == 1u)
        nd_bus_pio_event();
}

void nd_bus_pio_hw_start(const nd_bus_slave_dev *dev)
{
    static const uint pads[] = { NDB_PIN_BIOXE_IN, NDB_PIN_INIDENT_IN, NDB_PIN_BMCL_IN, NDB_PIN_BDAP_IN };
    const uint n = (dev->mem_claims != NULL) ? 4u : 3u;
    uint64_t mask = 0u;
    uint i;

    hard_assert(get_core_num() == 1u);
    nd_bus_pio_poll(dev);               /* binds the devices */

    pio_set_irq0_source_enabled(PIO_DATA,  pio_get_rx_fifo_not_empty_interrupt_source(g_sm[NDB_SM_DBUS].sm), true);
    pio_set_irq0_source_enabled(PIO_CYCLE, pio_get_rx_fifo_not_empty_interrupt_source(g_sm[NDB_SM_CYCLE].sm), true);
    pio_set_irq0_source_enabled(PIO_CYCLE, pis_interrupt3, true);       /* NDB_FLAG_SCRIPT_DONE */
    irq_set_exclusive_handler(PIO0_IRQ_0, bus_isr);
    irq_set_exclusive_handler(PIO2_IRQ_0, bus_isr);

    for (i = 0u; i < n; i++)
        mask |= BIT64(pads[i]);
    gpio_add_raw_irq_handler_masked64(mask, bus_pad_isr);
    for (i = 0u; i < n; i++)
        gpio_set_irq_enabled(pads[i], GPIO_IRQ_EDGE_RISE, true);

    irq_set_priority(PIO0_IRQ_0, 0u);
    irq_set_priority(PIO2_IRQ_0, 0u);
    irq_set_priority(IO_IRQ_BANK0, 0u);
    irq_set_enabled(PIO0_IRQ_0, true);
    irq_set_enabled(PIO2_IRQ_0, true);
    irq_set_enabled(IO_IRQ_BANK0, true);
}
