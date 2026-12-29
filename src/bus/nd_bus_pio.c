/**************************************************************************
** ND BUS PIO BACKEND - see nd_bus_pio.h.                                 **
**                                                                        **
** What happens where:                                                    **
**                                                                        **
**  IOX and IDENT. The CPU's address is latched by hardware at BAPR~. C    **
**  does not have to see BAPR~: it sees the cycle itself - BIOXE~ low, or   **
**  BINIDENT~ low at our blocked slot - and the CPU waits there until it is **
**  answered. C then (1) has ndb_dbus read the address out of the latches,  **
**  (2) puts it to the verified nd_bus_slave / nd_bus_ident_gate machines,  **
**  exactly as the polled backend does, and (3) hands ndb_exec a script     **
**  that plays the answer on the pins. A write's data word is fetched with  **
**  the CAPTURE strobe in between. A script ends by raising a flag; until   **
**  that flag is seen nothing new is started.                               **
**                                                                        **
**  Memory. A cycle to our own RAM goes the same way: BDAP~ falls, the lines   **
**  that ndb_ichain noted at BAPR~ say whether it is a memory cycle and which  **
**  way, the address comes out of the latches, and a script answers. A write  **
**  is answered first and stored after it.                                    **
**                                                                        **
**  DMA. dma_start() queues the word (address, data, strobe patterns) and   **
**  one token for ndb_grant. From there to the end of the cycle no C code   **
**  takes part; this file only collects the result.                         **
**                                                                        **
**  Both at once. While a DMA word waits for its grant the CPU still runs   **
**  cycles, and C looks at each one (a latch read) and answers those that   **
**  are ours. A grant cannot come while a CPU cycle is in progress - but a  **
**  command of C's can reach the PIO late, after that cycle. The PIO        **
**  programs sort that out between themselves (see "WHO MAY USE DBUS WHEN"  **
**  in nd_bus_engine.pio).                                                  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stddef.h>
#include <string.h>

#include "nd_bus_pio.h"
#include "nd_dev_lock.h"
#include "nd_bus_pins.h"
#include "nd_bus_ident_gate.h"
#include "nd_intmap.h"

#define BD_RELEASED   0xFFFFFFu

/* ---- ndb_dbus words ------------------------------------------------------ */
#define TAG_ADDR   0xA1u        /* plain read: the address the latches hold     */
#define TAG_DATA   0xD2u        /* CAPTURE strobe, then read: an IOX write word */
#define TAG_MASK   0x33u        /* the interrupt mask was written               */
#define TAG_DMA    0x4Du        /* our own DMA read (the word in X)             */

#define DBUS_WORD(first, second, tag) \
    ((uint32_t)(first) | ((uint32_t)(second) << 8) | ((uint32_t)(tag) << 16))

/* The result, two words: [11:0] U1 + bus bits, [23:12] U2 + bus bits,
 * [31:24] U3; then the tag.
 * The bus bits (BAPR, BIOXE, BDAP, BDRY; 1 = asserted) are taken in the same
 * clock cycle as the byte beside them, about 50 ns apart for U1 and U2. */
#define RX_TAG(w)      ((uint8_t)(w))
#define RX_BD24(w)     (RX_BD16(w) | (((w) >> 24) << 16))
#define RX_BD16(w)     ((uint32_t)(((w) & 0xFFu) | ((((w) >> 12) & 0xFFu) << 8)))
/* BIOXE~ low at both bytes: both are from ONE IOX cycle, the one whose data
 * phase is running. (Between two cycles BIOXE~ is high for far longer than
 * 50 ns: the gap, then the whole address cycle.) */
#define RX_BIOXE_BOTH(w)  (((((w) >> 9) & 1u) != 0u) && ((((w) >> 21) & 1u) != 0u))
/* BAPR~ low at either byte: an address is being clocked in right now. */
#define RX_BAPR_ANY(w)    (((((w) >> 8) & 1u) != 0u) || ((((w) >> 20) & 1u) != 0u))

/* ---- ndb_dma_cycle word (see nd_bus_engine.pio) -------------------------- */
#define CYCLE_WRITE   0x06BABu
#define CYCLE_READ    0x0FFEFu

/* ---- ndb_exec scripts: PIO instructions as data --------------------------- *
 * ndb_exec has one optional side-set pin (BD_OE_BUS), so in every instruction
 * bit 12 = "side-set given", bit 11 = its value, bits 10:8 = delay.
 * SET pins: bit 0 BDRY_OUT, bit 1 BINPUT_OUT (1 = released).
 * WAIT pins, from BIOXE_IN: 0 BIOXE, 1 BDAP, 13 BINACK, 17 BINIDENT (1 =
 * asserted). */
#define X_DELAY(n)          ((uint16_t)((n) << 8))
#define X_BD_ON             ((uint16_t)0x1000u)             /* side 0 */
#define X_BD_OFF            ((uint16_t)0x1800u)             /* side 1 */
#define X_NOP               ((uint16_t)0xA042u)             /* mov y, y */
#define X_SET_PINS(v)       ((uint16_t)(0xE000u | (v)))
#define X_WAIT_PIN(pol, p)  ((uint16_t)(0x2020u | ((pol) << 7) | (p)))
#define X_LOAD_GO           ((uint16_t)0xC018u)             /* irq next set 0 */
#define X_DONE              ((uint16_t)0xC003u)             /* irq set 3      */

#define XP_BIOXE     0u
#define XP_BDAP      1u
#define XP_BINACK    13u
#define XP_BINIDENT  17u

#define XS_IDLE      3u         /* BDRY~ and BINPUT~ released */
#define XS_BINPUT    1u         /* BINPUT~ low                */
#define XS_BOTH      0u         /* BINPUT~ and BDRY~ low      */
#define XS_BDRY      2u         /* BDRY~ low                  */

/* IOX read: BINPUT~, wait for BINACK~, data into U7-U9, BD drivers on, 120 ns,
 * BDRY~; let go when BIOXE~ goes high (strobes first, then BD). */
static const uint16_t k_script_read[] = {
    X_SET_PINS(XS_BINPUT),
    X_WAIT_PIN(1u, XP_BINACK),
    X_LOAD_GO,
    X_NOP | X_DELAY(7u),
    X_NOP | X_BD_ON | X_DELAY(7u),
    X_NOP | X_DELAY(7u),
    X_SET_PINS(XS_BOTH),
    X_WAIT_PIN(0u, XP_BIOXE),
    X_SET_PINS(XS_IDLE),
    X_NOP | X_BD_OFF,
    X_DONE,
    X_NOP
};

/* IOX write: the data is in the latches already. BDRY~ until BIOXE~ goes high. */
static const uint16_t k_script_write[] = {
    X_SET_PINS(XS_BDRY),
    X_WAIT_PIN(0u, XP_BIOXE),
    X_SET_PINS(XS_IDLE),
    X_DONE
};

/* IDENT: ident code into U7-U9, BD drivers on, 120 ns, BDRY~; let go when
 * BINIDENT~ goes high. No BINPUT~, no BINACK~. */
static const uint16_t k_script_ident[] = {
    X_WAIT_PIN(1u, XP_BINIDENT),
    X_LOAD_GO,
    X_NOP | X_DELAY(7u),
    X_NOP | X_BD_ON | X_DELAY(7u),
    X_NOP | X_DELAY(7u),
    X_SET_PINS(XS_BDRY),
    X_WAIT_PIN(0u, XP_BINIDENT),
    X_SET_PINS(XS_IDLE),
    X_NOP | X_BD_OFF,
    X_DONE
};

/* Memory read from our own RAM: BDAP~ is low already and nobody drives BD. Data
 * into U7-U9, BD drivers on, 120 ns, BDRY~; let go when BDAP~ goes high. */
static const uint16_t k_script_mem_read[] = {
    X_LOAD_GO,
    X_NOP | X_DELAY(7u),
    X_NOP | X_BD_ON | X_DELAY(7u),
    X_NOP | X_DELAY(7u),
    X_SET_PINS(XS_BDRY),
    X_WAIT_PIN(0u, XP_BDAP),
    X_SET_PINS(XS_IDLE),
    X_NOP | X_BD_OFF,
    X_DONE,
    X_NOP
};

/* Memory write: the word is in the latches already. BDRY~ until BDAP~ goes high. */
static const uint16_t k_script_mem_write[] = {
    X_SET_PINS(XS_BDRY),
    X_WAIT_PIN(0u, XP_BDAP),
    X_SET_PINS(XS_IDLE),
    X_DONE
};

/* ---- limits, in passes of nd_bus_pio_poll() ------------------------------- */
#define CMD_TIMEOUT_POLLS   4096u   /* a DBUS command that never comes back        */
#define DMA_STUCK_POLLS     4096u   /* a granted cycle that never ends (no CPU)    */
#define SCRIPT_END_POLLS    4u      /* the CPU's strobe is high and the script has  *
                                     * not ended (it needs 60 ns): it started too   *
                                     * late and hangs                               */

typedef enum
{
    SL_IDLE = 0,
    SL_IOX_ADDR,        /* BIOXE~ low: waiting for the address out of the latches */
    SL_IOX_DATA,        /* a write to us: waiting for the data word               */
    SL_IOX_ANSWER,      /* the script is answering: waiting for its end           */
    SL_IDENT_ADDR,      /* BINIDENT~ low at our blocked slot: waiting for the code */
    SL_IDENT_MASK,      /* ours: the interrupt line is released first             */
    SL_IDENT_ANSWER,    /* the script is answering: waiting for its end           */
    SL_IDENT_PASSING,   /* a search that is not ours is going by                  */
    SL_MEM_ADDR,        /* a memory cycle: waiting for its address                */
    SL_MEM_DATA,        /* a write to our RAM: waiting for the word               */
    SL_MEM_ANSWER,      /* the script is answering: waiting for its end           */
    SL_WAIT_QUIET       /* the engine was restarted: wait for a quiet bus         */
} slave_state;

static struct
{
    const nd_bus_pio_ll    *ll;
    const nd_bus_slave_dev *dev;
    nd_bus_slave            slave;
    nd_bus_ident_gate       gate;
    slave_state             sl;

    /* strobe edges seen and not yet used (nd_bus_pio_ll.strobe_edges) */
    bool     edge_iox;          /* BIOXE~ fell: a cycle C has not looked at    */
    bool     edge_ident;        /* BINIDENT~ fell                              */
    bool     edge_mem;          /* BDAP~ fell                                  */
    bool     bdap;              /* BDAP~ low, sampled before the edges were read */
    bool     mem_wr;            /* the memory cycle in hand is a write         */
    uint32_t mem_addr;

    /* interrupt lines */
    uint8_t  int_want;          /* what the devices want                       */
    uint8_t  int_bus;           /* what is in U16 = on the bus                 */
    uint8_t  int_writing;       /* the mask a write in flight carries          */
    bool     chain_want;        /* what ndb_ichain was last asked for          */
    bool     chain_blocked;     /* NDB_PIN_OE_DAISY_IDENT, read this pass      */

    /* the one ndb_dbus command in flight */
    bool     cmd_busy;
    uint32_t cmd_polls;
    bool     got_addr, got_data;
    uint32_t rx_word;
    bool     rx_half;           /* the first word of a result is in rx_first   */
    uint32_t rx_first;

    /* the answer script */
    uint32_t script_polls;
    uint32_t answer_raw;        /* an IDENT answer waiting for its mask write  */

    /* DMA */
    bool     dma_busy;          /* a word between dma_start and dma_poll true  */
    bool     dma_queued;        /* its words are in the PIO                    */
    bool     dma_cycle_done;
    bool     dma_have_data;
    bool     dma_acked;
    bool     dma_wr;
    bool     dma_err;
    uint32_t dma_addr;
    uint16_t dma_wdata, dma_rdata;
    uint32_t dma_cycle_polls;
    uint64_t polls;

    /* master clear (BMCL~) */
    bool     mcl_held;          /* BMCL~ asserted at the last look             */
    bool     mcl_taken;         /* a master clear the caller has not taken yet */

    nd_bus_pio_stats stats;
} g;

/* ---- small helpers -------------------------------------------------------- */

/* The interrupt and the bus task share all of `g`. The task's calls keep the
 * interrupt out for their few instructions; the interrupt itself needs
 * nothing, the task cannot run while it does. */
static uint32_t lock(void)
{
    return (g.ll->lock != NULL) ? g.ll->lock(g.ll->ctx) : 0u;
}

static void unlock(uint32_t was)
{
    if (g.ll->unlock != NULL)
        g.ll->unlock(g.ll->ctx, was);
}

/* One command for ndb_dbus: the word first, then the token for ndb_cgate. */
static void dbus_command(uint8_t first, uint8_t second, uint8_t tag)
{
    g.ll->tx_put(g.ll->ctx, NDB_SM_DBUS, DBUS_WORD(first, second, tag));
    g.ll->tx_put(g.ll->ctx, NDB_SM_CGATE, 1u);
    g.cmd_busy  = true;
    g.cmd_polls = 0u;
}

/* The address (or whatever the latches hold) out of U1/U2. U16 is rewritten
 * with the mask it has. */
static void read_latches(void)
{
    g.got_addr = false;
    dbus_command(g.int_bus, g.int_bus, TAG_ADDR);
}

/* A new interrupt mask into U16. X of ndb_dbus - the word our own DMA read
 * strobes with - gets the new mask FIRST: a DMA read can then never put the
 * old mask back, whichever of the two reaches U16 first. Only called with no
 * DMA word queued, or inside a CPU cycle (no grant can come), so ndb_dbus is
 * waiting and its X may be loaded. */
static void mask_write(uint8_t mask)
{
    g.int_writing = mask;
    g.ll->set_x(g.ll->ctx, NDB_SM_DBUS,
                DBUS_WORD(mask | NDB_INTLATCH_CAPTURE, mask, TAG_DMA));
    dbus_command(mask, mask, TAG_MASK);
}

static void run_script(const uint16_t *script, unsigned count)
{
    unsigned i;

    g.ll->flag_clear(g.ll->ctx, NDB_FLAG_SCRIPT_DONE);
    g.script_polls = 0u;
    for (i = 0u; i + 1u < count; i += 2u)
        g.ll->tx_put(g.ll->ctx, NDB_SM_EXEC, (uint32_t)script[i] | ((uint32_t)script[i + 1u] << 16));
}

static uint32_t dma_second_word(void)
{
    return g.dma_wr ? ((~(uint32_t)g.dma_wdata) & 0xFFFFFFu) : BD_RELEASED;
}

/* Put the answer of an IOX read or an IDENT into ndb_load's FIFO. If a DMA
 * word is queued its two words are there already, and ours has to go first:
 * empty the FIFO and queue all three again. Only ever called inside a CPU
 * cycle addressed to us, when no grant can come. */
static void queue_answer(uint32_t raw24)
{
    if (g.dma_queued)
    {
        g.ll->restart(g.ll->ctx, NDB_SM_LOAD);
        g.ll->tx_put(g.ll->ctx, NDB_SM_LOAD, raw24);
        g.ll->tx_put(g.ll->ctx, NDB_SM_LOAD, (~g.dma_addr) & 0xFFFFFFu);
        g.ll->tx_put(g.ll->ctx, NDB_SM_LOAD, dma_second_word());
    }
    else
    {
        g.ll->tx_put(g.ll->ctx, NDB_SM_LOAD, raw24);
    }
}

/* The IDENT chain enable. C only says what it wants; ndb_ichain applies it
 * at the next BAPR~ falling edge and holds it until the one after, like the
 * interrupt status register of ND's own cards (ND-06.016.01 p IV-2-9/IV-2-10:
 * the status is frozen at BAPR~; the 3207 clocks a 74LS273 on BAPR~). A
 * block is therefore in place before the search of that address cycle
 * reaches us, however long the bus takes, and the chain never changes while
 * a search passes. Opening follows the same rule. */
static void chain_apply(bool want_block)
{
    if (want_block != g.chain_want && g.ll->chain_request(g.ll->ctx, want_block))
        g.chain_want = want_block;
}

/* The one change that does not wait for an edge: a search stopped at our
 * blocked slot and is not ours - open now, it goes on to the next slot,
 * late but whole. Any wish still waiting is dropped with it. */
static void chain_open_now(void)
{
    g.ll->chain_open_now(g.ll->ctx);
    g.chain_want = false;
}

/* Everything of ours off the bus and the engine back to its first
 * instructions; interrupt lines released and the chain open, to be built up
 * again by the rules. For the cases that should not happen: a command that
 * never comes back, a DMA cycle that never ends, an answer that started after
 * its cycle was over. A DMA word that was queued is queued again. */
static void engine_reset(void)
{
    g.ll->reset_all(g.ll->ctx);                                 /* flags too: see nd_bus_pio_ll */
    g.ll->release_bus(g.ll->ctx);
    g.ll->flag_clear(g.ll->ctx, NDB_FLAG_BERR_ARM);
    g.ll->flag_clear(g.ll->ctx, NDB_FLAG_BERR);
    g.ll->flag_clear(g.ll->ctx, NDB_FLAG_DMA_CYCLE);
    g.ll->flag_clear(g.ll->ctx, NDB_FLAG_SCRIPT_DONE);

    g.ll->chain_open_now(g.ll->ctx);                            /* opening is always safe */
    g.chain_want = g.chain_blocked = false;
    nd_bus_ident_gate_init(&g.gate);
    if (g.dev != NULL)
        nd_bus_slave_init(&g.slave, g.dev);

    g.cmd_busy   = false;
    g.got_addr   = g.got_data = false;
    g.rx_half    = false;
    g.edge_iox   = g.edge_ident = g.edge_mem = false;
    g.dma_queued = false;
    g.int_bus    = 0u;
    mask_write(0u);
    g.sl = SL_WAIT_QUIET;
}

/* ---- master clear (BMCL~) --------------------------------------------------- *
 * ND's master clear returns every card to its power-on state; the 3207 does
 * it with a one-shot that clears its logic, not by restarting anything. Here:
 * the engine reset above (state machines restarted, bus released, mask 0,
 * chain open, slave and gate machines new), and the DMA word dropped
 * outright - engine_reset() alone would queue it again. The interrupt wishes
 * go too: the devices are being reset, and their new state arrives with the
 * next nd_bus_pio_set_int(). */
static void master_clear(void)
{
    if (g.dma_busy)
        g.stats.mcl_dma_dropped++;
    engine_reset();
    g.dma_busy        = false;
    g.dma_queued      = false;
    g.dma_cycle_done  = false;
    g.dma_have_data   = false;
    g.dma_acked       = false;
    g.dma_err         = false;
    g.dma_cycle_polls = 0u;
    g.answer_raw      = 0u;
    g.script_polls    = 0u;
    g.int_want        = 0u;
    g.mcl_taken       = true;
    g.stats.master_clears++;
    if (g.dev != NULL && g.dev->master_clear != NULL)
        g.dev->master_clear(g.dev->ctx);
}

/* Look at BMCL~: the level now, and the pad's edge latch for a pulse that
 * came and went between two passes. A new master clear is acted on at once.
 * An edge counts as "held" for this pass too, so the same assertion is not
 * cleared a second time when the level is seen in the next pass (the level
 * may be read just before the edge lands, the latch just after). An edge
 * while held means BMCL~ went away and came back between two passes: a new
 * master clear. @return true while BMCL~ is held. */
static bool mcl_service(void)
{
    const bool level = g.ll->pin(g.ll->ctx, NDB_PIN_BMCL_IN);
    const bool edge  = (g.ll->mcl_latched != NULL) && g.ll->mcl_latched(g.ll->ctx);

    if (edge || (level && !g.mcl_held))
        master_clear();
    g.mcl_held = level || edge;
    return g.mcl_held;
}

bool nd_bus_pio_take_master_clear(void)
{
    const uint32_t was = lock();
    const bool taken = g.mcl_taken;

    g.mcl_taken = false;
    unlock(was);
    return taken;
}

bool nd_bus_pio_master_clear_held(void)
{
    return g.mcl_held;
}

/* ---- init ------------------------------------------------------------------ */

void nd_bus_pio_init(const nd_bus_pio_ll *ll)
{
    memset(&g, 0, sizeof g);
    g.ll = ll;
    nd_bus_ident_gate_init(&g.gate);
    g.ll->chain_open_now(g.ll->ctx);                           /* chain passes */
    /* U16 powers up with anything in it: write "all released". */
    mask_write(0u);
}

void nd_bus_pio_set_int(uint16_t level, bool assert)
{
    uint8_t  bit;
    uint32_t was;

    if (level < 10u || level > 13u)
        return;
    bit = (uint8_t)(1u << (level - 10u));
    was = lock();                       /* an IDENT answer changes it too */
    if (assert) g.int_want |= bit;
    else        g.int_want &= (uint8_t)~bit;
    unlock(was);
}

void nd_bus_pio_get_stats(nd_bus_pio_stats *out)
{
    if (out != NULL)
        *out = g.stats;
}

/* ---- DMA: the nd_bus_hal ---------------------------------------------------- */

static void dma_service(void);

static bool pio_dma_start(void *ctx, uint32_t address, bool is_write, uint16_t wdata)
{
    uint32_t was;

    (void)ctx;
    was = lock();
    if (g.dma_busy)
    {
        unlock(was);
        return false;
    }
    g.dma_addr  = address & 0xFFFFFFu;
    g.dma_wr    = is_write;
    g.dma_wdata = wdata;
    g.dma_busy  = true;
    g.dma_queued = g.dma_cycle_done = g.dma_have_data = g.dma_acked = g.dma_err = false;
    if (!g.mcl_held)                    /* held: the poll does it when BMCL~ is gone */
        dma_service();                  /* into the PIO at once */
    unlock(was);
    return true;
}

static bool pio_dma_poll(void *ctx, uint16_t *out_rdata, bool *out_err)
{
    uint32_t was;
    bool     done;

    (void)ctx;
    was  = lock();
    done = g.dma_busy && g.dma_acked;
    if (done)
    {
        if (out_rdata) *out_rdata = g.dma_rdata;
        if (out_err)   *out_err   = g.dma_err;
        g.dma_busy = false;
    }
    unlock(was);
    return done;
}

static bool pio_dma_busy(void *ctx)
{
    (void)ctx;
    return g.dma_busy;
}

static uint64_t pio_dma_ticks(void *ctx)
{
    (void)ctx;
    return g.polls;
}

static const nd_bus_hal g_dma_hal = {
    .dma_start = pio_dma_start,
    .dma_poll  = pio_dma_poll,
    .dma_busy  = pio_dma_busy,
    .ticks     = pio_dma_ticks,
    .lock      = nd_dev_lock,
    .unlock    = nd_dev_unlock
};

const nd_bus_hal *nd_bus_pio_dma_hal(void)
{
    return &g_dma_hal;
}

/* Hand the word to the PIO. ndb_grant's token goes last: everything else must
 * be in place when the grant comes. */
static void dma_queue(void)
{
    g.ll->restart(g.ll->ctx, NDB_SM_BERR);
    g.ll->flag_clear(g.ll->ctx, NDB_FLAG_BERR_ARM);
    g.ll->flag_clear(g.ll->ctx, NDB_FLAG_BERR);
    g.ll->tx_put(g.ll->ctx, NDB_SM_LOAD, (~g.dma_addr) & 0xFFFFFFu);
    g.ll->tx_put(g.ll->ctx, NDB_SM_LOAD, dma_second_word());
    g.ll->tx_put(g.ll->ctx, NDB_SM_CYCLE, g.dma_wr ? CYCLE_WRITE : CYCLE_READ);
    g.ll->tx_put(g.ll->ctx, NDB_SM_GRANT, 1u);
    g.dma_queued      = true;
    g.dma_cycle_done  = false;
    g.dma_have_data   = false;
    g.dma_cycle_polls = 0u;
}

static void dma_service(void)
{
    uint32_t word;

    if (!g.dma_busy || g.dma_acked)
    {
        while (g.ll->rx_get(g.ll->ctx, NDB_SM_CYCLE, &word))
            ;                           /* nobody's: it would interrupt for ever */
        return;
    }

    if (!g.dma_queued)
    {
        /* At once, also in the middle of a CPU cycle to us: BREQ~ may go out
         * then (the grant comes after the cycle), and an answer that is still
         * to be loaded goes in front of the DMA words (queue_answer). */
        dma_queue();
        return;
    }

    if (!g.dma_cycle_done && g.ll->rx_get(g.ll->ctx, NDB_SM_CYCLE, &word))
        g.dma_cycle_done = true;

    if (g.dma_cycle_done && (g.dma_wr || g.dma_have_data))
    {
        g.dma_err    = g.ll->flag(g.ll->ctx, NDB_FLAG_BERR);
        g.dma_queued = false;
        g.dma_acked  = true;
        if (g.dma_err) g.stats.dma_berror++;
        else           g.stats.dma_words++;
    }
}

/* Granted and never ended: there is no CPU to time the cycle out. Counted in
 * passes of the bus task, not in interrupts. */
static void dma_watch(void)
{
    if (!g.dma_busy || g.dma_acked || !g.dma_queued)
        return;
    if (g.ll->flag(g.ll->ctx, NDB_FLAG_DMA_CYCLE))
    {
        if (++g.dma_cycle_polls >= DMA_STUCK_POLLS)
        {
            engine_reset();
            g.dma_rdata = 0u;
            g.dma_err   = true;
            g.dma_acked = true;
            g.stats.dma_stuck++;
        }
    }
    else
    {
        g.dma_cycle_polls = 0u;
    }
}

/* ---- what ndb_dbus delivered ------------------------------------------------ */

static void take_results(void)
{
    uint32_t word, tag;

    while (g.ll->rx_get(g.ll->ctx, NDB_SM_DBUS, &tag))
    {
        if (!g.rx_half)                 /* the tag is a cycle or two behind it */
        {
            g.rx_first = tag;
            g.rx_half  = true;
            continue;
        }
        g.rx_half = false;
        word      = g.rx_first;
        switch (RX_TAG(tag))
        {
        case TAG_DMA:
            g.dma_rdata     = (uint16_t)((~RX_BD16(word)) & 0xFFFFu);
            g.dma_have_data = true;
            break;
        case TAG_ADDR:
            g.rx_word  = word;
            g.got_addr = true;
            g.cmd_busy = false;
            break;
        case TAG_DATA:
            g.rx_word  = word;
            g.got_data = true;
            g.cmd_busy = false;
            break;
        case TAG_MASK:
            g.int_bus  = g.int_writing;
            g.cmd_busy = false;
            break;
        default:
            break;
        }
    }
}

static void cmd_watch(void)
{
    /* A command is held back while our own DMA cycle runs: that time does not
     * count (a cycle that never ends is dma_service's case). */
    if (g.cmd_busy && !g.ll->flag(g.ll->ctx, NDB_FLAG_DMA_CYCLE) &&
        ++g.cmd_polls >= CMD_TIMEOUT_POLLS)
    {
        g.stats.cmd_timeouts++;
        engine_reset();
    }
}

/* ---- the slave side ----------------------------------------------------------- */

static void slave_levels(nd_bus_slave_in *in, uint32_t raw)
{
    in->bapr_n     = true;
    in->bmem_n     = true;
    in->bioxe_n    = true;
    in->binack_n   = true;
    in->outident_n = true;
    in->bd_out_n   = raw;
}

static void gate_levels(nd_ident_gate_in *in, uint32_t raw)
{
    in->bapr_n           = true;
    in->bioxe_n          = true;
    in->inident_n        = true;
    in->bd_out_n         = raw;
    in->want_mask        = g.int_want;
    in->chain_is_blocked = g.chain_blocked;
}

/* The lines as the devices want them now. Asked wherever a register access may
 * have changed it, and in every poll for what the disc side raised. */
static void int_wishes(void)
{
    if (g.dev != NULL && g.dev->int_bits != NULL)
        g.int_want = nd_intmap_sum(g.dev->int_bits(g.dev->ctx));
}

/* The slave machine with every line released: whatever cycle it was in is
 * over. */
static void slave_released(void)
{
    nd_bus_slave_in  in;
    nd_bus_slave_out out;

    nd_bus_slave_cycle_not_ours(&g.slave);
    slave_levels(&in, BD_RELEASED);
    nd_bus_slave_step(&g.slave, &in, &out);
}

/* Write the mask the gate allows on the bus, if it differs. Not with a DMA
 * word queued: its grant may come at any moment, and X of ndb_dbus (which a
 * DMA read uses) may only be loaded while ndb_dbus is surely waiting. The
 * line then changes between two DMA words. */
static void mask_service(uint8_t allowed)
{
    if (allowed == g.int_bus || g.cmd_busy || g.dma_queued)
        return;
    mask_write(allowed);
}

/* The IOX cycle whose address or data came back is not ours, or is over. The
 * next one announces itself: every fall of BIOXE~ is latched at the pad, also
 * while this one is being looked at (edge_iox). */
static void iox_leave(void)
{
    slave_released();
    g.sl = SL_IDLE;
}

/* Has the answer script run to its end? Its flag also raised the interrupt. */
static bool script_finished(void)
{
    if (!g.ll->flag(g.ll->ctx, NDB_FLAG_SCRIPT_DONE))
        return false;
    g.ll->flag_clear(g.ll->ctx, NDB_FLAG_SCRIPT_DONE);
    return true;
}

/* A script that has not ended although the CPU's strobe is high started after
 * its cycle was over (the CPU gave up) and may hang with a line pulled low:
 * everything is restarted. Counted in passes of the bus task. */
static void script_watch(bool strobe_low)
{
    if (strobe_low || g.ll->flag(g.ll->ctx, NDB_FLAG_SCRIPT_DONE))
    {
        g.script_polls = 0u;
    }
    else if (++g.script_polls >= SCRIPT_END_POLLS)
    {
        g.stats.script_aborts++;
        engine_reset();
    }
}

/* Is BDAP~ low for a memory cycle of somebody else's, one we have not looked at?
 * BDAP~ is also low in an IOX and in our own DMA cycle: the lines noted at BAPR~
 * tell. Refresh has no BAPR~ and no BDAP~. */
static bool mem_cycle_new(void)
{
    uint32_t lines;

    if (!g.edge_mem)
        return false;
    if (g.dev == NULL || g.dev->mem_claims == NULL ||
        !g.ll->pin(g.ll->ctx, NDB_PIN_BDAP_IN) ||
        g.ll->flag(g.ll->ctx, NDB_FLAG_DMA_CYCLE))
    {
        g.edge_mem = false;             /* over already; a newer one has a new edge */
        return false;
    }
    lines = g.ll->bapr_lines(g.ll->ctx);
    if ((lines & NDB_LINE_BMEM) == 0u)
    {
        g.edge_mem = false;
        return false;
    }
    g.mem_wr = (lines & NDB_LINE_BINPUT) != 0u;
    return true;
}

/* The memory cycle the latches were read for is still running: BDAP~ was low
 * before the edges were read and has not fallen again. So there was no new BAPR~
 * either, and what was read belongs to it. */
static bool mem_cycle_same(void)
{
    return g.bdap && !g.edge_mem;
}

/* One step. `bioxe` and `binident` were sampled BEFORE the edge latches were
 * read: a strobe that is low then, with no new edge after, is still the cycle
 * the latches were read for. */
static void slave_step(bool bioxe, bool binident)
{
    nd_bus_slave_in   in;
    nd_bus_slave_out  out;
    nd_ident_gate_in  gin;
    nd_ident_gate_out gout;
    uint32_t raw;

    g.chain_blocked = g.ll->pin(g.ll->ctx, NDB_PIN_OE_DAISY_IDENT);

    switch (g.sl)
    {
    case SL_IDLE:
        if (mem_cycle_new())
        {
            if (g.cmd_busy)
                break;                  /* a mask write is on its way: its end interrupts */
            g.edge_mem = false;
            read_latches();
            g.sl = SL_MEM_ADDR;
            break;
        }
        /* Here the other way round: sampled after the edge latches were read.
         * High now = that cycle is over already; one that begins after this
         * look latches a new edge and interrupts again. */
        bioxe    = g.ll->pin(g.ll->ctx, NDB_PIN_BIOXE_IN);
        binident = g.ll->pin(g.ll->ctx, NDB_PIN_INIDENT_IN);
        if (!bioxe && !binident)
        {
            g.edge_iox = g.edge_ident = false;
            /* Nothing at our slot: let the gate block or open the chain and
             * put interrupt lines on the bus. The block is asked for first and
             * the line goes out at once, in the same pass: there is no block
             * to wait for, because ndb_ichain takes the wish (within 4 PIO
             * cycles, before ndb_dbus can get the line out) and applies it at
             * the next BAPR~ edge - the edge of any search our line can cause.
             * So the gate is told the chain is blocked as soon as it is
             * WANTED, not when the pin shows it. */
            gate_levels(&gin, BD_RELEASED);
            gin.chain_is_blocked = g.chain_want;
            nd_bus_ident_gate_step(&g.gate, &gin, &gout);
            chain_apply(gout.chain_block);
            if (gout.chain_block && g.chain_want && !gin.chain_is_blocked)
            {
                gate_levels(&gin, BD_RELEASED);         /* the wish is out: the line may go */
                gin.chain_is_blocked = true;
                nd_bus_ident_gate_step(&g.gate, &gin, &gout);
            }
            mask_service(gout.bus_mask);
            break;
        }
        if (g.cmd_busy)
            break;                      /* a mask write is on its way: its end interrupts */
        if (bioxe)
        {
            if (!g.edge_iox)
                break;                  /* seen already: a cycle for another card */
            g.edge_iox = false;
            read_latches();
            g.sl = SL_IOX_ADDR;
            break;
        }
        if (!g.edge_ident)
            break;
        g.edge_ident = false;
        if (g.chain_blocked)
        {
            read_latches();             /* the search stops at us: is it ours? */
            g.sl = SL_IDENT_ADDR;
        }
        else
        {
            g.sl = SL_IDENT_PASSING;    /* the chain passes: not our search */
        }
        break;

    case SL_IOX_ADDR:
        if (!g.got_addr)
            break;
        g.got_addr = false;
        if (!bioxe || g.edge_iox || !RX_BIOXE_BOTH(g.rx_word))
        {
            /* BIOXE~ was not low all through the read, is high now, or has
             * fallen again: that cycle is over (somebody else answered it) and
             * the two bytes may not even be from one address. Never act on
             * that. */
            g.stats.stale_cycles++;
            iox_leave();
            break;
        }
        raw = RX_BD16(g.rx_word) | 0xFF0000u;

        slave_released();
        slave_levels(&in, raw);
        in.bapr_n = false;                              /* the address cycle */
        nd_bus_slave_step(&g.slave, &in, &out);

        if (g.slave.phase == ND_BUS_SLAVE_WRITE)
        {
            g.got_data = false;
            dbus_command(g.int_bus | NDB_INTLATCH_CAPTURE, g.int_bus, TAG_DATA);
            g.sl = SL_IOX_DATA;
        }
        else if (g.slave.phase == ND_BUS_SLAVE_READ)
        {
            slave_levels(&in, raw);
            in.bioxe_n = false;                         /* the data phase: BINPUT~ */
            nd_bus_slave_step(&g.slave, &in, &out);
            in.binack_n = false;                        /* the device is read      */
            nd_bus_slave_step(&g.slave, &in, &out);
            int_wishes();                               /* reading may drop an interrupt */
            queue_answer(out.bd_in_n & 0xFFFFFFu);
            run_script(k_script_read, sizeof k_script_read / sizeof k_script_read[0]);
            g.stats.iox_answered++;
            g.sl = SL_IOX_ANSWER;
        }
        else
        {
            iox_leave();                                /* a cycle for somebody else */
        }
        break;

    case SL_IOX_DATA:
        if (!g.got_data)
            break;
        g.got_data = false;
        if (!bioxe || g.edge_iox || !RX_BIOXE_BOTH(g.rx_word))
        {
            /* The cycle is over (the CPU gave up on us): no write to the
             * device, no BDRY~. */
            g.stats.stale_cycles++;
            iox_leave();
            break;
        }
        raw = RX_BD16(g.rx_word) | 0xFF0000u;
        slave_levels(&in, raw);
        in.bioxe_n = false;                             /* the device is written */
        nd_bus_slave_step(&g.slave, &in, &out);
        int_wishes();
        run_script(k_script_write, sizeof k_script_write / sizeof k_script_write[0]);
        g.stats.iox_answered++;
        g.sl = SL_IOX_ANSWER;
        break;

    case SL_IOX_ANSWER:
        if (!script_finished())
            break;
        slave_levels(&in, BD_RELEASED);                 /* BIOXE~ high: the end */
        nd_bus_slave_step(&g.slave, &in, &out);
        g.sl = SL_IDLE;
        break;

    case SL_MEM_ADDR:
        if (!g.got_addr)
            break;
        g.got_addr = false;
        g.mem_addr = (~RX_BD24(g.rx_word)) & 0xFFFFFFu;
        if (!mem_cycle_same() || !g.dev->mem_claims(g.dev->ctx, g.mem_addr))
        {
            g.sl = SL_IDLE;             /* over, or another card's memory */
            break;
        }
        if (g.mem_wr)
        {
            g.got_data = false;
            dbus_command(g.int_bus | NDB_INTLATCH_CAPTURE, g.int_bus, TAG_DATA);
            g.sl = SL_MEM_DATA;
            break;
        }
        queue_answer((~g.dev->mem_read(g.dev->ctx, g.mem_addr)) & 0xFFFFFFu);
        run_script(k_script_mem_read, sizeof k_script_mem_read / sizeof k_script_mem_read[0]);
        g.stats.mem_reads++;
        g.sl = SL_MEM_ANSWER;
        break;

    case SL_MEM_DATA:
        if (!g.got_data)
            break;
        g.got_data = false;
        if (!mem_cycle_same())
        {
            g.stats.stale_cycles++;     /* the CPU gave up on us: nothing is stored */
            g.sl = SL_IDLE;
            break;
        }
        /* BDRY~ first, the word into the RAM after it: whoever reads it next comes
         * through this interrupt too, or waits for the devices' lock. */
        run_script(k_script_mem_write, sizeof k_script_mem_write / sizeof k_script_mem_write[0]);
        g.dev->mem_write(g.dev->ctx, g.mem_addr, (uint16_t)(~RX_BD16(g.rx_word)));
        g.stats.mem_writes++;
        g.sl = SL_MEM_ANSWER;
        break;

    case SL_MEM_ANSWER:
        if (script_finished())
            g.sl = SL_IDLE;
        break;

    case SL_IDENT_ADDR:
        if (!g.got_addr)
            break;
        g.got_addr = false;
        if (!binident || g.edge_ident || RX_BAPR_ANY(g.rx_word))
        {
            /* The search is gone, or a new address was being clocked in while
             * the latches were read. Look again from the start. */
            g.stats.stale_cycles++;
            g.edge_ident = true;                        /* if BINIDENT~ is low, once more */
            g.sl = SL_IDLE;
            break;
        }
        raw = RX_BD16(g.rx_word) | 0xFF0000u;

        /* The search's address cycle (its level code), then the search. */
        gate_levels(&gin, raw);
        gin.bapr_n = false;
        nd_bus_ident_gate_step(&g.gate, &gin, &gout);
        gate_levels(&gin, raw);
        gin.inident_n = false;
        nd_bus_ident_gate_step(&g.gate, &gin, &gout);

        slave_released();
        slave_levels(&in, raw);
        in.bapr_n = false;
        nd_bus_slave_step(&g.slave, &in, &out);
        slave_levels(&in, raw);
        in.outident_n = gout.ident_n;                   /* shown only if it is ours */
        nd_bus_slave_step(&g.slave, &in, &out);

        if (!gout.ident_n && g.slave.idcode != 0u)
        {
            g.answer_raw = out.bd_in_n & 0xFFFFFFu;
            g.stats.ident_answered++;

            /* The device that answered dropped its request. If nothing else
             * of ours is pending on that level the line is released - before
             * the answer goes out, because both need DBUS. */
            if (g.dev->int_bits != NULL)
            {
                g.int_want &= nd_intmap_sum(g.dev->int_bits(g.dev->ctx));
                nd_bus_ident_gate_release(&g.gate, g.int_want, &gout);
            }
            if (gout.bus_mask != g.int_bus)
            {
                mask_write(gout.bus_mask);              /* inside our cycle: no grant can come */
                g.sl = SL_IDENT_MASK;
            }
            else
            {
                queue_answer(g.answer_raw);
                run_script(k_script_ident, sizeof k_script_ident / sizeof k_script_ident[0]);
                g.sl = SL_IDENT_ANSWER;
            }
        }
        else
        {
            if (!gout.ident_n)                          /* our level, but no device has a code */
                nd_bus_ident_gate_declined(&g.gate, &gout);
            slave_released();
            chain_open_now();                           /* not ours: open now, the search goes on, *
                                                         * late but whole (the one change that     *
                                                         * does not wait for a BAPR~ edge)         */
            g.sl = SL_IDENT_PASSING;
        }
        break;

    case SL_IDENT_MASK:
        if (g.cmd_busy)
            break;
        queue_answer(g.answer_raw);
        run_script(k_script_ident, sizeof k_script_ident / sizeof k_script_ident[0]);
        g.sl = SL_IDENT_ANSWER;
        break;

    case SL_IDENT_ANSWER:
        if (!script_finished())
            break;
        gate_levels(&gin, BD_RELEASED);                 /* BINIDENT~ high: the end */
        nd_bus_ident_gate_step(&g.gate, &gin, &gout);
        slave_levels(&in, BD_RELEASED);
        nd_bus_slave_step(&g.slave, &in, &out);
        g.sl = SL_IDLE;
        break;

    case SL_IDENT_PASSING:
        gate_levels(&gin, BD_RELEASED);
        gin.inident_n = !binident || g.edge_ident;      /* a new edge: that search is over */
        nd_bus_ident_gate_step(&g.gate, &gin, &gout);
        if (!gin.inident_n)
        {
            if (!gout.chain_block)
                chain_apply(false);                     /* opening is always safe */
            break;
        }
        g.sl = SL_IDLE;
        break;

    case SL_WAIT_QUIET:
    default:
        if (!bioxe && !binident && !g.bdap && !g.cmd_busy)
            g.sl = SL_IDLE;
        break;
    }
}

static void slave_service(bool bioxe, bool binident)
{
    const slave_state before = g.sl;

    slave_step(bioxe, binident);

    /* A cycle was wrapped up in this step: the CPU's next cycle may be waiting
     * already, its edge taken while this one was not finished. */
    if (before != SL_IDLE && g.sl == SL_IDLE)
        slave_step(bioxe, binident);
}

/* The levels first, the edge latches after them (see slave_step). */
static void slave_look(void)
{
    const bool bioxe    = g.ll->pin(g.ll->ctx, NDB_PIN_BIOXE_IN);
    const bool binident = g.ll->pin(g.ll->ctx, NDB_PIN_INIDENT_IN);
    unsigned edges;

    g.bdap = g.ll->pin(g.ll->ctx, NDB_PIN_BDAP_IN);
    edges  = g.ll->strobe_edges(g.ll->ctx);
    if (edges & NDB_EDGE_BIOXE)
        g.edge_iox = true;
    if (edges & NDB_EDGE_INIDENT)
        g.edge_ident = true;
    if (edges & NDB_EDGE_BDAP)
        g.edge_mem = true;
    slave_service(bioxe, binident);

    /* A script's end that nobody waits for would interrupt for ever. */
    if (g.sl != SL_IOX_ANSWER && g.sl != SL_IDENT_ANSWER && g.sl != SL_MEM_ANSWER)
        g.ll->flag_clear(g.ll->ctx, NDB_FLAG_SCRIPT_DONE);
}

/* ---- the interrupt --------------------------------------------------------------- */

void nd_bus_pio_event(void)
{
    if (g.dev == NULL)
        return;

    /* BMCL~ first: a master clear beats everything else. While it is held
     * only the engine's own bookkeeping runs (the mask write of the reset
     * finishing): nothing is driven, nothing is started. */
    if (mcl_service())
    {
        (void)g.ll->strobe_edges(g.ll->ctx);
        take_results();
        return;
    }
    take_results();
    dma_service();
    slave_look();                       /* the CPU first: a cycle to us, our interrupt lines */

    /* Our DMA word is done: take it and start the next, whatever the disc side
     * is doing. After the look above, so an interrupt line that has to change
     * gets its turn between two words (mask_service). */
    if (g.dma_busy && g.dma_acked && g.dev->dma_word != NULL)
        g.dev->dma_word(g.dev->ctx);
}

/* ---- the bus task's side ----------------------------------------------------------- */

void nd_bus_pio_stop(void)
{
    const uint32_t was = lock();

    g.dev = NULL;                       /* nd_bus_pio_event() then does nothing */
    unlock(was);
}

/* What no interrupt tells: something that did NOT happen in time, a new wish
 * for the interrupt lines, the bus having gone quiet. A cycle is never begun
 * or answered here - an interrupt that is missing must show up as an
 * unanswered cycle in the tests, not be covered up by this. */
void nd_bus_pio_poll(const nd_bus_slave_dev *dev)
{
    uint32_t was;
    bool     bioxe, binident;

    was = lock();
    if (g.dev != dev)
    {
        nd_bus_slave_init(&g.slave, dev);
        g.dev = dev;
    }
    g.polls++;

    if (mcl_service())
    {
        unlock(was);
        return;
    }
    int_wishes();
    cmd_watch();
    dma_watch();
    if (g.dma_busy && !g.dma_queued)
        dma_service();                  /* after an engine reset: the word again */

    bioxe    = g.ll->pin(g.ll->ctx, NDB_PIN_BIOXE_IN);
    binident = g.ll->pin(g.ll->ctx, NDB_PIN_INIDENT_IN);
    g.bdap   = g.ll->pin(g.ll->ctx, NDB_PIN_BDAP_IN);
    switch (g.sl)
    {
    case SL_IDLE:
        slave_step(bioxe, binident);            /* the chain and the interrupt lines; a  *
                                                 * cycle only if an interrupt saw its edge */
        break;
    case SL_IOX_ANSWER:
        script_watch(bioxe);
        break;
    case SL_IDENT_ANSWER:
        script_watch(binident);
        break;
    case SL_MEM_ANSWER:
        script_watch(g.bdap);
        break;
    case SL_IDENT_PASSING:
    case SL_WAIT_QUIET:
        slave_step(bioxe, binident);
        break;
    default:
        break;                                  /* waiting for the PIO: it interrupts */
    }
    unlock(was);

    /* The first word of a request the disc side has submitted; the words after
     * it follow from the interrupt. Only this core touches the bus. */
    if (dev->dma_word != NULL)
        dev->dma_word(dev->ctx);
}
