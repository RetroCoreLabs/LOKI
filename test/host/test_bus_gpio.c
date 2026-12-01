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
    /* 022/023 octal: the level-12 IDENT code is ALSO one of our IOX addresses. */
    return a == DEV_RD_ADDR || a == DEV_WR_ADDR || a == 0022u || a == 0023u;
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
    dv_claims, dv_read, dv_write, dv_ident, &g_dev_state, NULL
};

/* --- LOKI as several devices in one slot -------------------------------- *
 * Three little devices, like the real cores: each has one interrupt level and
 * an ident code, answers an IDENT only while ITS request is pending, and drops
 * it when it answers. Two of them share level 11. The first pending one wins,
 * like the card nearest the CPU. */
typedef struct
{
    uint16_t level;
    uint16_t code;
    bool     pending;
} mini_dev;

#define MD_A_CODE 0101u     /* level 11, first  */
#define MD_B_CODE 0102u     /* level 11, second */
#define MD_C_CODE 0103u     /* level 13         */

static mini_dev g_minis[3] = {
    { 11u, MD_A_CODE, false },
    { 11u, MD_B_CODE, false },
    { 13u, MD_C_CODE, false },
};

static bool     mm_claims(void *ctx, uint32_t a) { (void)ctx; (void)a; return false; }
static uint16_t mm_read(void *ctx, uint32_t a) { (void)ctx; (void)a; return 0u; }
static void     mm_write(void *ctx, uint32_t a, uint16_t d) { (void)ctx; (void)a; (void)d; }

static uint16_t mm_ident(void *ctx, uint16_t level)
{
    unsigned i;
    (void)ctx;
    for (i = 0u; i < 3u; i++)
        if (g_minis[i].pending && g_minis[i].level == level)
        {
            g_minis[i].pending = false;      /* the answering device lets go */
            return g_minis[i].code;
        }
    return 0u;
}

/* bit N = level N, as nd_devices_int_bits() reports it */
static uint16_t mm_int_bits(void *ctx)
{
    uint16_t bits = 0u;
    unsigned i;
    (void)ctx;
    for (i = 0u; i < 3u; i++)
        if (g_minis[i].pending)
            bits |= (uint16_t)(1u << g_minis[i].level);
    return bits;
}

static nd_bus_slave_dev g_multi = {
    mm_claims, mm_read, mm_write, mm_ident, NULL, mm_int_bits
};

/* What the bus loop does every pass: hand the devices' interrupt state on. */
static void push_int_state(void)
{
    uint16_t bits = mm_int_bits(NULL);
    uint16_t level;
    for (level = 10u; level <= 13u; level++)
        nd_bus_gpio_set_int(level, ((bits >> level) & 1u) != 0u);
}

/* The device layer the polls below run against. */
static const nd_bus_slave_dev *g_active = &g_dev;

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
    nd_bus_gpio_poll(g_active);
}

/* A poll with every bus line released. nd_bus_gpio_set_int() only records a
 * wish; the chain block and the interrupt latch are written by the poll. */
static void idle_poll(void)
{
    poll_cycle(REL, REL, REL, REL, 0xFFFFFFu);
}

/* 1 = the IDENT chain is blocked (U14 off), 0 = BINIDENT~ passes to the next slot. */
static int chain_blocked(void)
{
    return gm_ctrl(NDB_PIN_OE_DAISY_IDENT);
}

/* 1 = the DMA grant chain is blocked, 0 = INGRANT~ passes to the next slot. */
static int grant_blocked(void)
{
    return gm_ctrl(NDB_PIN_OE_DAISY_GRANT);
}

/* 1 = BREQ~ asserted on the bus (the pin is driven LOW to assert). */
static int breq_asserted(void)
{
    return gm_ctrl(NDB_PIN_BREQ_OUT) == 0;
}

/* Drive BMEM~ / INGRANT~ as the bus control unit does (wire level in, the
 * 74LVC14 inverts it on the way to the pin), then poll. */
static void grant_poll(int bmem, int ingrant)
{
    gm_set_pin(NDB_PIN_BMEM_IN,    !bmem);
    gm_set_pin(NDB_PIN_INGRANT_IN, !ingrant);
    idle_poll();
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

    /* ============ IDENT with NO interrupt asserted: pass, never answer ======= *
     * The device would hand out a code for level 11, but LOKI has no interrupt
     * line asserted, so the chain passes and the search is not ours. */
    CHECK_EQ(gm_int_latch(), 0x0u, "int: all released after init");
    CHECK(!chain_blocked(), "chain: passes after init");

    g_dev_state.last_ident_level = 0u;
    poll_cycle(ASR, REL, REL, REL, INV(0011u));         /* BAPR falling: code 011 */
    poll_cycle(REL, REL, REL, ASR, INV(0011u));         /* BINIDENT falling       */
    CHECK(!gm_bus_driven(), "no int: the search is not answered");
    CHECK(gm_ctrl(NDB_PIN_BDRY_OUT) == 1, "no int: BDRY stays released");
    CHECK(!chain_blocked(), "no int: the search passes to the next slot");
    CHECK_EQ(g_dev_state.last_ident_level, 0u, "no int: the devices are not even asked");
    poll_cycle(REL, REL, REL, REL, INV(0011u));         /* BINIDENT rising        */

    /* /OE_INT (GPIO40): the latch powers up with garbage (model: 0x0B), so init
     * must flush mask 0 BEFORE enabling the latch outputs - the backplane must
     * never see a random BINT at boot. */
    CHECK_EQ(gm_int_latch_at_first_enable(), 0,
             "int: latch held mask 0 the first time /OE_INT enabled (no boot glitch)");
    CHECK(gm_int_outputs_enabled(), "int: latch outputs enabled after init");
    CHECK_EQ(gm_int_bus(), 0x0u, "int: no BINT line asserted on the bus after init");

    /* ============ raising an interrupt: BLOCK the chain, THEN assert ========= *
     * BINT10..13 are LATCHED, not dedicated pins: the poll writes a 4-bit mask
     * onto DBUS and pulses LE_INT, capturing it into the 4th 574 (gm_int_latch(),
     * bit n = level 10+n). The IDENT chain must be blocked before the line goes
     * low, or LOKI would answer a search that also went on to the next slot. */
    nd_bus_gpio_set_int(11u, true);                     /* want level 11 -> bit1 */
    CHECK_EQ(gm_int_latch(), 0x0u, "raise: set_int alone puts nothing on the bus");
    CHECK(!chain_blocked(), "raise: set_int alone does not touch the chain");

    idle_poll();
    CHECK(chain_blocked(), "raise: poll 1 blocks the IDENT chain");
    CHECK_EQ(gm_int_latch(), 0x0u, "raise: poll 1 does NOT assert the line yet");

    idle_poll();
    CHECK_EQ(gm_int_latch(), 0x2u, "raise: poll 2 asserts level 11 (bit1) via LE_INT");
    CHECK_EQ(gm_int_bus(), 0x2u, "raise: level 11 reaches the bus (outputs enabled)");

    /* ===================== IDENT, our level (11 -> code) =============== *
     * The level is the address captured at BAPR (0011 octal = 9), decoded
     * by the 004/011/022/043 table; BINIDENT then polls it. */
    poll_cycle(ASR, REL, REL, REL, INV(0011u));         /* BAPR falling: addr=011 */
    poll_cycle(REL, REL, REL, ASR, INV(0011u));         /* BINIDENT falling: poll */
    CHECK_EQ(g_dev_state.last_ident_level, DEV_IDENT_LVL,
             "ident: slave decoded octal 011 -> level 11");
    CHECK(gm_bus_driven(), "ident: 245 drives the ident code");
    CHECK_EQ(gm_output_latch(), INV(DEV_IDENT_CODE),
             "ident: inverted ident code in the output latches");
    CHECK(gm_ctrl(NDB_PIN_BDRY_OUT) == 0, "ident: BDRY asserted with the code, no BINACK needed");
    CHECK(gm_ctrl(NDB_PIN_BINPUT_OUT) == 1, "ident: BINPUT stays released");
    CHECK(gm_ctrl(NDB_PIN_BDAP_OUT) == 1, "ident: BDAP stays released");
    CHECK(chain_blocked(), "ident: chain stays blocked while we answer");

    poll_cycle(REL, REL, REL, REL, INV(0011u));         /* BINIDENT rising: release */
    CHECK(!gm_bus_driven(), "ident: bus released after the poll");
    CHECK(gm_ctrl(NDB_PIN_BDRY_OUT) == 1, "ident: BDRY released when BINIDENT goes high");
    CHECK(chain_blocked(), "ident: chain still blocked, level 11 is still asserted");

    /* ============ IDENT, another level (12): pass it on ================= *
     * We are blocked for level 11, the CPU searches level 12 for a card behind
     * us. Not ours: do not answer, open the chain for this search, close it
     * again afterwards. */
    g_dev_state.last_ident_level = 0u;
    poll_cycle(ASR, REL, REL, REL, INV(0022u));         /* BAPR falling: code 022 */
    poll_cycle(REL, REL, REL, ASR, INV(0022u));         /* BINIDENT falling       */
    CHECK(!gm_bus_driven(), "other level: not answered");
    CHECK(!chain_blocked(), "other level: chain opened, the search goes on");
    CHECK_EQ(g_dev_state.last_ident_level, 0u, "other level: the devices are not asked");
    poll_cycle(REL, REL, REL, REL, INV(0022u));         /* BINIDENT rising        */
    CHECK(chain_blocked(), "other level: chain blocked again after the search");
    CHECK_EQ(gm_int_latch(), 0x2u, "other level: level 11 stayed asserted throughout");
    idle_poll();                                        /* block seen in place again */

    /* The level-12 code 022 is also an IOX address this device claims, so that
     * search's BAPR looked like the start of an IOX read. It was an IDENT and it
     * was not ours: no IOX state may be left behind. A BIOXE with no address
     * cycle before it must get no answer. */
    poll_cycle(REL, ASR, REL, REL, 0xFFFFFFu);          /* BIOXE alone */
    CHECK(gm_ctrl(NDB_PIN_BINPUT_OUT) == 1,
          "other level: no IOX state left behind by the foreign search (BINPUT)");
    poll_cycle(REL, ASR, ASR, REL, 0xFFFFFFu);          /* and a BINACK */
    CHECK(!gm_bus_driven() && gm_ctrl(NDB_PIN_BDRY_OUT) == 1,
          "other level: no IOX state left behind by the foreign search (BD, BDRY)");
    idle_poll();
    idle_poll();

    /* ===================== more interrupt lines ====================== */
    nd_bus_gpio_set_int(13u, true);                     /* add level 13 -> bit3 */
    idle_poll();
    CHECK_EQ(gm_int_latch(), 0xAu, "int: levels 11+13 held together (mask 0b1010)");

    nd_bus_gpio_set_int(10u, true);                     /* add level 10 -> bit0 */
    nd_bus_gpio_set_int(12u, true);                     /* add level 12 -> bit2 */
    idle_poll();
    CHECK_EQ(gm_int_latch(), 0xFu, "int: all four levels asserted (mask 0b1111)");

    /* ============ IDENT, our line but no device has a code (12) ========== *
     * Level 12 is asserted, so the search is shown to the slave - but the test
     * device only knows level 11. Nobody answers: pass the search on. */
    g_dev_state.last_ident_level = 0u;
    poll_cycle(ASR, REL, REL, REL, INV(0022u));         /* BAPR falling: code 022 */
    poll_cycle(REL, REL, REL, ASR, INV(0022u));         /* BINIDENT falling       */
    CHECK_EQ(g_dev_state.last_ident_level, 12u, "no code: the devices were asked");
    CHECK(!gm_bus_driven(), "no code: nothing driven");
    CHECK(!chain_blocked(), "no code: chain opened, the search goes on");
    poll_cycle(REL, REL, REL, REL, INV(0022u));         /* BINIDENT rising        */
    CHECK(chain_blocked(), "no code: chain blocked again after the search");
    idle_poll();

    nd_bus_gpio_set_int(11u, false);                    /* clear just level 11 */
    idle_poll();
    CHECK_EQ(gm_int_latch(), 0xDu, "int: clearing level 11 leaves 10+12+13 (0b1101)");

    /* Out-of-range levels are ignored, mask unchanged. */
    nd_bus_gpio_set_int(9u,  true);
    nd_bus_gpio_set_int(14u, true);
    idle_poll();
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
     * later read/BD-drive). After a mask change, poll a normal read and confirm
     * it still reassembles correctly. */
    nd_bus_gpio_set_int(12u, false);
    idle_poll();
    CHECK_EQ(gm_int_latch(), 0x9u, "int: down to 10+13 (0b1001)");
    poll_cycle(ASR, REL, REL, REL, INV(DEV_RD_ADDR));
    poll_cycle(REL, ASR, ASR, REL, INV(DEV_RD_ADDR));
    CHECK_EQ(gm_output_latch(), INV(DEV_RD_DATA),
             "int: DBUS free after LE_INT - a later read still reassembles");
    CHECK_EQ(gm_int_latch(), 0x9u, "int: mask unchanged by an intervening read");
    poll_cycle(REL, REL, ASR, REL, INV(DEV_RD_ADDR));   /* release */
    CHECK(chain_blocked(), "int: chain blocked as long as any line is asserted");

    /* ============ last line released: the chain passes again ============== */
    nd_bus_gpio_set_int(10u, false);
    nd_bus_gpio_set_int(13u, false);
    idle_poll();
    CHECK_EQ(gm_int_latch(), 0x0u, "release: no line left on the bus");
    CHECK(!chain_blocked(), "release: IDENT chain passes again");

    /* ============ DMA request: BLOCK the grant chain, THEN BREQ ============== *
     * Same rule as for interrupts. If BREQ went out with the chain open, LOKI
     * would take a grant that also went on to the next slot: two bus masters. */
    CHECK(!grant_blocked(), "dma: grant chain passes after init");
    CHECK(!breq_asserted(), "dma: BREQ released after init");
    CHECK(!nd_bus_gpio_dma_granted(), "dma: no grant after init");

    nd_bus_gpio_dma_request(true);
    CHECK(!grant_blocked() && !breq_asserted(), "dma: the request alone touches no pin");

    grant_poll(REL, REL);
    CHECK(grant_blocked(), "dma: poll 1 blocks the grant chain");
    CHECK(!breq_asserted(), "dma: poll 1 does NOT assert BREQ yet");

    grant_poll(REL, REL);
    CHECK(breq_asserted(), "dma: poll 2 asserts BREQ");
    CHECK(!nd_bus_gpio_dma_granted(), "dma: not granted yet");

    grant_poll(ASR, REL);                               /* BMEM: we are frozen in */
    CHECK(!nd_bus_gpio_dma_granted(), "dma: BMEM alone is not a grant");
    grant_poll(ASR, ASR);                               /* INGRANT arrives        */
    CHECK(nd_bus_gpio_dma_granted(), "dma: the grant is ours");
    CHECK(grant_blocked(), "dma: chain blocked, the grant does not go on");

    nd_bus_gpio_dma_request(false);                     /* granted: drop BREQ     */
    grant_poll(ASR, ASR);
    CHECK(!breq_asserted(), "dma: BREQ released once granted");
    CHECK(nd_bus_gpio_dma_granted() && grant_blocked(),
          "dma: grant held and chain blocked for the whole cycle");

    grant_poll(REL, REL);                               /* BDRY: the BCU ends the grant */
    CHECK(!nd_bus_gpio_dma_granted(), "dma: grant over");
    CHECK(!grant_blocked(), "dma: grant chain passes again");

    /* ============ a grant that is NOT ours: pass it on ====================== *
     * BMEM falls for another card's round before our BREQ is on the bus. */
    grant_poll(ASR, REL);                               /* somebody's round begins */
    nd_bus_gpio_dma_request(true);
    grant_poll(ASR, REL);                               /* block written           */
    grant_poll(ASR, REL);                               /* BREQ out, too late      */
    CHECK(breq_asserted() && grant_blocked(), "other: we are blocked and requesting");
    grant_poll(ASR, ASR);                               /* its grant reaches us    */
    CHECK(!nd_bus_gpio_dma_granted(), "other: that grant is not ours");
    CHECK(!grant_blocked(), "other: chain opened, the grant goes on");
    CHECK(!breq_asserted(), "other: BREQ taken back while the chain is open");
    grant_poll(REL, REL);                               /* round over              */
    CHECK(grant_blocked(), "other: chain blocked again");
    grant_poll(REL, REL);
    CHECK(breq_asserted(), "other: BREQ back on the bus");
    grant_poll(ASR, REL);                               /* the next round          */
    grant_poll(ASR, ASR);
    CHECK(nd_bus_gpio_dma_granted(), "other: the next grant is ours");
    nd_bus_gpio_dma_request(false);
    grant_poll(REL, REL);
    CHECK(!grant_blocked() && !breq_asserted(), "other: all released afterwards");

    /* The two chains are independent halves of U14. */
    CHECK(!chain_blocked(), "dma: the IDENT chain was never touched by the grant gate");

    /* ============ several devices in one slot: BINT release per device ====== *
     * Devices A and B both interrupt on level 11, C on level 13. LOKI answers
     * the level-11 search for A and keeps the line low, because B is still
     * waiting; answers the next one for B and lets the line go WITH that answer;
     * level 13 is untouched throughout. */
    g_active = &g_multi;
    g_minis[0].pending = g_minis[1].pending = g_minis[2].pending = true;
    push_int_state();
    idle_poll();                                        /* chain blocked          */
    idle_poll();                                        /* lines asserted         */
    CHECK_EQ(gm_int_latch(), 0xAu, "multi: levels 11 and 13 asserted");

    poll_cycle(ASR, REL, REL, REL, INV(0011u));         /* IDENT level 11         */
    poll_cycle(REL, REL, REL, ASR, INV(0011u));
    CHECK_EQ(gm_output_latch(), INV(MD_A_CODE), "multi: first search answered for device A");
    CHECK(gm_ctrl(NDB_PIN_BDRY_OUT) == 0, "multi: BDRY for A");
    CHECK_EQ(gm_int_latch(), 0xAu, "multi: level 11 stays low, device B is still pending");
    poll_cycle(REL, REL, REL, REL, INV(0011u));
    push_int_state();                                   /* the bus loop's pass     */
    idle_poll();
    CHECK_EQ(gm_int_latch(), 0xAu, "multi: still 11 and 13 after the bus loop's pass");
    CHECK(chain_blocked(), "multi: chain still blocked");

    poll_cycle(ASR, REL, REL, REL, INV(0011u));         /* IDENT level 11 again   */
    poll_cycle(REL, REL, REL, ASR, INV(0011u));
    CHECK_EQ(gm_output_latch(), INV(MD_B_CODE), "multi: second search answered for device B");
    CHECK_EQ(gm_int_latch(), 0x8u,
             "multi: level 11 released in the SAME poll as B's answer; 13 untouched");
    CHECK(gm_ctrl(NDB_PIN_BDRY_OUT) == 0, "multi: B's answer is still on the bus");
    CHECK(chain_blocked(), "multi: chain blocked while answering");
    poll_cycle(REL, REL, REL, REL, INV(0011u));
    push_int_state();
    idle_poll();
    CHECK_EQ(gm_int_latch(), 0x8u, "multi: only level 13 left");

    /* A third level-11 search is nobody's on LOKI: pass it on. */
    poll_cycle(ASR, REL, REL, REL, INV(0011u));
    poll_cycle(REL, REL, REL, ASR, INV(0011u));
    CHECK(!gm_bus_driven(), "multi: a third level-11 search is not answered");
    CHECK(!chain_blocked(), "multi: and goes on to the next slot");
    poll_cycle(REL, REL, REL, REL, INV(0011u));
    idle_poll();

    /* A device raises the SAME level again right after it was identified: the
     * bus loop's next pass must put the line back, although the level looked
     * "asserted" both before and after from where the bus loop stands. */
    g_minis[0].pending = true;                          /* A wants level 11 again */
    push_int_state();
    idle_poll();
    idle_poll();
    CHECK_EQ(gm_int_latch(), 0xAu, "multi: a level raised again comes back on the bus");
    poll_cycle(ASR, REL, REL, REL, INV(0011u));
    poll_cycle(REL, REL, REL, ASR, INV(0011u));
    CHECK_EQ(gm_output_latch(), INV(MD_A_CODE), "multi: and is identified again");
    CHECK_EQ(gm_int_latch(), 0x8u, "multi: released with that answer");
    poll_cycle(REL, REL, REL, REL, INV(0011u));

    /* Level 13 last: with its answer the chain may open again. */
    push_int_state();
    idle_poll();
    poll_cycle(ASR, REL, REL, REL, INV(0043u));
    poll_cycle(REL, REL, REL, ASR, INV(0043u));
    CHECK_EQ(gm_output_latch(), INV(MD_C_CODE), "multi: level 13 answered for device C");
    CHECK_EQ(gm_int_latch(), 0x0u, "multi: last line released with the last answer");
    CHECK(chain_blocked(), "multi: chain blocked until the search ends");
    poll_cycle(REL, REL, REL, REL, INV(0043u));
    push_int_state();
    idle_poll();
    CHECK(!chain_blocked(), "multi: chain passes again, nothing pending");
    g_active = &g_dev;

    TD_DONE();
}
