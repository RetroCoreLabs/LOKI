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
** This is Tier 0.5 of docs/TANG-RIG.md (was TANG-LATCH-EMULATION.md):   **
** it proves the                                                         **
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
    dv_claims, dv_read, dv_write, dv_ident, &g_dev_state, NULL, NULL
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
    mm_claims, mm_read, mm_write, mm_ident, NULL, mm_int_bits, NULL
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

/* Present one set of bus WIRE levels (1 = released, 0 = asserted) and what
 * the CPU has on BD0-23 (raw), then poll. The control inputs reach the GPIOs
 * through the 74LVC14 inverters (U10/U11), so the pin level is the inverse of
 * the wire level.
 * BD is set first, as on the bus: the BAPR~ edge then clocks it into the input
 * latches. NOTHING else loads those latches except the Pico's own CAPTURE
 * strobe - so a data word only reaches the firmware if it strobes for it. */
static void poll_cycle(int bapr, int bioxe, int binack, int ident, uint32_t raw)
{
    gm_set_bus_bd(raw);
    gm_set_pin(NDB_PIN_BAPR_IN,    !bapr);
    gm_set_pin(NDB_PIN_BIOXE_IN,   !bioxe);
    gm_set_pin(NDB_PIN_BINACK_IN,  !binack);
    gm_set_pin(NDB_PIN_INIDENT_IN, !ident);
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

/* ====================================================================== *
 *  the machine's side of a DMA cycle, at pin level                        *
 * ====================================================================== *
 * A bus control unit (BMEM~, INGRANT~) and a memory (BDRY~, read data), plus
 * the wired-OR lines LOKI drives itself and reads back through its inverters
 * (BAPR~ clocks its own input latches). bus_tick() looks at what LOKI's pins
 * do and reacts, as the backplane would, between two polls. */
#define MEM_ADDR  0123456u       /* a 24-bit memory address, upper bits used */
#define MEM_WORD  0xA5C3u

typedef struct
{
    int      stage;          /* 0 idle, 1 BMEM out, 2 granted, 3 BDRY out        */
    bool     parked;         /* the test plays bus control unit by hand: only    *
                              * mirror LOKI's own lines, start no round          */
    bool     never_answer;   /* memory is dead: no BDRY                          */
    int      answer_delay;   /* memory is slow: this many ticks from BDAP to     *
                              * BDRY, counted down (so: the next cycle only)     */
    bool     berror;         /* the CPU's timeout: BERROR, then BDRY             */
    uint32_t mem_bd;         /* what memory drives on BD (raw), or released      */
    uint16_t mem_word;       /* the word memory answers a read with              */

    /* what the machine saw */
    uint32_t addr;
    bool     write;
    uint16_t data_written;
    int      cycles;
    bool     breq_without_block;   /* BREQ on the bus with the grant chain open  */
    bool     bd_fight;             /* LOKI drove BD while memory was driving it  */
} pin_bus;

static pin_bus g_bus;

static void bus_reset(void)
{
    g_bus.stage = 0;
    g_bus.parked = false;
    g_bus.never_answer = false;
    g_bus.answer_delay = 0;
    g_bus.berror = false;
    g_bus.mem_bd = 0xFFFFFFu;
    g_bus.mem_word = MEM_WORD;
    g_bus.addr = 0u;
    g_bus.write = false;
    g_bus.data_written = 0u;
    g_bus.cycles = 0;
    g_bus.breq_without_block = false;
    g_bus.bd_fight = false;
}

static void bus_tick(void)
{
    const int breq   = gm_ctrl(NDB_PIN_BREQ_OUT)   == 0;
    const int bapr   = gm_ctrl(NDB_PIN_BAPR_OUT)   == 0;
    const int bdap   = gm_ctrl(NDB_PIN_BDAP_OUT)   == 0;
    const int binput = gm_ctrl(NDB_PIN_BINPUT_OUT) == 0;
    const int driven = gm_bus_driven();

    if (breq && !gm_ctrl(NDB_PIN_OE_DAISY_GRANT))
        g_bus.breq_without_block = true;
    if (driven && g_bus.mem_bd != 0xFFFFFFu)
        g_bus.bd_fight = true;

    /* BD as the bus sees it: LOKI's drivers, or memory's, or nobody. Set it
     * before BAPR~ is mirrored: that edge clocks LOKI's input latches. */
    gm_set_bus_bd(driven ? gm_output_latch() : g_bus.mem_bd);
    gm_set_pin(NDB_PIN_BAPR_IN,   bapr);
    gm_set_pin(NDB_PIN_BDAP_IN,   bdap);
    gm_set_pin(NDB_PIN_BINPUT_IN, binput);

    if (g_bus.parked)
        return;

    switch (g_bus.stage)
    {
    case 0:                                  /* idle: a request starts a round */
        if (breq)
        {
            gm_set_pin(NDB_PIN_BMEM_IN, 1);  /* BMEM~: freezes the requests */
            g_bus.stage = 1;
        }
        break;

    case 1:                                  /* the grant follows */
        gm_set_pin(NDB_PIN_INGRANT_IN, 1);
        g_bus.stage = 2;
        break;

    case 2:                                  /* the controller's cycle */
        if (bapr)
        {
            g_bus.addr  = (~gm_output_latch()) & 0xFFFFFFu;
            g_bus.write = binput != 0;
        }
        if (bdap && !g_bus.never_answer)
        {
            if (g_bus.answer_delay > 0)
            {
                g_bus.answer_delay--;            /* BD still free, no BDRY yet */
                break;
            }
            if (g_bus.write)
                g_bus.data_written = (uint16_t)((~gm_output_latch()) & 0xFFFFu);
            else
                g_bus.mem_bd = INV(g_bus.mem_word);
            gm_set_bus_bd(driven ? gm_output_latch() : g_bus.mem_bd);
            if (g_bus.berror)
                gm_set_pin(NDB_PIN_BERROR_IN, 1);
            gm_set_pin(NDB_PIN_BDRY_IN, 1);      /* BDRY~: data ready / accepted */
            gm_set_pin(NDB_PIN_BMEM_IN, 0);      /* its leading edge ends the grant */
            gm_set_pin(NDB_PIN_INGRANT_IN, 0);
            g_bus.stage = 3;
        }
        break;

    case 3:                                  /* BDAP~ released -> BDRY~ released */
        if (!bdap)
        {
            gm_set_pin(NDB_PIN_BDRY_IN, 0);
            gm_set_pin(NDB_PIN_BERROR_IN, 0);
            g_bus.mem_bd = 0xFFFFFFu;
            gm_set_bus_bd(0xFFFFFFu);
            g_bus.cycles++;
            g_bus.stage = 0;
        }
        break;

    default:
        g_bus.stage = 0;
        break;
    }
}

/* Take the bus control unit away again (after a cycle it never answered). */
static void bus_force_idle(void)
{
    gm_set_pin(NDB_PIN_BMEM_IN, 0);
    gm_set_pin(NDB_PIN_INGRANT_IN, 0);
    gm_set_pin(NDB_PIN_BDRY_IN, 0);
    gm_set_pin(NDB_PIN_BERROR_IN, 0);
    g_bus.mem_bd = 0xFFFFFFu;
    gm_set_bus_bd(0xFFFFFFu);
    g_bus.stage = 0;
}

/* One pass of the bus loop while a DMA word is in flight: the machine reacts,
 * LOKI polls. The pins are left as the bus model set them. */
static void dma_pass(void)
{
    bus_tick();
    nd_bus_gpio_poll(g_active);
}

/* Move one word as nd_dma_engine does. Returns the passes it took, or -1. */
static int dma_word(const nd_bus_hal *hal, uint32_t addr, bool is_write,
                    uint16_t wdata, uint16_t *rdata, bool *err, int max_passes)
{
    int pass;

    CHECK(hal->dma_start(NULL, addr, is_write, wdata), "dma: dma_start accepted");
    CHECK(!hal->dma_start(NULL, addr, is_write, wdata), "dma: a second word is refused while busy");
    for (pass = 1; pass <= max_passes; pass++)
    {
        dma_pass();
        if (hal->dma_poll(NULL, rdata, err))
            return pass;
    }
    return -1;
}

/* The CPU's bus timeout as LOKI sees it on a real machine: BERROR~ and BDRY~
 * go low and are gone again some tens of ns later - all of it between two
 * polls - and the bus control unit takes the grant back. */
static void cpu_timeout_pulse(void)
{
    gm_set_pin(NDB_PIN_BERROR_IN, 1);
    gm_set_pin(NDB_PIN_BDRY_IN, 1);
    gm_set_pin(NDB_PIN_BDRY_IN, 0);
    gm_set_pin(NDB_PIN_BERROR_IN, 0);
    bus_force_idle();                   /* BMEM~ and INGRANT~ released */
    g_bus.parked = true;                /* and no new round from the model */
}

/* Nothing of ours on the bus. */
static int bus_all_released(void)
{
    return !gm_bus_driven() &&
           gm_ctrl(NDB_PIN_BAPR_OUT)   == 1 &&
           gm_ctrl(NDB_PIN_BDAP_OUT)   == 1 &&
           gm_ctrl(NDB_PIN_BINPUT_OUT) == 1 &&
           gm_ctrl(NDB_PIN_BDRY_OUT)   == 1 &&
           gm_ctrl(NDB_PIN_BREQ_OUT)   == 1;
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
    CHECK_EQ(gm_capture_strobes(), 0, "read: no CAPTURE strobe (there is no data to fetch)");
    poll_cycle(REL, REL, REL, REL, 0xFFFFFFu);

    /* =================== IOX WRITE (0x2041 <- 0x55AA) ================== *
     * The address is clocked into the input latches by BAPR, in hardware. The
     * data word is on BD later, around BIOXE; the firmware has to clock it in
     * itself with one CAPTURE strobe - after it has read the address out. */
    poll_cycle(ASR, REL, REL, REL, INV(DEV_WR_ADDR));   /* BAPR falling: capture */
    CHECK_EQ(gm_capture_strobes(), 0, "write: no strobe in the address phase");
    poll_cycle(REL, ASR, REL, REL, INV(0x55AAu));       /* BIOXE falling: data on BD */
    CHECK_EQ(g_dev_state.last_write_addr, DEV_WR_ADDR, "write: device saw the addr");
    CHECK_EQ(g_dev_state.last_write_data, 0x55AAu,
             "write: device saw the DATA word, not the address left in the latches");
    CHECK_EQ(gm_capture_strobes(), 1, "write: exactly one CAPTURE strobe");
    CHECK(gm_ctrl(NDB_PIN_BDRY_OUT) == 0, "write: BDRY asserted (accepted)");
    CHECK(!gm_bus_driven(), "write: we never drive BD on a write");

    poll_cycle(REL, ASR, REL, REL, INV(0x55AAu));       /* BIOXE still low */
    CHECK_EQ(gm_capture_strobes(), 1, "write: no second strobe while BIOXE stays low");
    poll_cycle(REL, REL, REL, REL, INV(0x55AAu));       /* BIOXE rising: release */
    CHECK(gm_ctrl(NDB_PIN_BDRY_OUT) == 1, "write: BDRY released");

    /* A second write straight after: the strobe left the latch clock as it
     * was, so the next BAPR captures the next address. */
    poll_cycle(ASR, REL, REL, REL, INV(DEV_WR_ADDR));
    poll_cycle(REL, ASR, REL, REL, INV(0xBEEFu));
    CHECK_EQ(g_dev_state.last_write_addr, DEV_WR_ADDR, "write 2: address captured again after a strobe");
    CHECK_EQ(g_dev_state.last_write_data, 0xBEEFu, "write 2: the new data word");
    CHECK_EQ(gm_capture_strobes(), 2, "write 2: one more strobe");
    poll_cycle(REL, REL, REL, REL, 0xFFFFFFu);

    /* A write to a register nobody on LOKI claims: not answered, and no
     * strobe - the address stays in the latches. */
    g_dev_state.last_write_addr = 0u;
    poll_cycle(ASR, REL, REL, REL, INV(0x3001u));
    poll_cycle(REL, ASR, REL, REL, INV(0x7777u));
    CHECK(gm_ctrl(NDB_PIN_BDRY_OUT) == 1, "foreign write: no BDRY");
    CHECK_EQ(g_dev_state.last_write_addr, 0u, "foreign write: the device is not called");
    CHECK_EQ(gm_capture_strobes(), 2, "foreign write: no CAPTURE strobe");
    poll_cycle(REL, REL, REL, REL, 0xFFFFFFu);

    /* A slow poll: BAPR and BIOXE have BOTH fallen since the last one. The
     * address is safe in the latches (hardware took it at the BAPR edge); the
     * data is on BD now. The address must be read out before the strobe
     * overwrites it - and BAPR is still low here, the one case where the XOR
     * gate clocks on the trailing edge of the strobe. */
    gm_set_bus_bd(INV(DEV_WR_ADDR));
    gm_set_pin(NDB_PIN_BAPR_IN, 1);                     /* BAPR falls: address latched */
    gm_set_bus_bd(INV(0x1357u));                        /* the CPU moves on to the data */
    gm_set_pin(NDB_PIN_BIOXE_IN, 1);                    /* BIOXE falls                  */
    nd_bus_gpio_poll(g_active);                         /* ... and only now we poll     */
    CHECK_EQ(g_dev_state.last_write_addr, DEV_WR_ADDR, "slow poll: the address, read before the strobe");
    CHECK_EQ(g_dev_state.last_write_data, 0x1357u, "slow poll: the data, fetched by the strobe");
    CHECK_EQ(gm_capture_strobes(), 3, "slow poll: exactly one latch clock from the strobe");
    CHECK(gm_ctrl(NDB_PIN_BDRY_OUT) == 0, "slow poll: BDRY asserted");
    poll_cycle(REL, ASR, REL, REL, INV(0x1357u));       /* BAPR released, BIOXE still low */
    CHECK_EQ(g_dev_state.last_write_data, 0x1357u, "slow poll: the write is not done twice");
    poll_cycle(REL, REL, REL, REL, 0xFFFFFFu);
    CHECK(gm_ctrl(NDB_PIN_BDRY_OUT) == 1, "slow poll: BDRY released");

    /* A read still works after all that, with no strobe. */
    g_dev_state.last_read_addr = 0u;
    poll_cycle(ASR, REL, REL, REL, INV(DEV_RD_ADDR));
    poll_cycle(REL, ASR, REL, REL, INV(DEV_RD_ADDR));
    poll_cycle(REL, ASR, ASR, REL, 0xFFFFFFu);
    CHECK_EQ(g_dev_state.last_read_addr, DEV_RD_ADDR, "read after writes: the right address");
    CHECK_EQ(gm_output_latch(), INV(DEV_RD_DATA), "read after writes: answered");
    CHECK_EQ(gm_capture_strobes(), 3, "read after writes: no strobe");
    poll_cycle(REL, REL, ASR, REL, 0xFFFFFFu);
    poll_cycle(REL, REL, REL, REL, 0xFFFFFFu);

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

    /* ====================== DMA: LOKI as bus master ========================= *
     * A device's DMA engine moves one word through nd_bus_gpio_dma_hal(); the
     * bus model plays bus control unit and memory. */
    {
        const nd_bus_hal *hal = nd_bus_gpio_dma_hal();
        uint16_t rd = 0u;
        bool     err = true;
        int      passes, strobes, i;
        bool     saw_bapr = false, chain_open_in_cycle = false, bdry_driven = false;

        bus_reset();
        CHECK(!grant_blocked(), "dma: grant chain passes after init");
        CHECK(bus_all_released(), "dma: nothing on the bus before the first word");
        CHECK(!hal->dma_busy(NULL), "dma: idle");

        /* ---- a memory READ ---- */
        strobes = gm_capture_strobes();
        CHECK(hal->dma_start(NULL, MEM_ADDR, false, 0u), "read: dma_start accepted");
        CHECK(hal->dma_busy(NULL), "read: busy");
        CHECK(bus_all_released(), "read: dma_start alone touches no pin");
        passes = -1;
        for (i = 1; i <= 200; i++)
        {
            dma_pass();
            if (gm_ctrl(NDB_PIN_BAPR_OUT) == 0)
            {
                saw_bapr = true;
                CHECK(gm_bus_driven(), "read: BD driven while BAPR is low");
                CHECK_EQ(gm_output_latch(), INV(MEM_ADDR), "read: the 24-bit address on BD");
                CHECK(gm_ctrl(NDB_PIN_BINPUT_OUT) == 1, "read: BINPUT released (read)");
            }
            if (gm_ctrl(NDB_PIN_BDAP_OUT) == 0)
                CHECK(!gm_bus_driven(), "read: our BD drivers are off while BDAP is low");
            if ((saw_bapr || gm_ctrl(NDB_PIN_BDAP_OUT) == 0) && g_bus.stage == 2 && !grant_blocked())
                chain_open_in_cycle = true;
            if (gm_ctrl(NDB_PIN_BDRY_OUT) == 0)
                bdry_driven = true;
            if (hal->dma_poll(NULL, &rd, &err))
            {
                passes = i;
                break;
            }
        }
        CHECK(passes > 0, "read: the word completed");
        CHECK(saw_bapr, "read: an address cycle was seen");
        CHECK(!err, "read: no error");
        CHECK_EQ(rd, MEM_WORD, "read: the word from memory");
        CHECK_EQ(g_bus.addr, MEM_ADDR, "read: memory saw our address, all 24 bits");
        CHECK(!g_bus.write, "read: memory saw a read");
        CHECK_EQ(gm_capture_strobes() - strobes, 1, "read: exactly one CAPTURE strobe");
        CHECK(!chain_open_in_cycle, "read: grant chain blocked for the whole cycle");
        CHECK(!bdry_driven, "read: BDRY is memory's line, never driven by the master");
        CHECK(!g_bus.breq_without_block, "read: BREQ was never out with the grant chain open");
        CHECK(!g_bus.bd_fight, "read: we never drove BD against memory");
        CHECK_EQ(g_bus.cycles, 1, "read: one bus cycle");
        dma_pass(); dma_pass();
        CHECK(bus_all_released(), "read: nothing left on the bus");
        CHECK(!grant_blocked(), "read: grant chain passes again");
        CHECK(!hal->dma_busy(NULL), "read: idle again");
        CHECK_EQ(gm_int_latch(), 0x0u, "read: the CAPTURE strobe left the interrupt mask alone");

        /* ---- a memory WRITE ---- */
        strobes = gm_capture_strobes();
        err = true;
        passes = dma_word(hal, MEM_ADDR + 1u, true, 0x1234u, &rd, &err, 200);
        CHECK(passes > 0, "write: the word completed");
        CHECK(!err, "write: no error");
        CHECK_EQ(g_bus.addr, MEM_ADDR + 1u, "write: memory saw our address");
        CHECK(g_bus.write, "write: memory saw the write direction (BINPUT low at BAPR)");
        CHECK_EQ(g_bus.data_written, 0x1234u, "write: memory got the data");
        CHECK_EQ(gm_capture_strobes() - strobes, 0, "write: no CAPTURE strobe");
        CHECK(!g_bus.breq_without_block, "write: BREQ never out with the grant chain open");
        CHECK_EQ(g_bus.cycles, 2, "write: one more bus cycle");
        dma_pass(); dma_pass();
        CHECK(bus_all_released(), "write: nothing left on the bus");

        /* ---- the interrupt mask survives a read's CAPTURE strobe ---- */
        nd_bus_gpio_set_int(12u, true);
        dma_pass(); dma_pass();
        CHECK_EQ(gm_int_latch(), 0x4u, "strobe: level 12 asserted");
        passes = dma_word(hal, MEM_ADDR, false, 0u, &rd, &err, 200);
        CHECK(passes > 0 && rd == MEM_WORD, "strobe: read completed");
        CHECK_EQ(gm_int_latch(), 0x4u, "strobe: level 12 still asserted after the CAPTURE strobe");
        nd_bus_gpio_set_int(12u, false);
        dma_pass(); dma_pass();

        /* ---- a grant that is NOT ours is passed on ---- *
         * Another controller's round is running when we ask: BMEM is already
         * low. Its grant reaches us after our BREQ went out. */
        bus_reset();
        gm_set_pin(NDB_PIN_BMEM_IN, 1);                 /* somebody's round */
        g_bus.parked = true;                            /* we play BCU by hand */
        CHECK(hal->dma_start(NULL, MEM_ADDR, false, 0u), "other: dma_start accepted");
        for (i = 0; i < 6 && !breq_asserted(); i++)
            dma_pass();
        CHECK(breq_asserted() && grant_blocked(), "other: we are blocked and requesting");
        gm_set_pin(NDB_PIN_INGRANT_IN, 1);              /* its grant reaches us */
        nd_bus_gpio_poll(g_active);
        nd_bus_gpio_poll(g_active);
        CHECK(!grant_blocked(), "other: chain opened, the grant goes on");
        CHECK(!breq_asserted(), "other: BREQ taken back while the chain is open");
        CHECK(gm_ctrl(NDB_PIN_BAPR_OUT) == 1 && !gm_bus_driven(),
              "other: we did not start a cycle on a grant that is not ours");
        gm_set_pin(NDB_PIN_BMEM_IN, 0);                 /* that round is over */
        gm_set_pin(NDB_PIN_INGRANT_IN, 0);
        g_bus.parked = false;                           /* the model takes over again */
        passes = -1;
        for (i = 1; i <= 200; i++)
        {
            dma_pass();
            if (hal->dma_poll(NULL, &rd, &err))
            {
                passes = i;
                break;
            }
        }
        CHECK(passes > 0, "other: our word completed in the next round");
        CHECK(!err && rd == MEM_WORD, "other: with the right data");
        CHECK(!g_bus.breq_without_block, "other: BREQ never out with the grant chain open");
        dma_pass(); dma_pass();

        /* ---- an IOX to us while we WAIT for a grant is still answered ---- */
        bus_reset();
        g_bus.parked = true;                            /* no grant for now */
        CHECK(hal->dma_start(NULL, MEM_ADDR, true, 0x0F0Fu), "wait: dma_start accepted");
        for (i = 0; i < 6 && !breq_asserted(); i++)
            nd_bus_gpio_poll(g_active);
        CHECK(breq_asserted(), "wait: BREQ is out, no grant yet");
        poll_cycle(ASR, REL, REL, REL, INV(DEV_RD_ADDR));   /* the CPU reads one of our registers */
        poll_cycle(REL, ASR, REL, REL, INV(DEV_RD_ADDR));
        poll_cycle(REL, ASR, ASR, REL, INV(DEV_RD_ADDR));
        CHECK(gm_bus_driven() && gm_ctrl(NDB_PIN_BDRY_OUT) == 0, "wait: the IOX read is answered");
        CHECK_EQ(gm_output_latch(), INV(DEV_RD_DATA), "wait: with the read data");
        CHECK(breq_asserted(), "wait: BREQ stays out during the IOX");
        poll_cycle(REL, REL, ASR, REL, INV(DEV_RD_ADDR));
        poll_cycle(REL, REL, REL, REL, 0xFFFFFFu);
        CHECK(!gm_bus_driven(), "wait: IOX answer gone");
        g_bus.parked = false;                           /* now the grant comes */
        passes = -1;
        for (i = 1; i <= 200; i++)
        {
            dma_pass();
            if (hal->dma_poll(NULL, &rd, &err))
            {
                passes = i;
                break;
            }
        }
        CHECK(passes > 0 && !err, "wait: the DMA word completed afterwards");
        CHECK_EQ(g_bus.data_written, 0x0F0Fu, "wait: with the right data");
        dma_pass(); dma_pass();

        /* ---- a read of the word 0 gives 0, not our own address ---- *
         * Memory answers 0: every BD line is high, exactly as on a released
         * bus. The input latches held our address (our own BAPR clocked it in)
         * until the CAPTURE strobe; that address must never come back as data.
         * Memory is slow here, so we wait some polls in the data phase with
         * the address still in the latches. */
        bus_reset();
        g_bus.mem_word = 0u;
        g_bus.answer_delay = 3;
        rd = 0xFFFFu;
        err = true;
        passes = dma_word(hal, MEM_ADDR, false, 0u, &rd, &err, 200);
        CHECK(passes > 0 && !err, "zero: the read completed");
        CHECK_EQ(rd, 0u, "zero: the word 0 is read as 0, not as the address in the latches");
        dma_pass(); dma_pass();

        /* ---- BMEM falls at every possible moment around our request ---- *
         * The rule: only a request that was ON THE BUS (BREQ low, grant chain
         * blocked) when BMEM fell may take the grant of that round. The DMA
         * master decides to request some polls before BREQ reaches the pin
         * (the chain is blocked first). A round that starts in between is
         * somebody else's: its grant must go on, and we start nothing. */
        {
            int lead;

            for (lead = 0; lead <= 6; lead++)
            {
                bool on_bus_at_bmem, cycle_started = false, passed_on = false;
                bool breq_while_open = false;

                bus_reset();
                g_bus.parked = true;                        /* we play BCU by hand */
                CHECK(hal->dma_start(NULL, MEM_ADDR, false, 0u), "edge: dma_start accepted");
                for (i = 0; i < lead; i++)
                    dma_pass();

                on_bus_at_bmem = breq_asserted() && grant_blocked();
                gm_set_pin(NDB_PIN_BMEM_IN, 1);             /* BMEM falls: requests frozen */
                dma_pass();
                gm_set_pin(NDB_PIN_INGRANT_IN, 1);          /* the grant reaches our slot  */
                for (i = 0; i < 8; i++)
                {
                    dma_pass();
                    if (gm_ctrl(NDB_PIN_BAPR_OUT) == 0 || gm_bus_driven())
                        cycle_started = true;
                    if (!grant_blocked())
                    {
                        passed_on = true;
                        if (breq_asserted())
                            breq_while_open = true;
                    }
                    if (cycle_started)
                        break;
                }

                if (on_bus_at_bmem)
                {
                    CHECK(cycle_started, "edge: a request on the bus at BMEM takes the grant");
                    CHECK(!passed_on, "edge: and the grant is not passed on");
                    g_bus.stage = 2;                        /* the model plays memory */
                }
                else
                {
                    CHECK(!cycle_started, "edge: a request not yet on the bus at BMEM starts no cycle");
                    CHECK(passed_on, "edge: that grant goes on to the next slot");
                    CHECK(!breq_while_open, "edge: BREQ is never out while the chain is open");
                    gm_set_pin(NDB_PIN_BMEM_IN, 0);         /* that round is over */
                    gm_set_pin(NDB_PIN_INGRANT_IN, 0);
                }

                g_bus.parked = false;
                passes = -1;
                rd = 0u;
                err = true;
                for (i = 1; i <= 200; i++)
                {
                    dma_pass();
                    if (hal->dma_poll(NULL, &rd, &err))
                    {
                        passes = i;
                        break;
                    }
                }
                CHECK(passes > 0 && !err && rd == MEM_WORD, "edge: our word completes, in this round or the next");
                CHECK(!g_bus.breq_without_block, "edge: BREQ never out with the grant chain open");
                dma_pass(); dma_pass();
                CHECK(bus_all_released(), "edge: nothing left on the bus");
            }
        }

        /* ---- our grant arrives while we still answer an IOX ---- *
         * Cannot happen on a correct machine (the bus control unit grants only
         * a free bus), but the two must never be on the bus together. The IOX
         * answer stays as it is until the CPU ends its cycle; only then does
         * our own cycle start - from its address phase, with nothing skipped. */
        bus_reset();
        g_bus.parked = true;                            /* we play BCU by hand */
        CHECK(hal->dma_start(NULL, MEM_ADDR + 2u, false, 0u), "both: dma_start accepted");
        for (i = 0; i < 8 && !breq_asserted(); i++)
            nd_bus_gpio_poll(g_active);
        CHECK(breq_asserted() && grant_blocked(), "both: our request is on the bus");
        poll_cycle(ASR, REL, REL, REL, INV(DEV_RD_ADDR));   /* the CPU reads one of our registers */
        poll_cycle(REL, ASR, REL, REL, INV(DEV_RD_ADDR));
        poll_cycle(REL, ASR, ASR, REL, INV(DEV_RD_ADDR));
        CHECK(gm_bus_driven() && gm_ctrl(NDB_PIN_BDRY_OUT) == 0, "both: the IOX read is answered");
        gm_set_pin(NDB_PIN_BMEM_IN, 1);                 /* BMEM: our request is frozen in */
        poll_cycle(REL, ASR, ASR, REL, INV(DEV_RD_ADDR));
        gm_set_pin(NDB_PIN_INGRANT_IN, 1);              /* and the grant is ours */
        for (i = 0; i < 6; i++)
        {
            poll_cycle(REL, ASR, ASR, REL, INV(DEV_RD_ADDR));
            CHECK(gm_bus_driven() && gm_output_latch() == INV(DEV_RD_DATA),
                  "both: BD keeps the IOX read data");
            CHECK(gm_ctrl(NDB_PIN_BDRY_OUT) == 0, "both: BDRY of the IOX answer stays");
            CHECK(gm_ctrl(NDB_PIN_BAPR_OUT) == 1 && gm_ctrl(NDB_PIN_BDAP_OUT) == 1,
                  "both: no DMA strobe while the IOX is answered");
            CHECK(grant_blocked(), "both: the grant is kept, not passed on");
        }
        poll_cycle(REL, REL, ASR, REL, INV(DEV_RD_ADDR));   /* the CPU ends its cycle */
        CHECK(gm_ctrl(NDB_PIN_BDRY_OUT) == 1, "both: IOX answer gone");
        gm_set_pin(NDB_PIN_BINACK_IN, 0);
        g_bus.stage = 2;                                /* the model plays memory */
        g_bus.parked = false;
        passes = -1;
        rd = 0u;
        err = true;
        for (i = 1; i <= 200; i++)
        {
            dma_pass();
            if (hal->dma_poll(NULL, &rd, &err))
            {
                passes = i;
                break;
            }
        }
        CHECK(passes > 0 && !err && rd == MEM_WORD, "both: our word completed afterwards");
        CHECK_EQ(g_bus.addr, MEM_ADDR + 2u, "both: memory saw a full address phase");
        dma_pass(); dma_pass();
        CHECK(bus_all_released(), "both: nothing left on the bus");

        /* ---- BERROR during the cycle: BDRY alone is not success ---- */
        bus_reset();
        g_bus.berror = true;
        err = false;
        passes = dma_word(hal, MEM_ADDR, false, 0u, &rd, &err, 200);
        CHECK(passes > 0, "berror: the cycle ended (the CPU pulled BDRY)");
        CHECK(err, "berror: reported as an error");
        dma_pass(); dma_pass();
        CHECK(bus_all_released(), "berror: nothing left on the bus");

        /* ---- BERROR as it really is: a pulse no poll ever sees ---- *
         * Memory does not answer. The CPU's timeout ends the cycle with BERROR
         * and BDRY, both over before the next poll, and takes the grant back.
         * The pad's edge latch has it: the word ends at once with an error -
         * not 4096 polls later, and without another strobe on a bus that is
         * no longer ours. */
        {
            nd_bus_gpio_stats before, after;

            /* (a) the pulse comes in the data phase, BDAP is low */
            nd_bus_gpio_get_stats(&before);
            bus_reset();
            g_bus.never_answer = true;
            err = false;
            CHECK(hal->dma_start(NULL, MEM_ADDR, true, 0x4242u), "pulse: dma_start accepted");
            for (i = 0; i < 50 && gm_ctrl(NDB_PIN_BDAP_OUT) == 1; i++)
                dma_pass();
            CHECK(gm_ctrl(NDB_PIN_BDAP_OUT) == 0, "pulse: we are in the data phase");
            cpu_timeout_pulse();
            passes = -1;
            for (i = 1; i <= 4; i++)
            {
                dma_pass();
                if (hal->dma_poll(NULL, &rd, &err))
                {
                    passes = i;
                    break;
                }
            }
            CHECK(passes > 0 && passes <= 2, "pulse: the word ends within two polls of the pulse");
            CHECK(err, "pulse: reported as an error");
            CHECK(bus_all_released(), "pulse: everything released");
            nd_bus_gpio_get_stats(&after);
            CHECK_EQ(after.dma_berror - before.dma_berror, 1u, "pulse: counted as a BERROR word");
            CHECK_EQ(after.dma_stuck - before.dma_stuck, 0u, "pulse: not counted as a stuck word");
            dma_pass(); dma_pass();
            CHECK(!grant_blocked(), "pulse: grant chain passes again");

            /* (b) the pulse comes already in the address phase: no BDAP after it */
            bus_reset();
            g_bus.never_answer = true;
            err = false;
            CHECK(hal->dma_start(NULL, MEM_ADDR, true, 0x4242u), "early pulse: dma_start accepted");
            for (i = 0; i < 50 && gm_ctrl(NDB_PIN_BAPR_OUT) == 1; i++)
                dma_pass();
            CHECK(gm_ctrl(NDB_PIN_BAPR_OUT) == 0, "early pulse: we are in the address phase");
            cpu_timeout_pulse();
            passes = -1;
            for (i = 1; i <= 4; i++)
            {
                dma_pass();
                CHECK(gm_ctrl(NDB_PIN_BDAP_OUT) == 1, "early pulse: BDAP is never asserted afterwards");
                if (passes < 0 && hal->dma_poll(NULL, &rd, &err))
                    passes = i;
            }
            CHECK(passes > 0 && passes <= 2, "early pulse: the word ends within two polls");
            CHECK(err, "early pulse: reported as an error");
            CHECK(bus_all_released(), "early pulse: everything released");

            /* (c) somebody else's timeout while we only WAIT for a grant is not
             *     our error: the latch is cleared when our grant comes in */
            bus_reset();
            g_bus.parked = true;
            err = true;
            CHECK(hal->dma_start(NULL, MEM_ADDR, false, 0u), "foreign pulse: dma_start accepted");
            for (i = 0; i < 8 && !breq_asserted(); i++)
                dma_pass();
            CHECK(breq_asserted(), "foreign pulse: we are waiting for a grant");
            gm_set_pin(NDB_PIN_BERROR_IN, 1);
            gm_set_pin(NDB_PIN_BERROR_IN, 0);
            dma_pass();
            g_bus.parked = false;
            passes = -1;
            for (i = 1; i <= 200; i++)
            {
                dma_pass();
                if (hal->dma_poll(NULL, &rd, &err))
                {
                    passes = i;
                    break;
                }
            }
            CHECK(passes > 0 && rd == MEM_WORD, "foreign pulse: our word completes");
            CHECK(!err, "foreign pulse: and is not an error");
            dma_pass(); dma_pass();

            /* (d) BERROR stuck low from before our grant: no new edge for the
             *     latch, but the level is an error all the same */
            bus_reset();
            gm_set_pin(NDB_PIN_BERROR_IN, 1);
            err = false;
            passes = dma_word(hal, MEM_ADDR, false, 0u, &rd, &err, 200);
            CHECK(passes > 0 && err, "stuck BERROR: the word is an error");
            CHECK(!breq_asserted(), "stuck BERROR: BREQ is off the bus with the error, not a poll later");
            gm_set_pin(NDB_PIN_BERROR_IN, 0);
            if (g_bus.stage != 0)
                bus_force_idle();
            dma_pass(); dma_pass();
            CHECK(bus_all_released(), "stuck BERROR: everything released");

            /* (e) BERROR while the CPU reads one of OUR registers: we were too
             *     slow for it. Nothing to undo, but it is counted. */
            bus_reset();
            g_bus.parked = true;
            nd_bus_gpio_get_stats(&before);
            poll_cycle(ASR, REL, REL, REL, INV(DEV_RD_ADDR));
            poll_cycle(REL, ASR, REL, REL, INV(DEV_RD_ADDR));
            gm_set_pin(NDB_PIN_BERROR_IN, 1);               /* the CPU gives up ...   */
            gm_set_pin(NDB_PIN_BERROR_IN, 0);
            poll_cycle(REL, REL, REL, REL, 0xFFFFFFu);      /* ... and ends the cycle */
            poll_cycle(REL, REL, REL, REL, 0xFFFFFFu);
            nd_bus_gpio_get_stats(&after);
            CHECK_EQ(after.slave_berror - before.slave_berror, 1u, "slave: a timeout of a cycle to us is counted");
            CHECK(!gm_bus_driven() && gm_ctrl(NDB_PIN_BINPUT_OUT) == 1, "slave: nothing left on the bus");

            poll_cycle(ASR, REL, REL, REL, INV(DEV_RD_ADDR));   /* a normal read */
            poll_cycle(REL, ASR, REL, REL, INV(DEV_RD_ADDR));
            poll_cycle(REL, ASR, ASR, REL, 0xFFFFFFu);
            poll_cycle(REL, REL, ASR, REL, 0xFFFFFFu);
            poll_cycle(REL, REL, REL, REL, 0xFFFFFFu);
            nd_bus_gpio_get_stats(&before);
            CHECK_EQ(before.slave_berror, after.slave_berror, "slave: a cycle answered in time is not counted");

            gm_set_pin(NDB_PIN_BERROR_IN, 1);               /* a timeout of somebody else's cycle */
            gm_set_pin(NDB_PIN_BERROR_IN, 0);
            idle_poll();
            poll_cycle(ASR, REL, REL, REL, INV(DEV_RD_ADDR));   /* then a read of ours, in time */
            poll_cycle(REL, ASR, REL, REL, INV(DEV_RD_ADDR));
            poll_cycle(REL, ASR, ASR, REL, 0xFFFFFFu);
            poll_cycle(REL, REL, ASR, REL, 0xFFFFFFu);
            poll_cycle(REL, REL, REL, REL, 0xFFFFFFu);
            nd_bus_gpio_get_stats(&after);
            CHECK_EQ(after.slave_berror, before.slave_berror, "slave: an earlier BERROR is not held against our cycle");
            g_bus.parked = false;
        }

        /* ---- memory never answers: the backstop lets go of the bus ---- */
        bus_reset();
        g_bus.never_answer = true;
        err = false;
        passes = dma_word(hal, MEM_ADDR, true, 0xDEADu, &rd, &err, 6000);
        CHECK(passes > 0, "stuck: the word was given up");
        CHECK(err, "stuck: reported as an error");
        CHECK(!gm_bus_driven() && gm_ctrl(NDB_PIN_BDAP_OUT) == 1 && gm_ctrl(NDB_PIN_BAPR_OUT) == 1,
              "stuck: BD and the strobes released");
        bus_force_idle();
        nd_bus_gpio_poll(g_active);
        nd_bus_gpio_poll(g_active);
        CHECK(bus_all_released(), "stuck: nothing left on the bus");
        CHECK(!grant_blocked(), "stuck: grant chain passes again");

        /* ---- and the next word works again ---- */
        bus_reset();
        err = true;
        passes = dma_word(hal, MEM_ADDR, false, 0u, &rd, &err, 200);
        CHECK(passes > 0 && !err && rd == MEM_WORD, "after: a normal read works again");
        dma_pass(); dma_pass();
        CHECK(bus_all_released(), "after: nothing left on the bus");
    }

    /* Inside every poll so far: address on BD before BAPR, nothing changed
     * under a strobe, strobes released before BD is let go. */
    CHECK_EQ(gm_order_violations(), 0, "order: BD and our strobes always moved in the safe order");

    /* The two chains are independent halves of U14. */
    CHECK(!chain_blocked(), "dma: the IDENT chain was never touched by the grant gate");
    poll_cycle(REL, REL, REL, REL, 0xFFFFFFu);          /* pins back to idle for what follows */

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

    /* =================== MASTER CLEAR (BMCL~) =========================== *
     * Not a reboot: the bus side goes back to its start (see
     * nd_master_clear.h), the firmware keeps running. */
    {
        const nd_bus_hal *hal = nd_bus_gpio_dma_hal();
        nd_bus_gpio_stats before, after;
        uint16_t rd = 0u;
        bool err = false;
        int i, passes;

        nd_bus_gpio_get_stats(&before);
        CHECK(!nd_bus_gpio_take_master_clear(), "bmcl: nothing to take before any BMCL");

        /* an interrupt line low and our DMA write stuck on the bus */
        nd_bus_gpio_set_int(12u, true);
        idle_poll();
        idle_poll();
        CHECK_EQ(gm_int_bus(), 0x4u, "bmcl: BINT12 low before the clear");
        bus_reset();
        g_bus.never_answer = true;
        CHECK(hal->dma_start(NULL, MEM_ADDR, true, 0x7E7Eu), "bmcl: a DMA word started");
        for (i = 0; i < 40 && gm_ctrl(NDB_PIN_BDAP_OUT) != 0; i++)
            dma_pass();
        CHECK(gm_ctrl(NDB_PIN_BDAP_OUT) == 0 && gm_bus_driven(), "bmcl: our write is on the bus (BDAP, BD)");

        /* a BMCL~ pulse that comes and goes between two polls */
        gm_set_pin(NDB_PIN_BMCL_IN, 1);
        gm_set_pin(NDB_PIN_BMCL_IN, 0);
        bus_force_idle();
        g_bus.parked = true;
        nd_bus_gpio_poll(g_active);
        CHECK(bus_all_released(), "bmcl: everything of ours off the bus in the same poll");
        CHECK_EQ(gm_int_bus(), 0x0u, "bmcl: interrupt lines released");
        CHECK(!chain_blocked() && !grant_blocked(), "bmcl: both chains pass");
        CHECK(!hal->dma_busy(NULL), "bmcl: the DMA word is dropped (no completion)");
        CHECK(nd_bus_gpio_take_master_clear(), "bmcl: the bus loop is told");
        CHECK(!nd_bus_gpio_take_master_clear(), "bmcl: ... once");
        nd_bus_gpio_get_stats(&after);
        CHECK_EQ(after.master_clears - before.master_clears, 1u, "bmcl: counted once");
        CHECK_EQ(after.mcl_dma_dropped - before.mcl_dma_dropped, 1u, "bmcl: the dropped word is counted");
        /* the devices were reset by the bus loop: no interrupt wanted any more */
        nd_bus_gpio_set_int(12u, false);
        idle_poll();
        idle_poll();
        CHECK(bus_all_released() && gm_int_bus() == 0x0u && !breq_asserted(),
              "bmcl: still nothing on the bus a poll later (the word is not requested again)");

        /* BMCL~ held: nothing goes out while it is low, one clear for it */
        gm_set_pin(NDB_PIN_BMCL_IN, 1);
        idle_poll();
        CHECK(nd_bus_gpio_master_clear_held(), "bmcl held: seen as held");
        CHECK(nd_bus_gpio_take_master_clear(), "bmcl held: a new clear");
        nd_bus_gpio_set_int(10u, true);
        CHECK(hal->dma_start(NULL, MEM_ADDR, false, 0u), "bmcl held: a DMA word asked for");
        for (i = 0; i < 5; i++)
            idle_poll();
        CHECK(gm_int_bus() == 0x0u && !breq_asserted() && bus_all_released(),
              "bmcl held: no interrupt line, no BREQ, nothing driven");
        CHECK(!nd_bus_gpio_take_master_clear(), "bmcl held: no second clear for the same assertion");
        gm_set_pin(NDB_PIN_BMCL_IN, 0);
        idle_poll();
        idle_poll();
        CHECK(!nd_bus_gpio_master_clear_held(), "bmcl held: released");
        CHECK_EQ(gm_int_bus(), 0x1u, "bmcl held: a line raised after the reset goes out after it");

        /* and the word asked for during the hold goes through after it */
        bus_reset();
        for (passes = 1; passes <= 60; passes++)
        {
            dma_pass();
            if (hal->dma_poll(NULL, &rd, &err))
                break;
        }
        CHECK(passes <= 60 && !err && rd == MEM_WORD && g_bus.addr == MEM_ADDR,
              "bmcl: a DMA word goes through afterwards");
        nd_bus_gpio_set_int(10u, false);
        idle_poll();
        idle_poll();

        /* and an IOX read is answered */
        poll_cycle(ASR, REL, REL, REL, INV(DEV_RD_ADDR));
        poll_cycle(REL, ASR, REL, REL, INV(DEV_RD_ADDR));
        poll_cycle(REL, ASR, ASR, REL, INV(DEV_RD_ADDR));
        CHECK(gm_bus_driven() && gm_ctrl(NDB_PIN_BDRY_OUT) == 0 &&
              gm_output_latch() == INV(DEV_RD_DATA), "bmcl: an IOX read is answered afterwards");
        poll_cycle(REL, REL, ASR, REL, INV(DEV_RD_ADDR));
        poll_cycle(REL, REL, REL, REL, 0xFFFFFFu);
        CHECK(bus_all_released(), "bmcl: released after that read");
    }

    CHECK_EQ(gm_order_violations(), 0, "order: still none at the end of the run");

    TD_DONE();
}
