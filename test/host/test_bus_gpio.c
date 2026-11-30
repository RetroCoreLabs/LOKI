/**************************************************************************
** HOST TEST - nd_bus_gpio.c: the real-pins backend over a latch model     **
**                                                                       **
** Runs the UNCHANGED src/bus/nd_bus_gpio.c (the bit-bang Phase-E backend, **
** NDM_ENABLE_BUSGPIO=1) against the in-memory 74LVC574 model              **
** (gpio_model.c) reached through the gpio_* shim. The test plays the CPU / **
** ND-bus side: it drives the sampled bus control lines + loads the input   **
** latches, polls nd_bus_gpio_poll(), and checks that the 3-chunk latch     **
** plumbing reassembles reads, loads writes, and drives the bus exactly as  **
** the verified nd_bus_slave handshake demands.                            **
**                                                                       **
** This is Tier 0.5 of docs/design/TANG-LATCH-EMULATION.md: it proves the   **
** LE_OUT/OE_IN chunk SEQUENCING + /BD_OE_BUS arbitration + DBUS direction  **
** flips on the host, with no Verilog, before any of it meets silicon.      **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>

#include "td_test.h"
#include "gpio_model.h"
#include "nd_bus_pins.h"
#include "nd_bus_gpio.h"
#include "nd_bus_slave.h"

/* Raw (active-low) BD for a logical value: the slave de-inverts (~x) itself. */
#define INV(x)  ((~(uint32_t)(x)) & 0xFFFFFFu)

/* Sampled-line levels: 1 = released/high, 0 = asserted/low (active low). */
#define REL 1
#define ASR 0

/* --- a tiny device the slave dispatches to ----------------------------- *
 * Claims one register pair (0x2040 read / 0x2041 write) so a read exercises
 * TWO input-latch chunks (bytes 0 and 1), proving chunk order is not swapped. */
#define DEV_RD_ADDR   0x2040u    /* even -> READ  */
#define DEV_WR_ADDR   0x2041u    /* odd  -> WRITE */
#define DEV_RD_DATA   0x1234u
#define DEV_IDENT_LVL 11u
#define DEV_IDENT_CODE 0x0055u

typedef struct
{
    uint32_t last_read_addr;
    uint32_t last_write_addr;
    uint16_t last_write_data;
    uint16_t last_ident_level;
} test_dev;

static bool dv_claims(void *ctx, uint32_t a)
{
    (void)ctx;
    return a == DEV_RD_ADDR || a == DEV_WR_ADDR;
}
static uint16_t dv_read(void *ctx, uint32_t a)
{
    ((test_dev *)ctx)->last_read_addr = a;
    return DEV_RD_DATA;
}
static void dv_write(void *ctx, uint32_t a, uint16_t d)
{
    test_dev *s = (test_dev *)ctx;
    s->last_write_addr = a;
    s->last_write_data = d;
}
static uint16_t dv_ident(void *ctx, uint16_t level)
{
    ((test_dev *)ctx)->last_ident_level = level;
    return (level == DEV_IDENT_LVL) ? DEV_IDENT_CODE : 0u;
}

static test_dev          g_dev_state;
static nd_bus_slave_dev  g_dev = {
    dv_claims, dv_read, dv_write, dv_ident, &g_dev_state
};

/* Present one set of bus WIRE levels (1 = released, 0 = asserted) + input-latch
 * contents, then poll. The control inputs reach the GPIOs through the 74LVC14
 * inverters (U10/U11), so the pin level is the inverse of the wire level. */
static void poll_cycle(int bapr, int bioxe, int binack, int ident, uint32_t raw)
{
    gm_set_pin(NDB_PIN_BAPR_IN,    !bapr);
    gm_set_pin(NDB_PIN_BIOXE_IN,   !bioxe);
    gm_set_pin(NDB_PIN_BINACK_IN,  !binack);
    gm_set_pin(NDB_PIN_INIDENT_IN, !ident);
    gm_set_input_latch(raw);
    nd_bus_gpio_poll(&g_dev);
}

int main(void)
{
    gm_reset();
    nd_bus_gpio_init();     /* drives every pin to its safe state via the model */

    /* Sanity: nothing driven at rest. */
    CHECK(!gm_bus_driven(), "idle: bus not driven after init");

    /* =================== IOX READ (0x2040 -> 0x1234) =================== *
     * BAPR(addr) -> BIOXE(data phase) -> BINACK(drive data) -> BIOXE rise. */
    poll_cycle(ASR, REL, REL, REL, INV(DEV_RD_ADDR));   /* BAPR falling: capture */
    poll_cycle(REL, ASR, REL, REL, INV(DEV_RD_ADDR));   /* BIOXE falling */
    CHECK(gm_ctrl(NDB_PIN_BINPUT_OUT) == 0,
          "read: BINPUT asserted in the data phase");

    poll_cycle(REL, ASR, ASR, REL, INV(DEV_RD_ADDR));   /* BINACK falling: answer */
    CHECK(gm_bus_driven(), "read: 245 drives BD on BINACK");
    CHECK_EQ(gm_output_latch(), INV(DEV_RD_DATA),
             "read: inverted read data reassembled in the 3 output latches");
    CHECK(gm_ctrl(NDB_PIN_BDRY_OUT) == 0, "read: BDRY asserted");
    CHECK(gm_ctrl(NDB_PIN_BDAP_OUT) == 1, "read: BDAP left released (only a DMA master drives it)");
    CHECK_EQ(g_dev_state.last_read_addr, DEV_RD_ADDR,
             "read: device saw the logical addr (chunk read + de-invert)");

    poll_cycle(REL, REL, ASR, REL, INV(DEV_RD_ADDR));   /* BIOXE rising: release */
    CHECK(!gm_bus_driven(), "read: bus released after the cycle");
    CHECK(gm_ctrl(NDB_PIN_BDRY_OUT) == 1, "read: BDRY released");

    /* =================== IOX WRITE (0x2041 <- 0x55AA) ================== */
    poll_cycle(ASR, REL, REL, REL, INV(DEV_WR_ADDR));   /* BAPR falling: capture */
    poll_cycle(REL, ASR, REL, REL, INV(0x55AAu));       /* BIOXE falling: data on BD */
    CHECK_EQ(g_dev_state.last_write_addr, DEV_WR_ADDR, "write: device saw the addr");
    CHECK_EQ(g_dev_state.last_write_data, 0x55AAu,
             "write: device saw the data (chunk read + de-invert)");
    CHECK(gm_ctrl(NDB_PIN_BDRY_OUT) == 0, "write: BDRY asserted (accepted)");
    CHECK(!gm_bus_driven(), "write: we never drive BD on a write");

    poll_cycle(REL, REL, REL, REL, INV(0x55AAu));       /* BIOXE rising: release */
    CHECK(gm_ctrl(NDB_PIN_BDRY_OUT) == 1, "write: BDRY released");

    /* ===================== IDENT (level 11 -> code) =================== *
     * The level is the address captured at BAPR (0011 octal = 9), decoded
     * by the slave's 004/011/022/043 table; OUTIDENT then polls it. */
    poll_cycle(ASR, REL, REL, REL, INV(0011u));         /* BAPR falling: addr=011 */
    poll_cycle(REL, REL, REL, ASR, INV(0011u));         /* OUTIDENT falling: poll */
    CHECK_EQ(g_dev_state.last_ident_level, DEV_IDENT_LVL,
             "ident: slave decoded octal 011 -> level 11");
    CHECK(gm_bus_driven(), "ident: 245 drives the ident code");
    CHECK_EQ(gm_output_latch(), INV(DEV_IDENT_CODE),
             "ident: inverted ident code in the output latches");
    CHECK(gm_ctrl(NDB_PIN_BINPUT_OUT) == 0, "ident: BINPUT asserted");

    poll_cycle(REL, REL, REL, REL, INV(0011u));         /* OUTIDENT rising: release */
    CHECK(!gm_bus_driven(), "ident: bus released after the poll");

    /* ===================== INTERRUPTS via LE_INT ===================== *
     * BINT10..13 are LATCHED, not dedicated pins: nd_bus_gpio_set_int writes a
     * 4-bit mask onto DBUS and pulses LE_INT, capturing it into the 4th 574.
     * gm_int_latch() returns what that latch holds (bit n = level 10+n). This
     * proves the mask maintenance + the DBUS+strobe path (not 4 GPIO). */
    CHECK_EQ(gm_int_latch(), 0x0u, "int: all released after init");

    /* /OE_INT (GPIO40): the latch powers up with garbage (model: 0x0B), so init
     * must flush mask 0 BEFORE enabling the latch outputs - the backplane must
     * never see a random BINT at boot. */
    CHECK_EQ(gm_int_latch_at_first_enable(), 0,
             "int: latch held mask 0 the first time /OE_INT enabled (no boot glitch)");
    CHECK(gm_int_outputs_enabled(), "int: latch outputs enabled after init");
    CHECK_EQ(gm_int_bus(), 0x0u, "int: no BINT line asserted on the bus after init");

    nd_bus_gpio_set_int(11u, true);                     /* assert level 11 -> bit1 */
    CHECK_EQ(gm_int_latch(), 0x2u, "int: level 11 asserted (bit1) via LE_INT latch");
    CHECK_EQ(gm_int_bus(), 0x2u, "int: level 11 reaches the bus (outputs enabled)");

    nd_bus_gpio_set_int(13u, true);                     /* add level 13 -> bit3 */
    CHECK_EQ(gm_int_latch(), 0xAu, "int: levels 11+13 held together (mask 0b1010)");

    nd_bus_gpio_set_int(10u, true);                     /* add level 10 -> bit0 */
    nd_bus_gpio_set_int(12u, true);                     /* add level 12 -> bit2 */
    CHECK_EQ(gm_int_latch(), 0xFu, "int: all four levels asserted (mask 0b1111)");

    nd_bus_gpio_set_int(11u, false);                    /* clear just level 11 */
    CHECK_EQ(gm_int_latch(), 0xDu, "int: clearing level 11 leaves 10+12+13 (0b1101)");

    /* Out-of-range levels are ignored, mask unchanged. */
    nd_bus_gpio_set_int(9u,  true);
    nd_bus_gpio_set_int(14u, true);
    CHECK_EQ(gm_int_latch(), 0xDu, "int: levels outside 10..13 ignored");

    /* /OE_INT kill switch: release ALL BINT lines at once without losing the
     * stored mask, then restore it. */
    nd_bus_gpio_int_outputs(false);
    CHECK(!gm_int_outputs_enabled(), "int: /OE_INT HIGH disables the latch outputs");
    CHECK_EQ(gm_int_bus(), 0x0u, "int: all BINT lines released while disabled");
    CHECK_EQ(gm_int_latch(), 0xDu, "int: stored mask kept while outputs disabled");
    nd_bus_gpio_int_outputs(true);
    CHECK_EQ(gm_int_bus(), 0xDu, "int: mask back on the bus after re-enable");

    /* A latch write must not leave the shared DBUS driven (else it fights a
     * later read/BD-drive). After set_int, poll a normal read and confirm it
     * still reassembles correctly. */
    nd_bus_gpio_set_int(12u, false);
    CHECK_EQ(gm_int_latch(), 0x9u, "int: down to 10+13 (0b1001)");
    poll_cycle(ASR, REL, REL, REL, INV(DEV_RD_ADDR));
    poll_cycle(REL, ASR, ASR, REL, INV(DEV_RD_ADDR));
    CHECK_EQ(gm_output_latch(), INV(DEV_RD_DATA),
             "int: DBUS free after LE_INT - a later read still reassembles");
    CHECK_EQ(gm_int_latch(), 0x9u, "int: mask unchanged by an intervening read");
    poll_cycle(REL, REL, ASR, REL, INV(DEV_RD_ADDR));   /* release */

    TD_DONE();
}
