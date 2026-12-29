/**************************************************************************
** HOST TEST - the PIO bus engine (src/bus/nd_bus_engine.pio) with its    **
** C driver (src/bus/nd_bus_pio.c), timed                                 **
**                                                                       **
** Runs the eight PIO programs exactly as pioasm assembled them, in the   **
** cycle-accurate PIO model (pio_sim.c), driven by the REAL driver code,  **
** against a model of LOKI's board and of the ND-100 bus that keeps time   **
** in picoseconds:                                                        **
**                                                                       **
**   PIO pins -> pad delay -> 74LVC574A latches, 74LVT16245B BD drivers,   **
**   inverter + MOSFET strobe drivers, 74AHCT125 chain gates -> the bus    **
**   lines -> a bus control unit, a memory, a CPU that runs IOX and IDENT  **
**   cycles, a card behind us -> 74LVC14 receivers -> PIO pins             **
**                                                                       **
** The driver is called every N clock cycles (N is varied): that is the    **
** bus loop on the RP2350, slow or fast.                                   **
**                                                                       **
** Every chip has a delay between a minimum and a maximum (datasheet       **
** values, docs/HARDWARE.md (was CHIP-SELECTION.md); assumed where the   **
** table says                                                            **
** so). A run fixes each delay: all minimum, all maximum, the middle, or   **
** a random mix. The test then CHECKS, at the bus and at each chip:        **
**   DMA  - how long the cycle takes from the grant to BDRY~ (the ND-100's **
**          bus timer allows 8 us); address before and after BAPR~, data   **
**          before BDAP~, direction before BAPR~; a grant is taken or      **
**          passed on, never both and never neither;                       **
**   IOX  - a read or write to one of our registers is answered with the   **
**          right word, inside the 8 us, and let go when BIOXE~ goes high; **
**          a cycle for another card is left alone;                        **
**   IDENT- chain block asked for before an interrupt line goes low; the   **
**          chain changes only at a BAPR~ falling edge (also on a slow     **
**          bus, the search up to 1.2 us after BAPR~); a search for        **
**          our level is answered with the ident code and the line let go; **
**          any other search is passed on; never both;                     **
**   all  - set-up and hold of every latch that is clocked; BD and DBUS    **
**          never have two drivers; nothing of ours is left on the bus.    **
**                                                                       **
** This is a SIMULATION. It proves the programs and the driver against     **
** these models and these numbers - not against a real ND-100. What the    **
** models assume is listed in docs/PIO-BUS-ENGINE.md.                    **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "td_test.h"
#include "pio_sim.h"
#include "nd_bus_pins.h"
#include "nd_bus_pio.h"

#define PICO_NO_HARDWARE 1
#include "nd_bus_engine.pio.h"

typedef int64_t ps_t;                       /* time in picoseconds */
#define NS(x)      ((ps_t)((x) * 1000.0))
#define T_CLK      ((ps_t)6667)             /* 150 MHz system clock */

/* ====================================================================== *
 *  delays                                                                 *
 * ====================================================================== */
typedef struct { double min_ns, max_ns; } span;

/* The board. Maxima from the datasheets (HARDWARE.md (was CHIP-SELECTION.md)); minima taken
 * as 1 ns for the logic parts. "assumed" = no datasheet figure in our table. */
static const span D_PAD      = { 1.0,  4.0 };   /* RP2350 clock edge -> pad (assumed)          */
static const span D_574_CQ   = { 1.0,  7.0 };   /* 74LVC574A clock -> Q                        */
static const span D_574_EN   = { 1.0,  7.5 };   /* 74LVC574A /OE -> Q driven                   */
static const span D_574_DIS  = { 1.0,  8.0 };   /* 74LVC574A /OE -> Q off (assumed)            */
static const span D_245_PD   = { 1.0,  3.3 };   /* 74LVT16245B A -> B                          */
static const span D_245_EN   = { 1.0,  4.5 };   /* 74LVT16245B /OE -> driving                  */
static const span D_245_DIS  = { 1.0,  6.0 };   /* 74LVT16245B /OE -> off (assumed)            */
static const span D_RX       = { 1.0,  6.4 };   /* 74LVC14A, bus line -> pin                   */
static const span D_DRV_ON   = { 5.0, 40.0 };   /* pin low -> line low: inverter + MOSFET on   */
static const span D_DRV_OFF  = {15.0, 60.0 };   /* pin high -> line high: MOSFET off + rise    */
static const span D_XOR      = { 1.0,  5.0 };   /* 74LVC1G86                                   */
static const span D_125_PD   = { 1.0,  8.5 };   /* 74AHCT125 A -> Y                            */
static const span D_125_EN   = { 1.0,  8.0 };
static const span D_125_DIS  = { 1.0, 10.0 };

/* The machine. ND gives few numbers; these ranges are wide on purpose. */
static const span D_BCU_START = {30.0, 300.0 };  /* BREQ~ seen -> BMEM~ low                    */
static const span D_BCU_REL   = { 5.0,  40.0 };  /* BDRY~ low -> BMEM~ and INGRANT~ released    */
static const span D_MEM_EN    = {10.0,  60.0 };  /* BDAP~ low -> read data on BD                */
static const span D_MEM_RDY   = {80.0, 320.0 };  /* BDAP~ low -> BDRY~ low                      */
static const span D_MEM_RELRDY= {10.0,  60.0 };  /* BDAP~ high -> BDRY~ high                    */
static const span D_MEM_RELBD = { 5.0,  40.0 };  /* BDAP~ high -> read data off BD              */

/* The CPU in an IOX or IDENT cycle (ND-06.016.01 Fig. III.2.4/2.5, IV.2.3;
 * the figures of the ND-120 simulation where ND gives none). */
static const span D_CPU_ASETUP = { 40.0,  60.0 };  /* address on BD -> BAPR~ low                */
static const span D_CPU_AHOLD  = { 25.0,  60.0 };  /* BAPR~ low -> BD changes (25 ns measured)  */
static const span D_CPU_APULSE = { 60.0, 100.0 };  /* BAPR~ low for (assumed)                   */
static const span D_CPU_IOXE   = { 40.0,  80.0 };  /* BAPR~ high -> BIOXE~ low                  */
static const span D_CPU_BDOFF  = { 20.0,  50.0 };  /* BINPUT~ low -> the CPU lets go of BD      */
static const span D_CPU_BINACK = { 50.0,  75.0 };  /* BINPUT~ low -> BINACK~ low                */
static const span D_CPU_TAKE   = {  5.0,  20.0 };  /* BDRY~ low -> the CPU takes BD             */
static const span D_CPU_END    = { 30.0,  60.0 };  /* BDRY~ low -> BIOXE~ / BINIDENT~ high      */
static const span D_CPU_TAIL   = { 10.0,  40.0 };  /* BIOXE~ high -> BINACK~ high, BD let go    */
static const span D_CPU_IDENT  = {100.0, 160.0 };  /* BAPR~ low -> BINIDENT~ low at our slot    */

/* What the memory needs from a master, as checked here (targets, not ND
 * figures: ND's own 3207 gives 30-40 ns of address before BAPR~ and holds
 * the address about 70-100 ns in all). */
#define REQ_ADDR_SETUP   NS(40)     /* address valid before BAPR~ falls   */
#define REQ_ADDR_HOLD    NS(50)     /* ... and after it falls             */
#define REQ_DATA_SETUP   NS(40)     /* write data valid before BDAP~ falls */
#define REQ_DIR_SETUP    NS(20)     /* BINPUT~ settled before BAPR~ falls  */
#define REQ_LATCH_SETUP  NS(2)      /* 74LVC574A set-up and hold           */
#define REQ_LATCH_HOLD   NS(2)
/* ... and what the CPU needs from a card that answers it (the 3207 has its
 * data on BD about 100 ns before BDRY~). */
#define REQ_ANSWER_SETUP NS(40)     /* read data / ident code before BDRY~ falls */

#define BUS_TIMEOUT      NS(8000)   /* the ND-100 bus timer */

typedef enum { CORNER_MIN, CORNER_TYP, CORNER_MAX, CORNER_RANDOM } corner;

static corner   g_corner = CORNER_TYP;
static uint32_t g_rng    = 1u;

static uint32_t rng_next(void)
{
    g_rng = g_rng * 1664525u + 1013904223u;
    return g_rng >> 8;
}

static ps_t pick(span s)
{
    switch (g_corner)
    {
    case CORNER_MIN: return NS(s.min_ns);
    case CORNER_MAX: return NS(s.max_ns);
    case CORNER_TYP: return NS((s.min_ns + s.max_ns) / 2.0);
    default:         return NS(s.min_ns) + (ps_t)(rng_next() % (uint32_t)(NS(s.max_ns - s.min_ns) + 1));
    }
}

/* ====================================================================== *
 *  the world: board + bus                                                 *
 * ====================================================================== */
typedef struct { int v; ps_t t; } sig;      /* a wire: level and when it last changed */

enum { L_BAPR, L_BDAP, L_BINPUT, L_BREQ, L_BDRY, L_BERROR, L_BMEM, L_INGRANT,
       L_BIOXE, L_BINACK, L_INIDENT, L_BMCL, L_COUNT };
/* which GPIO reads which line (through a 74LVC14: pin = NOT line) */
static const int k_line_gpio[L_COUNT] = {
    NDB_PIN_BAPR_IN, NDB_PIN_BDAP_IN, NDB_PIN_BINPUT_IN, -1,
    NDB_PIN_BDRY_IN, NDB_PIN_BERROR_IN, NDB_PIN_BMEM_IN, NDB_PIN_INGRANT_IN,
    NDB_PIN_BIOXE_IN, NDB_PIN_BINACK_IN, NDB_PIN_INIDENT_IN, NDB_PIN_BMCL_IN
};

/* A wired-OR line is low while anybody pulls it. */
enum { SRC_LOKI, SRC_MEM /* memory, or another card */, SRC_CPU, SRC_COUNT };

enum { CPU_NONE = 0, CPU_IOX_READ, CPU_IOX_WRITE, CPU_IDENT, CPU_MEM_READ, CPU_MEM_WRITE };

typedef struct
{
    /* fixed for one run */
    ps_t d_pad, d_cq[3], d_bd_pd, d_bd_en, d_bd_dis, d_rx[L_COUNT];
    ps_t d_on[L_COUNT], d_off[L_COUNT];
    ps_t d_u16, d_xor, d_in_en[3], d_in_dis[3], d_u14_pd, d_u14_en, d_u14_dis;
    ps_t d_bcu_start, d_bcu_grant, d_bcu_rel;
    ps_t d_mem_en, d_mem_rdy, d_mem_relrdy, d_mem_relbd;
    ps_t d_cpu_asetup, d_cpu_ahold, d_cpu_apulse, d_cpu_ioxe, d_cpu_bdoff, d_cpu_binack;
    ps_t d_cpu_take, d_cpu_end, d_cpu_tail, d_cpu_ident;
    ps_t d_other;                           /* another card: strobe -> its BDRY~ */
    ps_t d_other_ident;                     /* the card behind us: BOUTIDENT~ -> its BDRY~ */
    ps_t d_bcu_gap;                         /* end of a CPU cycle -> a DMA round may begin */

    ps_t now;

    /* PIO pads as outputs */
    int      pin[PIO_SIM_NGPIO];            /* level at the pad */
    uint8_t  dbus_out;                      /* what the PIO drives on DBUS */
    bool     dbus_dir;                      /* PIO drives DBUS */
    ps_t     dbus_t;                        /* last change of what the PIO drives */

    /* output latches U7-U9 and BD drivers U4/U5 */
    uint8_t  u789[3];
    ps_t     le_rise_t[3];
    bool     bd_ours;
    /* interrupt latch U16, clock gate U19, input latches U1-U3 */
    uint8_t  u16;
    int      u16_writes;
    ps_t     le_int_rise_t;
    sig      capture, latch_clk;
    uint8_t  u123[3];
    bool     in_en[3];
    ps_t     latch_clk_rise_t;
    int      capture_clocks;
    /* the two chain gates of U14 */
    bool     u14_on;                        /* grant chain passes */
    sig      outgrant;
    bool     u14i_on;                       /* IDENT chain passes */
    sig      outident;
    int      outident_falls;

    /* the bus */
    bool     pulls[L_COUNT][SRC_COUNT];
    sig      line[L_COUNT];
    sig      in_pad[L_COUNT];               /* the receivers' outputs */
    bool     mem_master;                    /* the memory cycle is a DMA card's: other timing */
    bool     iox_bdap;                      /* the CPU pulls BDAP~ with BIOXE~, as recorded on an ND-120 */
    bool     bmem_short;                    /* BMEM~ is let go before the memory has answered */
    unsigned strobe_edge;                   /* the same of BIOXE_IN and INIDENT_IN: NDB_EDGE_* */
    bool     mcl_edge;                      /* the BMCL_IN pad's rising-edge latch (IO_BANK0 INTR) */
    bool     mem_drives;                    /* memory or another card drives BD */
    uint32_t mem_bd;
    bool     cpu_drives;
    uint32_t cpu_bd;
    uint32_t bd;
    ps_t     bd_t;

    /* bus control unit */
    bool     bcu_round;                     /* BMEM~ is low for a DMA round */
    bool     bcu_start_pending;
    bool     bus_tail;                      /* a round's BDRY~ fell and has not risen yet:
                                             * the bus is not free (ND-06.016.01 p140-141) */
    int      bcu_round_id;
    bool     bcu_timeout_on;                /* the CPU's bus timer runs */
    ps_t     bcu_round_t;
    bool     foreign_round;                 /* this round was started for a card behind us */
    bool     cpu_busy;                      /* the CPU runs memory cycles back to back    */
    bool     cpu_cycle;                     /* BMEM~ is low for a CPU cycle (no grant)    */
    int      rounds_taken, rounds_passed;
    bool     blocked_at_bmem;               /* U14 was already off when this round's BMEM~ fell */
    bool     foreign_served;
    /* memory */
    bool     mem_dead;
    uint8_t  cpu_got_high;                  /* BD16-23 of a memory read */
    uint16_t mem_word;                      /* what a read returns */
    uint32_t mem_addr;                      /* what memory saw */
    bool     mem_write;
    uint16_t mem_data;
    int      mem_cycles;
    ps_t     addr_hold_until;
    bool     data_hold;                     /* write data must stay until BDRY~ */

    /* the CPU's IOX / IDENT cycle */
    int      cpu_req_kind;                  /* the cycle asked for */
    int      cpu_kind;                      /* the cycle running, CPU_NONE = none */
    int      cpu_id;
    uint32_t cpu_addr;                      /* IOX address, or the IDENT level code */
    uint16_t cpu_wdata;
    bool     cpu_other_answers;             /* another card answers (IOX), or sits behind us (IDENT) */
    bool     cpu_no_binack;                 /* a CPU that never answers BINPUT~ (for the fault test) */
    uint16_t other_code;                    /* that card's ident code */
    bool     cpu_wait;                      /* strobe low, waiting for BDRY~ */
    bool     cpu_binput_seen;
    bool     cpu_got_bdry;
    bool     cpu_ending;
    bool     cpu_done;
    bool     cpu_timed_out;
    uint16_t cpu_got;                       /* what the CPU took from BD */
    ps_t     cpu_t_start, cpu_t_strobe, cpu_t_bdry, cpu_t_strobe_end, cpu_t_done;
    ps_t     m_answer_setup;                /* BD stable this long before BDRY~ fell */
    ps_t     m_loki_release;                /* strobe high -> LOKI's BDRY~ pull gone */
    int      loki_bdry_falls, loki_binput_falls;

    /* measurements of the last DMA cycle */
    ps_t     t_grant, t_bapr_fall, t_bapr_rise, t_bdap_fall, t_bdap_rise, t_bdry_fall, t_capture;
    ps_t     m_addr_setup, m_addr_hold, m_data_setup, m_dir_setup;
    ps_t     m_alloc_to_bdry, m_grant_to_bdry, m_grant_to_bdap, t_dma_bdry;
    int      outgrant_falls;                /* in the current round */
    bool     we_drove_bapr;                 /* in the current round */
    bool     grant_lost;                    /* a foreign grant never got through */

    /* The IDENT chain enable and the BAPR~ edge (ND-06.016.01 p IV-2-9/10:
     * a card's interrupt status is frozen at BAPR~; the 3207 clocks its
     * 74LS273 on the BAPR~ falling edge). */
    ps_t     d_ident_gap;                   /* > 0: BAPR~ high -> BINIDENT~ low takes this long  *
                                             * (a slow bus), instead of d_cpu_ident from BAPR~ */
    ps_t     t_bapr_edge;                   /* last BAPR~ falling edge, as LOKI's pad saw it  */
    bool     chain_checks;                  /* check the chain against the BAPR~ edges        */
    struct { ps_t t; int v; } chain_req[8]; /* what C asked ndb_ichain for, and when (ring)   */
    unsigned chain_req_n;
    int      chain_req_last;                /* the last thing asked for, 1 = blocked          */
    int      ident_expect;                  /* this IDENT's BAPR~ edge: 1 = the block was     *
                                             * asked for before it, 0 = not, -1 = too close   */
    bool     ident_expect_set;

    int      violations;
    char     first_violation[200];
} world;

static world   W;
static pio_sim S;

static void violation(const char *what)
{
    if (W.violations == 0)
        snprintf(W.first_violation, sizeof W.first_violation, "%s at %.1f ns", what, (double)W.now / 1000.0);
    W.violations++;
}

/* ---- what C asked the IDENT chain for ----------------------------------- */
static void chain_note(int v)
{
    W.chain_req[W.chain_req_n % 8u].t = W.now;
    W.chain_req[W.chain_req_n % 8u].v = v;
    W.chain_req_n++;
    W.chain_req_last = v;
}

/* What the chain should be after the BAPR~ edge at `edge`: the last request
 * C made before it (1 = blocked), or -1 if C changed its request so close to
 * the edge that either answer is right (the PIO picks a request up within 4
 * cycles and sees the pin 2-3 cycles late). */
#define CHAIN_EDGE_BEFORE  NS(50)
#define CHAIN_EDGE_AFTER   NS(30)
static int chain_asked_at(ps_t edge)
{
    int before = 0;
    ps_t t_before = -NS(1000000000);
    bool close_change = false;
    unsigned k, n = W.chain_req_n < 8u ? W.chain_req_n : 8u;

    for (k = 0u; k < n; k++)
    {
        const unsigned i = (W.chain_req_n - 1u - k) % 8u;

        if (W.chain_req[i].t <= edge - CHAIN_EDGE_BEFORE)
        {
            if (W.chain_req[i].t > t_before)
            {
                t_before = W.chain_req[i].t;
                before = W.chain_req[i].v;
            }
        }
    }
    for (k = 0u; k < n; k++)
    {
        const unsigned i = (W.chain_req_n - 1u - k) % 8u;

        if (W.chain_req[i].t > edge - CHAIN_EDGE_BEFORE && W.chain_req[i].t <= edge + CHAIN_EDGE_AFTER &&
            W.chain_req[i].v != before)
            close_change = true;
    }
    return close_change ? -1 : before;
}

/* ---- events ----------------------------------------------------------- */
enum {
    EV_PIN, EV_DBUS, EV_U789, EV_BD_OURS, EV_LINE, EV_PULL, EV_INPAD, EV_CAPTURE, EV_LATCHCLK,
    EV_IN_EN, EV_U14, EV_OUTGRANT, EV_U14I, EV_OUTIDENT, EV_MEM_BD, EV_BCU_START, EV_BCU_GRANT,
    EV_BCU_TIMEOUT, EV_BCU_RELEASE, EV_FOREIGN_BDRY, EV_CPU_BEGIN, EV_CPU_END, EV_CPU_IO,
    EV_CPU_TIMEOUT, EV_OTHER, EV_CHAIN_CHECK
};

typedef struct { ps_t t; unsigned seq; int kind; int a; uint32_t b; } event;

#define MAX_EVENTS 512
static event    g_ev[MAX_EVENTS];
static int      g_ev_n   = 0;
static unsigned g_ev_seq = 0u;

static void at(ps_t t, int kind, int a, uint32_t b)
{
    if (g_ev_n >= MAX_EVENTS)
    {
        violation("event queue overflow");
        return;
    }
    g_ev[g_ev_n].t = t;
    g_ev[g_ev_n].seq = g_ev_seq++;
    g_ev[g_ev_n].kind = kind;
    g_ev[g_ev_n].a = a;
    g_ev[g_ev_n].b = b;
    g_ev_n++;
}

#define PULL_ARG(line, src)   ((line) | ((src) << 8))

static void set_line(int id, int level);

/* BD as the bus sees it: our drivers, memory (or another card), the CPU, or
 * nobody (all high). */
static void resolve_bd(void)
{
    uint32_t v = 0xFFFFFFu;

    if ((int)W.bd_ours + (int)W.mem_drives + (int)W.cpu_drives > 1)
        violation(W.bd_ours ? "BD driven by LOKI and by somebody else at the same time"
                            : "BD driven by the CPU and by another card at the same time");
    if (W.bd_ours)
        v = ((uint32_t)W.u789[2] << 16) | ((uint32_t)W.u789[1] << 8) | W.u789[0];
    else if (W.mem_drives)
        v = W.mem_bd;
    else if (W.cpu_drives)
        v = W.cpu_bd;

    if (v != W.bd)
    {
        if (W.now < W.addr_hold_until)
            violation("address changed on BD less than 50 ns after BAPR fell");
        if (W.data_hold)
            violation("write data changed on BD before memory answered with BDRY");
        if (W.now - W.latch_clk_rise_t < REQ_LATCH_HOLD)
            violation("BD changed inside the hold time of the input latches");
        if (W.cpu_wait && W.cpu_got_bdry && W.cpu_kind != CPU_IOX_WRITE && W.cpu_kind != CPU_MEM_WRITE &&
            W.now - W.cpu_t_bdry <= W.d_cpu_take)
            violation("BD changed between BDRY and the moment the CPU took it");
        if (W.m_addr_hold < 0 && W.t_bapr_fall >= 0)
            W.m_addr_hold = W.now - W.t_bapr_fall;
        W.bd = v;
        W.bd_t = W.now;
    }
}

static void update_outgrant(void)
{
    const int want = W.u14_on ? W.line[L_INGRANT].v : 1;      /* off: pulled high */

    at(W.now + W.d_u14_pd, EV_OUTGRANT, 0, (uint32_t)want);
}

static void update_outident(void)
{
    const int want = W.u14i_on ? W.line[L_INIDENT].v : 1;

    at(W.now + W.d_u14_pd, EV_OUTIDENT, 0, (uint32_t)want);
}

/* Somebody starts or stops pulling a wired-OR line. */
static void pull(int id, int src, bool on)
{
    int k, low = 0;

    if (src == SRC_LOKI && on && !W.pulls[id][src])
    {
        const bool granted = W.line[L_INGRANT].v == 0 || W.we_drove_bapr;

        switch (id)
        {
        case L_BDRY:
            W.loki_bdry_falls++;
            if (W.line[L_BIOXE].v != 0 && W.line[L_INIDENT].v != 0 &&
                !(W.cpu_kind != CPU_NONE && W.cpu_kind >= CPU_MEM_READ && W.line[L_BDAP].v == 0))
                violation("LOKI pulled BDRY with neither BIOXE, BINIDENT nor a memory cycle's BDAP low");
            if (W.line[L_INIDENT].v == 0 && W.outident.v == 0)
                violation("LOKI answered an IDENT search it had passed on");
            break;
        case L_BINPUT:
            W.loki_binput_falls++;
            if (W.line[L_BIOXE].v != 0 && !granted)
                violation("LOKI pulled BINPUT outside an IOX cycle and without a grant");
            break;
        case L_BAPR:
        case L_BDAP:
            if (!granted)
                violation("LOKI pulled BAPR or BDAP without a grant");
            break;
        default:
            break;
        }
    }
    if (src == SRC_LOKI && !on && W.pulls[id][src] && id == L_BDRY)
    {
        if (W.cpu_kind != CPU_NONE && W.cpu_wait && !W.cpu_timed_out)
            violation("LOKI let go of BDRY before the CPU's strobe went high");
        if (W.cpu_t_strobe_end >= 0)
            W.m_loki_release = W.now - W.cpu_t_strobe_end;
    }

    W.pulls[id][src] = on;
    for (k = 0; k < SRC_COUNT; k++)
        if (W.pulls[id][k])
            low = 1;
    set_line(id, low ? 0 : 1);
}

/* ---- the bus control unit --------------------------------------------- */
static void bcu_begin_round(bool foreign)
{
    W.bcu_round = true;
    W.bcu_round_id++;
    W.bcu_round_t = W.now;
    W.foreign_round = foreign;
    W.foreign_served = false;
    W.outgrant_falls = 0;
    W.we_drove_bapr = false;
    W.blocked_at_bmem = !W.u14_on;
    set_line(L_BMEM, 0);
    at(W.now + W.d_bcu_grant, EV_BCU_GRANT, W.bcu_round_id, 0u);
    if (W.bcu_timeout_on)
        at(W.now + BUS_TIMEOUT, EV_BCU_TIMEOUT, W.bcu_round_id, 0u);
}

/* ---- memory ------------------------------------------------------------ */
/* An addressed memory for tests that move real data by DMA (test_pio_devices.c).
 * NULL = the single-word model above (W.mem_word / W.mem_data), as before. */
#define TEST_RAM_WORDS 65536u
static uint16_t *g_ram = NULL;
/* Words moved at or above this address, counted apart (which controller's). */
static uint32_t  g_ram_mark = 0xFFFFFFFFu;
static unsigned  g_ram_above;

/* A memory cycle of the CPU model below: the memory there is LOKI, or another
 * card played by the CPU model itself. */
static bool cpu_mem(void)
{
    return W.cpu_kind == CPU_MEM_READ || W.cpu_kind == CPU_MEM_WRITE;
}

static void mem_on_bapr_fall(void)
{
    if (cpu_mem())
        return;
    if (W.line[L_BMEM].v != 0)
        return;                             /* not a memory cycle: an IOX or IDENT address */
    W.m_addr_setup = W.now - W.bd_t;
    W.m_dir_setup  = W.now - W.line[L_BINPUT].t;
    if (W.m_addr_setup < REQ_ADDR_SETUP)
        violation("address on BD less than 40 ns before BAPR fell");
    if (W.m_dir_setup < REQ_DIR_SETUP)
        violation("BINPUT changed less than 20 ns before BAPR fell");
    W.mem_addr  = (~W.bd) & 0xFFFFFFu;
    W.mem_write = (W.line[L_BINPUT].v == 0);
    W.addr_hold_until = W.now + REQ_ADDR_HOLD;
    W.t_bapr_fall = W.now;
    W.we_drove_bapr = true;
}

static void mem_on_bdap_fall(void)
{
    if (W.cpu_kind != CPU_NONE)
        return;
    W.t_bdap_fall = W.now;
    if (W.line[L_BAPR].v == 0)
        violation("BDAP fell while BAPR was still low");
    if (W.mem_dead)
        return;
    W.mem_cycles++;
    if (W.mem_addr >= g_ram_mark)
        g_ram_above++;
    if (W.mem_write)
    {
        W.m_data_setup = W.now - W.bd_t;
        if (W.m_data_setup < REQ_DATA_SETUP)
            violation("write data on BD less than 40 ns before BDAP fell");
        if (!W.bd_ours)
            violation("BDAP fell for a write with nothing driven on BD");
        W.mem_data  = (uint16_t)((~W.bd) & 0xFFFFu);
        if (g_ram != NULL)
            g_ram[W.mem_addr % TEST_RAM_WORDS] = W.mem_data;
        W.data_hold = true;
    }
    else
    {
        const uint16_t word = (g_ram != NULL) ? g_ram[W.mem_addr % TEST_RAM_WORDS] : W.mem_word;
        at(W.now + W.d_mem_en, EV_MEM_BD, 1, ((~(uint32_t)word) & 0xFFFFu) | 0xFF0000u);
    }
    at(W.now + W.d_mem_rdy, EV_PULL, PULL_ARG(L_BDRY, SRC_MEM), 1u);
}

static void mem_on_bdap_rise(void)
{
    if (W.cpu_kind != CPU_NONE)
        return;
    if (W.mem_dead)
        return;
    at(W.now + W.d_mem_relrdy, EV_PULL, PULL_ARG(L_BDRY, SRC_MEM), 0u);
    at(W.now + W.d_mem_relbd,  EV_MEM_BD, 0, 0xFFFFFFu);
}

/* ---- the CPU: one IOX or IDENT cycle ------------------------------------ *
 * IOX  : address + BAPR~, then the A register on BD, then BIOXE~.
 *        write: the card answers BDRY~; BIOXE~ high; the card lets go.
 *        read : the card pulls BINPUT~; the CPU lets go of BD and answers
 *               BINACK~; the card drives BD, then BDRY~; the CPU takes BD;
 *               BIOXE~ high, then BINACK~ high; the card lets go.
 * IDENT: level code + BAPR~; BD let go; BINIDENT~ down the chain; the card
 *        that is flagged drives its code, then BDRY~; BINIDENT~ high.
 * Memory (CPU, or a DMA card: mem_master), as recorded on the ND-120:
 *        BMEM~, address and direction (BINPUT~ low = write), BAPR~; then BDAP~
 *        150 ns after BAPR~ (a DMA card: 76 ns). write: the word on BD before
 *        BDAP~. read: BD let go before BDAP~. A DMA card lets go of BINPUT~
 *        with BAPR~, a CPU holds it. The card answers BDRY~; BDAP~ high.
 * The bus timer runs from BAPR~: 8 us without BDRY~ and the CPU ends the
 * cycle itself, with BERROR~ and BDRY~ for 50 ns. */
enum { CS_BEGIN, CS_BAPR, CS_AFTER_ADDR, CS_BAPR_END, CS_STROBE, CS_BD_OFF, CS_BINACK,
       CS_TAKE, CS_END, CS_TAIL };

static void cpu_strobe(int level)
{
    if (cpu_mem())
        pull(L_BDAP, SRC_CPU, level == 0);
    else
        set_line((W.cpu_kind == CPU_IDENT) ? L_INIDENT : L_BIOXE, level);
    if (W.iox_bdap && (W.cpu_kind == CPU_IOX_READ || W.cpu_kind == CPU_IOX_WRITE))
        pull(L_BDAP, SRC_CPU, level == 0);
}

static void cpu_step(int step, uint32_t id)
{
    if (step != CS_BEGIN && id != (uint32_t)W.cpu_id)
        return;

    switch (step)
    {
    case CS_BEGIN:
        if (W.bcu_round || W.bus_tail || W.cpu_cycle || W.cpu_kind != CPU_NONE)
        {
            at(W.now + NS(50), EV_CPU_IO, CS_BEGIN, 0u);    /* the bus is taken: later */
            break;
        }
        W.cpu_kind = W.cpu_req_kind;
        W.cpu_id++;
        W.cpu_wait = W.cpu_binput_seen = W.cpu_got_bdry = W.cpu_ending = false;
        W.cpu_t_strobe = W.cpu_t_bdry = W.cpu_t_strobe_end = -1;
        W.m_answer_setup = W.m_loki_release = -1;
        W.cpu_drives = true;
        W.cpu_bd = (~W.cpu_addr) & 0xFFFFFFu;
        resolve_bd();
        if (cpu_mem())
        {
            set_line(L_BMEM, 0);
            if (W.cpu_kind == CPU_MEM_WRITE)
                pull(L_BINPUT, SRC_CPU, true);
        }
        at(W.now + W.d_cpu_asetup, EV_CPU_IO, CS_BAPR, (uint32_t)W.cpu_id);
        break;

    case CS_BAPR:
        W.cpu_t_start = W.now;
        pull(L_BAPR, SRC_CPU, true);
        at(W.now + W.d_cpu_ahold,  EV_CPU_IO, CS_AFTER_ADDR, id);
        at(W.now + W.d_cpu_apulse, EV_CPU_IO, CS_BAPR_END, id);
        at(W.now + BUS_TIMEOUT,    EV_CPU_TIMEOUT, 0, id);
        break;

    case CS_AFTER_ADDR:
        if (W.cpu_kind == CPU_IDENT || W.cpu_kind == CPU_MEM_READ)
            W.cpu_drives = false;
        else
            W.cpu_bd = ((~(uint32_t)W.cpu_wdata) & 0xFFFFu) | 0xFF0000u;    /* the A register */
        resolve_bd();
        break;

    case CS_BAPR_END:
        pull(L_BAPR, SRC_CPU, false);
        if (cpu_mem())
        {
            const ps_t due = W.cpu_t_start + (W.mem_master ? NS(76) : NS(150));

            if (W.mem_master)
                pull(L_BINPUT, SRC_CPU, false);
            at(due > W.now + NS(10) ? due : W.now + NS(10), EV_CPU_IO, CS_STROBE, id);
            break;
        }
        if (W.cpu_kind == CPU_IDENT && W.d_ident_gap > 0)
            at(W.now + W.d_ident_gap, EV_CPU_IO, CS_STROBE, id);        /* a slow bus */
        else if (W.cpu_kind == CPU_IDENT)
            at(W.cpu_t_start + W.d_cpu_ident, EV_CPU_IO, CS_STROBE, id);
        else
            at(W.now + W.d_cpu_ioxe, EV_CPU_IO, CS_STROBE, id);
        break;

    case CS_STROBE:
        W.cpu_wait = true;
        W.cpu_t_strobe = W.now;
        cpu_strobe(0);
        if (cpu_mem() && W.bmem_short)
            at(W.now + NS(20), EV_LINE, L_BMEM, 1u);
        if (W.cpu_kind == CPU_MEM_READ && W.cpu_other_answers)
            at(W.now + W.d_other - NS(60), EV_MEM_BD, 1, 0xFF0000u | (~(uint32_t)W.other_code & 0xFFFFu));
        if (W.cpu_kind != CPU_IDENT && W.cpu_other_answers)
            at(W.now + W.d_other, EV_PULL, PULL_ARG(L_BDRY, SRC_MEM), 1u);
        break;

    case CS_BD_OFF:
        W.cpu_drives = false;
        resolve_bd();
        break;

    case CS_BINACK:
        set_line(L_BINACK, 0);
        break;

    case CS_TAKE:
        if (W.cpu_kind != CPU_IOX_WRITE && W.cpu_kind != CPU_MEM_WRITE)
        {
            W.cpu_got_high = (uint8_t)((~W.bd >> 16) & 0xFFu);
            W.cpu_got = (uint16_t)((~W.bd) & 0xFFFFu);
            if (!W.bd_ours && !W.mem_drives)
                violation("the CPU took BD with no card driving it");
            if (W.m_answer_setup < REQ_ANSWER_SETUP)
                violation("answer on BD less than 40 ns before BDRY fell");
        }
        break;

    case CS_END:
        W.cpu_wait = false;
        W.cpu_t_strobe_end = W.now;
        cpu_strobe(1);
        if (cpu_mem())
        {
            pull(L_BINPUT, SRC_CPU, false);
            if (W.line[L_BMEM].v == 0)
                set_line(L_BMEM, 1);
            if (W.cpu_other_answers)
                at(W.now + NS(40), EV_MEM_BD, 0, 0xFFFFFFu);
        }
        if (W.cpu_kind == CPU_IDENT)
        {
            W.cpu_ending = true;
        }
        else
        {
            if (W.cpu_other_answers)
                at(W.now + NS(30), EV_PULL, PULL_ARG(L_BDRY, SRC_MEM), 0u);
            at(W.now + W.d_cpu_tail, EV_CPU_IO, CS_TAIL, id);
        }
        break;

    case CS_TAIL:
        set_line(L_BINACK, 1);
        W.cpu_drives = false;
        resolve_bd();
        W.cpu_ending = true;
        break;

    default:
        break;
    }
}

static void cpu_on_line(int id, int level)
{
    if (W.cpu_kind == CPU_NONE || !W.cpu_wait || W.cpu_timed_out)
        return;
    if (id == L_BINPUT && level == 0 && W.cpu_kind == CPU_IOX_READ && !W.cpu_binput_seen)
    {
        W.cpu_binput_seen = true;
        at(W.now + W.d_cpu_bdoff,  EV_CPU_IO, CS_BD_OFF, (uint32_t)W.cpu_id);
        if (!W.cpu_no_binack)
            at(W.now + W.d_cpu_binack, EV_CPU_IO, CS_BINACK, (uint32_t)W.cpu_id);
    }
    if (id == L_BDRY && level == 0 && !W.cpu_got_bdry)
    {
        W.cpu_got_bdry = true;
        W.cpu_t_bdry = W.now;
        if (cpu_mem() && !W.bmem_short)
            set_line(L_BMEM, 1);
        W.m_answer_setup = W.now - W.bd_t;
        at(W.now + W.d_cpu_take, EV_CPU_IO, CS_TAKE, (uint32_t)W.cpu_id);
        at(W.now + W.d_cpu_end,  EV_CPU_IO, CS_END,  (uint32_t)W.cpu_id);
    }
}

/* The cycle is over when the CPU has let go and so has everybody else. */
static void cpu_check_done(void)
{
    if (W.cpu_kind != CPU_NONE && W.cpu_ending &&
        W.line[L_BDRY].v == 1 && W.line[L_BINPUT].v == 1 &&
        !W.bd_ours && !W.mem_drives && !W.cpu_drives)
    {
        W.cpu_kind = CPU_NONE;
        W.cpu_ending = false;
        W.cpu_done = true;
        W.cpu_t_done = W.now;
    }
}

/* ---- a bus line changes ------------------------------------------------ */
static void set_line(int id, int level)
{
    if (W.line[id].v == level)
        return;
    W.line[id].v = level;
    W.line[id].t = W.now;
    if (k_line_gpio[id] >= 0)
        at(W.now + W.d_rx[id], EV_INPAD, id, (uint32_t)!level);

    switch (id)
    {
    case L_BAPR:
        if (level == 0) mem_on_bapr_fall();
        else            W.t_bapr_rise = W.now;
        break;
    case L_BDAP:
        if (level == 0)
        {
            mem_on_bdap_fall();
        }
        else
        {
            W.t_bdap_rise = W.now;
            mem_on_bdap_rise();
        }
        break;
    case L_BREQ:
        if (level == 0 && !W.cpu_busy && !W.bcu_round && !W.bcu_start_pending)
        {
            W.bcu_start_pending = true;
            at(W.now + W.d_bcu_start, EV_BCU_START, 0, 0u);
        }
        break;
    case L_BDRY:
        if (level == 0)
        {
            W.t_bdry_fall = W.now;
            W.data_hold = false;
            if (W.bcu_round)
            {
                if (W.we_drove_bapr)
                {
                    W.t_dma_bdry      = W.now;
                    W.m_alloc_to_bdry = W.now - W.bcu_round_t;
                    W.m_grant_to_bdry = W.now - W.t_grant;
                    W.m_grant_to_bdap = W.t_bdap_fall - W.t_grant;
                }
                at(W.now + W.d_bcu_rel, EV_BCU_RELEASE, W.bcu_round_id, 0u);
                /* The leading edge of BDRY~ ends the grant; the TRAILING edge
                 * ends the bus cycle. ND-06.016.01 p140: "The NORD-100 bus is
                 * released and next bus cycle may be initiated as BDRY0 goes
                 * off (trailing edge of BDRY0)"; p141: "The leading edge of
                 * BDRY0 terminates the grant mechanism while the trailing edge
                 * of BDRY0 terminates the bus cycle." Until then the master
                 * may still hold BDAP~ and a memory may still drive read data
                 * on BD (Fig. V.4.1: BDAP~ high -> BDRY~ high, data off BD). */
                W.bus_tail = true;
            }
        }
        else
        {
            W.bus_tail = false;             /* trailing edge: the bus is free */
        }
        break;
    case L_INGRANT:
        if (level == 0)
            W.t_grant = W.now;
        update_outgrant();
        break;
    case L_INIDENT:
        if (level == 0)
            W.outident_falls = 0;
        update_outident();
        break;
    default:
        break;
    }
    cpu_on_line(id, level);
}

/* ---- one event --------------------------------------------------------- */
static void dispatch(const event *e)
{
    int k;

    switch (e->kind)
    {
    case EV_PIN:
    {
        const int gpio = e->a;
        const int old  = W.pin[gpio];
        const int lvl  = (int)e->b;

        W.pin[gpio] = lvl;
        if (old == lvl)
            break;

        for (k = 0; k < 3; k++)
        {
            if (gpio == (int)NDB_PIN_LE_OUT_0 + k && lvl == 1)
            {
                if (!W.dbus_dir)
                    violation("LE_OUT rose while the PIO was not driving DBUS");
                if (W.now - W.dbus_t < REQ_LATCH_SETUP)
                    violation("DBUS changed less than 2 ns before LE_OUT rose");
                W.le_rise_t[k] = W.now;
                at(W.now + W.d_cq[k] + W.d_bd_pd, EV_U789, k, W.dbus_out);
            }
            if (gpio == (int)NDB_PIN_OE_IN_0 + k)
                at(W.now + (lvl ? W.d_in_dis[k] : W.d_in_en[k]), EV_IN_EN, k, (uint32_t)!lvl);
        }
        if (gpio == (int)NDB_PIN_LE_INT && lvl == 1)
        {
            const uint8_t rising = (uint8_t)(W.dbus_out & ~W.u16 & NDB_INTLATCH_BINT_MASK);

            if (!W.dbus_dir)
                violation("LE_INT rose while the PIO was not driving DBUS");
            if (W.now - W.dbus_t < REQ_LATCH_SETUP)
                violation("DBUS changed less than 2 ns before LE_INT rose");
            /* Block first, line after - but the block is taken at the next
             * BAPR~ edge (the one of any search this line can cause), so what
             * must come first is C's wish for it, not the pin. */
            if (rising != 0u && W.chain_req_last != 1)
                violation("an interrupt line went low before the IDENT chain block was asked for");
            W.le_int_rise_t = W.now;
            W.u16 = W.dbus_out;
            W.u16_writes++;
            at(W.now + W.d_u16, EV_CAPTURE, 0, (uint32_t)((W.dbus_out & NDB_INTLATCH_CAPTURE) ? 1 : 0));
        }
        if (gpio == (int)NDB_PIN_BD_OE_BUS)
            at(W.now + (lvl ? W.d_bd_dis : W.d_bd_en), EV_BD_OURS, 0, (uint32_t)!lvl);
        if (gpio == (int)NDB_PIN_BAPR_OUT)
            at(W.now + (lvl ? W.d_off[L_BAPR] : W.d_on[L_BAPR]), EV_PULL, PULL_ARG(L_BAPR, SRC_LOKI), (uint32_t)!lvl);
        if (gpio == (int)NDB_PIN_BDAP_OUT)
            at(W.now + (lvl ? W.d_off[L_BDAP] : W.d_on[L_BDAP]), EV_PULL, PULL_ARG(L_BDAP, SRC_LOKI), (uint32_t)!lvl);
        if (gpio == (int)NDB_PIN_BINPUT_OUT)
            at(W.now + (lvl ? W.d_off[L_BINPUT] : W.d_on[L_BINPUT]), EV_PULL, PULL_ARG(L_BINPUT, SRC_LOKI), (uint32_t)!lvl);
        if (gpio == (int)NDB_PIN_BDRY_OUT)
            at(W.now + (lvl ? W.d_off[L_BDRY] : W.d_on[L_BDRY]), EV_PULL, PULL_ARG(L_BDRY, SRC_LOKI), (uint32_t)!lvl);
        if (gpio == (int)NDB_PIN_BREQ_OUT)
            at(W.now + (lvl ? W.d_off[L_BREQ] : W.d_on[L_BREQ]), EV_LINE, L_BREQ, (uint32_t)lvl);
        if (gpio == (int)NDB_PIN_OE_DAISY_GRANT)
            at(W.now + (lvl ? W.d_u14_dis : W.d_u14_en), EV_U14, 0, (uint32_t)!lvl);
        if (gpio == (int)NDB_PIN_OE_DAISY_IDENT)
        {
            /* The chain enable may change only just after a BAPR~ falling
             * edge (it is frozen there, as the 3207's 74LS273), never while
             * a search is on BINIDENT~ - except the late re-open of a search
             * that stopped at us and is not ours (opening late is safe). */
            if (W.chain_checks)
            {
                const bool near_edge = W.now - W.t_bapr_edge <= NS(80);

                if (lvl == 1 && W.line[L_INIDENT].v == 0)
                    violation("the IDENT chain was blocked while BINIDENT was low");
                else if (lvl == 1 && !near_edge)
                    violation("the IDENT chain was blocked away from a BAPR falling edge");
                else if (lvl == 0 && W.line[L_INIDENT].v != 0 && !near_edge)
                    violation("the IDENT chain was opened away from a BAPR falling edge and outside a search");
            }
            at(W.now + (lvl ? W.d_u14_dis : W.d_u14_en), EV_U14I, 0, (uint32_t)!lvl);
        }
        break;
    }

    case EV_DBUS:
    {
        const uint8_t value = (uint8_t)(e->b & 0xFFu);
        const bool    dir   = ((e->b >> 8) & 1u) != 0u;

        if (dir != W.dbus_dir || (dir && value != W.dbus_out))
        {
            for (k = 0; k < 3; k++)
                if (W.now - W.le_rise_t[k] < REQ_LATCH_HOLD)
                    violation("DBUS changed less than 2 ns after LE_OUT rose");
            if (W.now - W.le_int_rise_t < REQ_LATCH_HOLD)
                violation("DBUS changed less than 2 ns after LE_INT rose");
            W.dbus_t = W.now;
        }
        W.dbus_out = value;
        W.dbus_dir = dir;
        if (dir && (W.in_en[0] || W.in_en[1] || W.in_en[2]))
            violation("DBUS driven by the PIO and by an input latch");
        break;
    }

    case EV_U789:
        W.u789[e->a] = (uint8_t)e->b;
        resolve_bd();
        break;

    case EV_BD_OURS:
        W.bd_ours = (e->b != 0u);
        if (W.bd_ours)
        {
            const bool granted  = W.line[L_INGRANT].v == 0 || W.we_drove_bapr;
            const bool iox_read = W.line[L_BIOXE].v == 0 && W.line[L_BINACK].v == 0;
            const bool ident    = W.line[L_INIDENT].v == 0 && !W.u14i_on;

            const bool mem_read = W.cpu_kind == CPU_MEM_READ && W.line[L_BDAP].v == 0 &&
                                  !W.cpu_other_answers;

            if (!granted && !iox_read && !ident && !mem_read)
                violation("BD drivers on without a grant, a BINACK or a search stopped at us");
        }
        resolve_bd();
        break;

    case EV_LINE:
        set_line(e->a, (int)e->b);
        break;

    case EV_PULL:
        pull(e->a & 0xFF, (e->a >> 8) & 0xFF, e->b != 0u);
        break;

    case EV_INPAD:
        W.in_pad[e->a].v = (int)e->b;
        W.in_pad[e->a].t = W.now;
        if (e->a == L_BMCL && e->b == 1u)
            W.mcl_edge = true;
        if (e->a == L_BIOXE && e->b == 1u)
            W.strobe_edge |= NDB_EDGE_BIOXE;
        if (e->a == L_INIDENT && e->b == 1u)
            W.strobe_edge |= NDB_EDGE_INIDENT;
        if (e->a == L_BDAP && e->b == 1u)
            W.strobe_edge |= NDB_EDGE_BDAP;
        if (e->a == L_BAPR)
            at(W.now + W.d_xor, EV_LATCHCLK, 0, (uint32_t)(W.in_pad[L_BAPR].v ^ W.capture.v));
        if (e->a == L_BAPR && e->b == 1u)
        {
            W.t_bapr_edge = W.now;
            if (W.chain_checks)
                at(W.now + NS(90), EV_CHAIN_CHECK, 0, (uint32_t)W.now);
        }
        break;

    case EV_CHAIN_CHECK:
    {
        /* 90 ns after a BAPR~ edge: the chain is what C asked for before it.
         * (Event times are relative: the edge is now - 90 ns.) */
        const ps_t edge = W.now - NS(90);
        const int  want = chain_asked_at(edge);

        if (W.cpu_kind == CPU_IDENT && !W.ident_expect_set)
        {
            W.ident_expect = want;
            W.ident_expect_set = true;
        }
        if (want >= 0 && W.pin[NDB_PIN_OE_DAISY_IDENT] != want)
            violation(want ? "a chain block asked for before a BAPR edge was not in place after it"
                           : "the chain was blocked at a BAPR edge although C had not asked for it");
        break;
    }

    case EV_CAPTURE:
        if (W.capture.v != (int)e->b)
        {
            W.capture.v = (int)e->b;
            W.capture.t = W.now;
            at(W.now + W.d_xor, EV_LATCHCLK, 0, (uint32_t)(W.in_pad[L_BAPR].v ^ W.capture.v));
        }
        break;

    case EV_LATCHCLK:
        if (W.latch_clk.v == 0 && e->b == 1u)
        {
            if (W.now - W.bd_t < REQ_LATCH_SETUP)
                violation("BD changed less than 2 ns before the input latches were clocked");
            W.u123[0] = (uint8_t)(W.bd & 0xFFu);
            W.u123[1] = (uint8_t)((W.bd >> 8) & 0xFFu);
            W.u123[2] = (uint8_t)((W.bd >> 16) & 0xFFu);
            W.latch_clk_rise_t = W.now;
            if (W.capture.v)
            {
                W.capture_clocks++;
                W.t_capture = W.now;
            }
        }
        W.latch_clk.v = (int)e->b;
        break;

    case EV_IN_EN:
        W.in_en[e->a] = (e->b != 0u);
        if (W.in_en[e->a] && W.dbus_dir)
            violation("DBUS driven by an input latch and by the PIO");
        if ((int)W.in_en[0] + (int)W.in_en[1] + (int)W.in_en[2] > 1)
            violation("two input latches on DBUS at once");
        break;

    case EV_U14:
        W.u14_on = (e->b != 0u);
        update_outgrant();
        break;

    case EV_OUTGRANT:
        if (W.outgrant.v != (int)e->b)
        {
            W.outgrant.v = (int)e->b;
            W.outgrant.t = W.now;
            if (e->b == 1u && W.line[L_INGRANT].v == 0)
                violation("OUTGRANT cut short: the chain was blocked while a grant was passing");
            if (e->b == 0u)
            {
                W.outgrant_falls++;
                /* the card behind us runs its cycle and memory answers it */
                if (W.foreign_round && !W.foreign_served)
                {
                    W.foreign_served = true;
                    at(W.now + NS(400), EV_FOREIGN_BDRY, W.bcu_round_id, 0u);
                }
            }
        }
        break;

    case EV_U14I:
        W.u14i_on = (e->b != 0u);
        update_outident();
        break;

    case EV_OUTIDENT:
        if (W.outident.v != (int)e->b)
        {
            W.outident.v = (int)e->b;
            W.outident.t = W.now;
            if (e->b == 1u && W.line[L_INIDENT].v == 0)
                violation("OUTIDENT cut short: the chain was blocked while a search was passing");
            if (e->b == 0u)
            {
                W.outident_falls++;
                if (W.pulls[L_BDRY][SRC_LOKI])
                    violation("LOKI passed on an IDENT search it was answering");
                /* the card behind us is flagged for this search: it answers */
                at(W.now + NS(40),  EV_OTHER, 1, 0u);
                at(W.now + W.d_other_ident, EV_OTHER, 2, 0u);
            }
            else
            {
                at(W.now + NS(30), EV_OTHER, 0, 0u);
            }
        }
        break;

    case EV_OTHER:                      /* the card behind us: 1 = code on BD, 2 = BDRY~, 0 = let go */
        if (e->a == 0)
        {
            if (W.outident.v != 0)
            {
                pull(L_BDRY, SRC_MEM, false);
                W.mem_drives = false;
                resolve_bd();
            }
        }
        else if (W.outident.v == 0 && W.cpu_kind == CPU_IDENT && W.cpu_other_answers)
        {
            if (e->a == 1)
            {
                W.mem_drives = true;
                W.mem_bd = ((~(uint32_t)W.other_code) & 0xFFFFu) | 0xFF0000u;
                resolve_bd();
            }
            else
            {
                pull(L_BDRY, SRC_MEM, true);
            }
        }
        break;

    case EV_FOREIGN_BDRY:
        if (e->a == W.bcu_round_id && W.bcu_round)
        {
            pull(L_BDRY, SRC_MEM, true);
            at(W.now + NS(100), EV_PULL, PULL_ARG(L_BDRY, SRC_MEM), 0u);
        }
        break;

    case EV_MEM_BD:
        W.mem_drives = (e->a != 0);
        W.mem_bd = e->b;
        resolve_bd();
        break;

    case EV_BCU_START:                  /* a = 1: a round for a card behind us */
        if (e->a == 0)
            W.bcu_start_pending = false;
        if (W.bcu_round || (e->a == 0 && W.line[L_BREQ].v != 0))
            break;
        if (W.cpu_kind != CPU_NONE || W.cpu_cycle || W.bus_tail)
        {
            /* the CPU has the bus for a cycle of its own, or the last round's
             * BDRY~ has not gone off yet: after that */
            if (e->a == 0)
                W.bcu_start_pending = true;
            at(W.now + NS(10), EV_BCU_START, e->a, 0u);
            break;
        }
        if (W.cpu_t_done >= 0 && W.now < W.cpu_t_done + W.d_bcu_gap)
        {
            if (e->a == 0)
                W.bcu_start_pending = true;
            at(W.cpu_t_done + W.d_bcu_gap, EV_BCU_START, e->a, 0u);
            break;
        }
        bcu_begin_round(e->a != 0);
        break;

    case EV_CPU_BEGIN:                  /* the CPU would start a memory cycle now */
        if (!W.cpu_busy)
            break;
        if (W.bcu_round || W.bus_tail || W.cpu_kind != CPU_NONE)
        {
            at(W.now + NS(100), EV_CPU_BEGIN, 0, 0u);
        }
        else if (W.line[L_BREQ].v == 0)
        {
            bcu_begin_round(false);     /* a DMA request is out: it gets the bus */
            at(W.now + NS(100), EV_CPU_BEGIN, 0, 0u);
        }
        else
        {
            W.cpu_cycle = true;         /* BMEM~ for the CPU's own cycle: no grant */
            set_line(L_BMEM, 0);
            at(W.now + NS(250), EV_CPU_END, 0, 0u);
        }
        break;

    case EV_CPU_END:
        W.cpu_cycle = false;
        set_line(L_BMEM, 1);
        at(W.now + NS(76), EV_CPU_BEGIN, 0, 0u);    /* shortest gap seen on an ND-120 */
        break;

    case EV_CPU_IO:
        cpu_step(e->a, e->b);
        break;

    case EV_CPU_TIMEOUT:
        /* the CPU's bus timer in an IOX or IDENT cycle: nobody answered */
        if (e->b == (uint32_t)W.cpu_id && W.cpu_kind != CPU_NONE && !W.cpu_got_bdry)
        {
            W.cpu_timed_out = true;
            set_line(L_BERROR, 0);
            at(W.now + NS(5),  EV_PULL, PULL_ARG(L_BDRY, SRC_CPU), 1u);
            at(W.now + NS(55), EV_PULL, PULL_ARG(L_BDRY, SRC_CPU), 0u);
            at(W.now + NS(55), EV_LINE, L_BERROR, 1u);
            at(W.now + NS(30), EV_CPU_IO, CS_END, e->b);
        }
        break;

    case EV_BCU_GRANT:
        if (e->a == W.bcu_round_id && W.bcu_round)
            set_line(L_INGRANT, 0);
        break;

    case EV_BCU_RELEASE:
        if (e->a == W.bcu_round_id && W.bcu_round)
        {
            if (W.foreign_round && !W.foreign_served && !W.we_drove_bapr)
                W.grant_lost = true;
            if (W.we_drove_bapr && W.outgrant_falls > 0)
                violation("a grant was taken AND passed on");
            /* ND's freeze rule in physical terms: take or pass must be
             * settled before BMEM~ falls. For us that is the chain block. */
            if (W.we_drove_bapr && !W.blocked_at_bmem)
                violation("took the grant of a round that began before the chain block was in place");
            if (W.outgrant_falls > 1)
                violation("OUTGRANT fell more than once in one round");
            if (W.we_drove_bapr) W.rounds_taken++;
            if (W.outgrant_falls > 0) W.rounds_passed++;
            W.bcu_round = false;
            set_line(L_BMEM, 1);
            set_line(L_INGRANT, 1);
            /* a request still out starts the next round */
            if (!W.cpu_busy && W.line[L_BREQ].v == 0 && !W.bcu_start_pending)
            {
                W.bcu_start_pending = true;
                at(W.now + W.d_bcu_start, EV_BCU_START, 0, 0u);
            }
        }
        break;

    case EV_BCU_TIMEOUT:
        /* the CPU's bus timer: nobody answered. BERROR~, then BDRY~, both
         * for 50 ns; the BDRY~ ends the round like any other. */
        if (e->a == W.bcu_round_id && W.bcu_round)
        {
            set_line(L_BERROR, 0);
            at(W.now + NS(5),  EV_PULL, PULL_ARG(L_BDRY, SRC_CPU), 1u);
            at(W.now + NS(55), EV_PULL, PULL_ARG(L_BDRY, SRC_CPU), 0u);
            at(W.now + NS(55), EV_LINE, L_BERROR, 1u);
        }
        break;

    default:
        break;
    }
    cpu_check_done();
}

static void run_events_until(ps_t t)
{
    for (;;)
    {
        int best = -1, i;

        for (i = 0; i < g_ev_n; i++)
            if (g_ev[i].t <= t &&
                (best < 0 || g_ev[i].t < g_ev[best].t ||
                 (g_ev[i].t == g_ev[best].t && g_ev[i].seq < g_ev[best].seq)))
                best = i;
        if (best < 0)
            break;
        {
            const event e = g_ev[best];

            g_ev[best] = g_ev[--g_ev_n];
            if (e.t > W.now)
                W.now = e.t;
            dispatch(&e);
        }
    }
    if (t > W.now)
        W.now = t;
}

/* ====================================================================== *
 *  the PIO: three blocks, eight state machines                            *
 * ====================================================================== *
 * This is what the firmware has to configure (sm_config_set_*), and does,
 * in src/hal/rp2350-card/nd_bus_pio_hw.c. */
enum { BLK_DATA = 0, BLK_GRANT = 1, BLK_CYCLE = 2 };

/* where each of the driver's state machines lives: block, index */
static const unsigned k_sm_block[NDB_SM_COUNT] = { BLK_DATA, BLK_DATA, BLK_GRANT, BLK_GRANT, BLK_CYCLE, BLK_CYCLE, BLK_CYCLE, BLK_GRANT };
static const unsigned k_sm_index[NDB_SM_COUNT] = { 0u,       1u,       1u,        0u,        0u,        1u,        2u,        2u };

#define PROGRAM(sm_ptr, prefix) do {                                          \
        (sm_ptr)->prog = prefix##_program_instructions;                       \
        (sm_ptr)->len  = (unsigned)(sizeof prefix##_program_instructions /    \
                                    sizeof prefix##_program_instructions[0]); \
        (sm_ptr)->wrap_target = prefix##_wrap_target;                         \
        (sm_ptr)->wrap = prefix##_wrap;                                       \
        (sm_ptr)->name = #prefix;                                             \
    } while (0)

static ps_t g_t0;                           /* phase of the system clock */
static int  g_prev_pin[PIO_SIM_NGPIO];
static uint32_t g_prev_dbus;

static const unsigned k_out_pins[] = {
    NDB_PIN_LE_OUT_0, NDB_PIN_LE_OUT_1, NDB_PIN_LE_OUT_2,
    NDB_PIN_OE_IN_0, NDB_PIN_OE_IN_1, NDB_PIN_OE_IN_2,
    NDB_PIN_LE_INT, NDB_PIN_BD_OE_BUS,
    NDB_PIN_BAPR_OUT, NDB_PIN_BDRY_OUT, NDB_PIN_BINPUT_OUT, NDB_PIN_BDAP_OUT,
    NDB_PIN_BREQ_OUT, NDB_PIN_OE_DAISY_GRANT, NDB_PIN_OE_DAISY_IDENT
};
#define N_OUT_PINS (sizeof k_out_pins / sizeof k_out_pins[0])

/* The levels every PIO-driven pin rests at. */
static void pins_idle(void)
{
    unsigned i;

    for (i = 0u; i < 8u; i++)
        pio_sim_preset_pin(&S, BLK_DATA, NDB_PIN_DBUS_BASE + i, false, false);
    for (i = 0u; i < 3u; i++)
    {
        pio_sim_preset_pin(&S, BLK_DATA, NDB_PIN_LE_OUT_0 + i, false, true);
        pio_sim_preset_pin(&S, BLK_DATA, NDB_PIN_OE_IN_0 + i, true, true);
    }
    pio_sim_preset_pin(&S, BLK_DATA, NDB_PIN_LE_INT, true, true);     /* rests HIGH: low pulse, rising edge loads */
    pio_sim_preset_pin(&S, BLK_GRANT, NDB_PIN_BREQ_OUT, true, true);
    pio_sim_preset_pin(&S, BLK_GRANT, NDB_PIN_OE_DAISY_GRANT, false, true);
    pio_sim_preset_pin(&S, BLK_CYCLE, NDB_PIN_BD_OE_BUS, true, true);
    for (i = 0u; i < 4u; i++)
        pio_sim_preset_pin(&S, BLK_CYCLE, NDB_PIN_BAPR_OUT + i, true, true);
}

static void pio_setup(unsigned sync_stages, unsigned irq_latency)
{
    pio_sim_sm *m;
    unsigned i;

    pio_sim_init(&S);
    S.sync_stages = sync_stages;
    S.irq_latency = irq_latency;
    S.blk[BLK_DATA].gpio_base  = 0u;
    S.blk[BLK_GRANT].gpio_base = 16u;
    S.blk[BLK_CYCLE].gpio_base = 16u;

    m = pio_sim_get_sm(&S, BLK_DATA, k_sm_index[NDB_SM_LOAD]);
    PROGRAM(m, ndb_load);
    m->sideset_bits = 3u;  m->sideset_base = NDB_PIN_LE_OUT_0;
    m->out_base = NDB_PIN_DBUS_BASE;  m->out_count = 8u;
    m->in_base  = NDB_PIN_DBUS_BASE;
    m->in_shift_right = true;

    m = pio_sim_get_sm(&S, BLK_DATA, k_sm_index[NDB_SM_DBUS]);
    PROGRAM(m, ndb_dbus);
    m->sideset_bits = 1u;  m->sideset_base = NDB_PIN_LE_INT;
    m->out_base = NDB_PIN_DBUS_BASE;  m->out_count = 8u;
    m->in_base  = NDB_PIN_DBUS_BASE;
    m->set_base = NDB_PIN_OE_IN_0;    m->set_count = 3u;
    m->status_irq = true;             m->status_n = 7u;
    m->autopush = true;               m->pull_thresh = 16u;
    m->in_shift_right = true;

    m = pio_sim_get_sm(&S, BLK_GRANT, k_sm_index[NDB_SM_GRANT]);
    PROGRAM(m, ndb_grant);
    m->set_base = NDB_PIN_BREQ_OUT;   m->set_count = 2u;
    m->in_base  = NDB_PIN_BMEM_IN;    m->in_count = 1u;
    m->jmp_pin  = NDB_PIN_INGRANT_IN;
    m->in_shift_right = true;

    m = pio_sim_get_sm(&S, BLK_GRANT, k_sm_index[NDB_SM_CGATE]);
    PROGRAM(m, ndb_cgate);
    m->in_base = NDB_PIN_BMEM_IN;
    m->in_shift_right = true;

    m = pio_sim_get_sm(&S, BLK_GRANT, k_sm_index[NDB_SM_ICHAIN]);
    PROGRAM(m, ndb_ichain);
    m->out_base = NDB_PIN_OE_DAISY_IDENT;  m->out_count = 1u;
    m->set_base = NDB_PIN_OE_DAISY_IDENT;  m->set_count = 1u;
    m->jmp_pin  = NDB_PIN_BAPR_IN;
    m->in_base  = NDB_PIN_BAPR_IN;    m->rx_put = true;
    m->in_shift_right = true;

    m = pio_sim_get_sm(&S, BLK_CYCLE, k_sm_index[NDB_SM_CYCLE]);
    PROGRAM(m, ndb_dma_cycle);
    m->sideset_bits = 2u;  m->sideset_opt = true;  m->sideset_base = NDB_PIN_BD_OE_BUS;
    m->out_base = NDB_PIN_BAPR_OUT;   m->out_count = 4u;
    m->in_base  = NDB_PIN_BDRY_IN;
    m->in_shift_right = true;

    m = pio_sim_get_sm(&S, BLK_CYCLE, k_sm_index[NDB_SM_BERR]);
    PROGRAM(m, ndb_berr);
    m->in_base = NDB_PIN_BERROR_IN;
    m->in_shift_right = true;

    m = pio_sim_get_sm(&S, BLK_CYCLE, k_sm_index[NDB_SM_EXEC]);
    PROGRAM(m, ndb_exec);
    m->sideset_bits = 2u;  m->sideset_opt = true;  m->sideset_base = NDB_PIN_BD_OE_BUS;
    m->set_base = NDB_PIN_BDRY_OUT;   m->set_count = 2u;
    m->in_base  = NDB_PIN_BIOXE_IN;
    m->autopull = true;               m->fjoin_tx = true;
    m->in_shift_right = true;

    /* pin functions and the idle levels C sets before starting */
    for (i = 0u; i < 8u; i++)
        pio_sim_claim_gpio(&S, NDB_PIN_DBUS_BASE + i, BLK_DATA);
    for (i = 0u; i < 3u; i++)
    {
        pio_sim_claim_gpio(&S, NDB_PIN_LE_OUT_0 + i, BLK_DATA);
        pio_sim_claim_gpio(&S, NDB_PIN_OE_IN_0 + i, BLK_DATA);
    }
    pio_sim_claim_gpio(&S, NDB_PIN_LE_INT, BLK_DATA);
    pio_sim_claim_gpio(&S, NDB_PIN_BREQ_OUT, BLK_GRANT);
    pio_sim_claim_gpio(&S, NDB_PIN_OE_DAISY_GRANT, BLK_GRANT);
    pio_sim_claim_gpio(&S, NDB_PIN_OE_DAISY_IDENT, BLK_GRANT);
    pio_sim_preset_pin(&S, BLK_GRANT, NDB_PIN_OE_DAISY_IDENT, false, true);     /* chain passes */
    pio_sim_claim_gpio(&S, NDB_PIN_BD_OE_BUS, BLK_CYCLE);
    for (i = 0u; i < 4u; i++)
        pio_sim_claim_gpio(&S, NDB_PIN_BAPR_OUT + i, BLK_CYCLE);
    pins_idle();

    for (i = 0u; i < NDB_SM_COUNT; i++)
        pio_sim_sm_start(&S, k_sm_block[i], k_sm_index[i]);
}

/* ====================================================================== *
 *  the driver's view of the PIO (nd_bus_pio_ll over the simulator)        *
 * ====================================================================== */
static bool ll_tx_put(void *ctx, ndb_sm sm, uint32_t word)
{
    (void)ctx;
    return pio_sim_tx_put(&S, k_sm_block[sm], k_sm_index[sm], word);
}

static bool ll_rx_get(void *ctx, ndb_sm sm, uint32_t *word)
{
    (void)ctx;
    return pio_sim_rx_get(&S, k_sm_block[sm], k_sm_index[sm], word);
}

static void ll_restart(void *ctx, ndb_sm sm)
{
    (void)ctx;
    pio_sim_sm_start(&S, k_sm_block[sm], k_sm_index[sm]);
}

/* As the RP2350 ll: nothing runs in the simulator while C is in here, so
 * the order (stop, clear the flags, restart) is the same thing as one step. */
static void ll_reset_all(void *ctx)
{
    unsigned sm, b;

    (void)ctx;
    for (b = 0u; b < 3u; b++)
    {
        S.blk[b].irq = 0u;
        memset(S.blk[b].irq_set_pipe, 0, sizeof S.blk[b].irq_set_pipe);
    }
    for (sm = 0u; sm < NDB_SM_COUNT; sm++)
        pio_sim_sm_start(&S, k_sm_block[sm], k_sm_index[sm]);
}

static void ll_set_x(void *ctx, ndb_sm sm, uint32_t value)
{
    (void)ctx;
    pio_sim_sm_set_x(&S, k_sm_block[sm], k_sm_index[sm], value);
}

static bool ll_flag(void *ctx, ndb_flag flag)
{
    (void)ctx;
    return ((S.blk[BLK_CYCLE].irq >> (unsigned)flag) & 1u) != 0u;
}

static void ll_flag_clear(void *ctx, ndb_flag flag)
{
    (void)ctx;
    S.blk[BLK_CYCLE].irq &= (uint8_t)~(1u << (unsigned)flag);
}

/* gpio_get(): the pad, as the receivers make it now */
static bool ll_pin(void *ctx, unsigned gpio)
{
    int k;

    (void)ctx;
    for (k = 0; k < L_COUNT; k++)
        if (k_line_gpio[k] == (int)gpio)
            return W.in_pad[k].v != 0;
    return W.pin[gpio] != 0;
}

/* C's wish for ndb_ichain, one word: 1 = blocked, 0 = open. */
static bool ll_chain_request(void *ctx, bool block)
{
    (void)ctx;
    if (!pio_sim_tx_put(&S, k_sm_block[NDB_SM_ICHAIN], k_sm_index[NDB_SM_ICHAIN], block ? 1u : 0u))
        return false;
    chain_note(block ? 1 : 0);
    return true;
}

/* The chain open now, as the RP2350 ll does it: state machine restarted
 * (here that also empties the FIFO and clears X), the pin set open. */
static void ll_chain_open_now(void *ctx)
{
    (void)ctx;
    pio_sim_sm_start(&S, k_sm_block[NDB_SM_ICHAIN], k_sm_index[NDB_SM_ICHAIN]);
    pio_sim_preset_pin(&S, BLK_GRANT, NDB_PIN_OE_DAISY_IDENT, false, true);
    chain_note(0);
}

static void ll_release_bus(void *ctx)
{
    (void)ctx;
    pins_idle();
}

/* The BMCL_IN pad's edge latch, read and cleared (as nd_bus_pio_hw.c). */
static bool ll_mcl_latched(void *ctx)
{
    const bool seen = W.mcl_edge;

    (void)ctx;
    W.mcl_edge = false;
    return seen;
}

static unsigned ll_strobe_edges(void *ctx)
{
    const unsigned seen = W.strobe_edge;

    (void)ctx;
    W.strobe_edge = 0u;
    return seen;
}

static uint32_t ll_bapr_lines(void *ctx)
{
    (void)ctx;
    return S.blk[k_sm_block[NDB_SM_ICHAIN]].sm[k_sm_index[NDB_SM_ICHAIN]].putget[0];
}

/* No interrupt can come in the middle of C code here; the calls are counted, so
 * a test can see that the disc side takes the lock. */
static unsigned g_lock_calls;
static int      g_lock_held;

static uint32_t ll_lock(void *ctx)
{
    (void)ctx;
    g_lock_calls++;
    return (uint32_t)g_lock_held++;
}

static void ll_unlock(void *ctx, uint32_t was)
{
    (void)ctx;
    g_lock_held = (int)was;
}

static const nd_bus_pio_ll g_ll = {
    .ctx         = NULL,
    .tx_put      = ll_tx_put,
    .rx_get      = ll_rx_get,
    .restart     = ll_restart,
    .reset_all   = ll_reset_all,
    .set_x       = ll_set_x,
    .flag        = ll_flag,
    .flag_clear  = ll_flag_clear,
    .pin         = ll_pin,
    .chain_request = ll_chain_request,
    .chain_open_now = ll_chain_open_now,
    .release_bus = ll_release_bus,
    .mcl_latched = ll_mcl_latched,
    .strobe_edges = ll_strobe_edges,
    .bapr_lines   = ll_bapr_lines,
    .lock          = ll_lock,
    .unlock        = ll_unlock
};

/* ---- the devices behind the driver --------------------------------------- *
 * One register pair at 01560 (read) / 01561 (write), and interrupt requests
 * on levels 10-13; several requests may wait on one level. */
#define DEV_READ_ADDR   01560u
#define DEV_WRITE_ADDR  01561u
#define MEM_START       04000000u           /* our RAM: 1M words up, a few of them */
#define MEM_WORDS       64u
#define IDENT_CODE(level)  ((uint16_t)(0100u + (level)))

static struct
{
    uint16_t read_value;
    int      reads, writes, idents;
    uint32_t w_addr;
    uint16_t w_data;
    int      pending[4];                    /* requests waiting on level 10+n */
    uint32_t mem[MEM_WORDS];                /* our RAM: 22 bits a word */
    int      mem_reads, mem_writes;
} D;

static bool dev_claims(void *ctx, uint32_t address)
{
    (void)ctx;
    return address == DEV_READ_ADDR || address == DEV_WRITE_ADDR;
}

static uint16_t dev_read(void *ctx, uint32_t address)
{
    (void)ctx;
    (void)address;
    D.reads++;
    return D.read_value;
}

static void dev_write(void *ctx, uint32_t address, uint16_t data)
{
    (void)ctx;
    D.writes++;
    D.w_addr = address;
    D.w_data = data;
}

static uint16_t dev_ident(void *ctx, uint16_t level)
{
    (void)ctx;
    if (level < 10u || level > 13u || D.pending[level - 10u] == 0)
        return 0u;
    D.pending[level - 10u]--;               /* the device that answers drops its request */
    D.idents++;
    return IDENT_CODE(level);
}

static uint16_t dev_int_bits(void *ctx)
{
    uint16_t bits = 0u;
    unsigned n;

    (void)ctx;
    for (n = 0u; n < 4u; n++)
        if (D.pending[n] > 0)
            bits |= (uint16_t)(1u << (10u + n));
    return bits;
}

static bool dev_mem_claims(void *ctx, uint32_t address)
{
    (void)ctx;
    return address >= MEM_START && address < MEM_START + MEM_WORDS;
}

static uint32_t dev_mem_read(void *ctx, uint32_t address)
{
    (void)ctx;
    D.mem_reads++;
    return D.mem[address - MEM_START];
}

static void dev_mem_write(void *ctx, uint32_t address, uint16_t data)
{
    (void)ctx;
    D.mem_writes++;
    D.mem[address - MEM_START] = data;
}

static const nd_bus_slave_dev g_dev = {
    .claims   = dev_claims,
    .read     = dev_read,
    .write    = dev_write,
    .ident    = dev_ident,
    .ctx      = NULL,
    .int_bits = dev_int_bits,
    .mem_claims = dev_mem_claims,
    .mem_read   = dev_mem_read,
    .mem_write  = dev_mem_write
};

/* The same card without memory: BDAP~ then does not interrupt. */
static const nd_bus_slave_dev g_dev_no_mem = {
    .claims   = dev_claims,
    .read     = dev_read,
    .write    = dev_write,
    .ident    = dev_ident,
    .ctx      = NULL,
    .int_bits = dev_int_bits
};
static const nd_bus_slave_dev *g_dev_now = &g_dev;

static void irq_raise(unsigned level)
{
    D.pending[level - 10u]++;
}

/* One pass of the bus loop, as nd_busloop.c makes it. */
static unsigned g_poll_period = 30u;        /* clock cycles between two passes */
static unsigned g_poll_phase  = 0u;
static bool     g_polling     = true;

/* A whole bus-loop pass of the real firmware, set by test_pio_devices.c: poll
 * the PIO driver with the device registry, nd_devices_tick(), hand the levels
 * over (nd_busloop.c). NULL = the stub device above. */
static void (*g_pass_hook)(void) = NULL;
static int g_mcl_taken = 0;                 /* master clears the "bus loop" took */

static void poll_driver(void)
{
    const uint16_t bits = dev_int_bits(NULL);
    unsigned level;

    if (g_pass_hook != NULL)
    {
        g_pass_hook();
        return;
    }

    for (level = 10u; level <= 13u; level++)
        nd_bus_pio_set_int((uint16_t)level, ((bits >> level) & 1u) != 0u);
    nd_bus_pio_poll(g_dev_now);

    /* as nd_busloop.c: a master clear resets the devices in the same pass */
    if (nd_bus_pio_take_master_clear())
    {
        memset(D.pending, 0, sizeof D.pending);
        g_mcl_taken++;
    }
}

/* THE INTERRUPT, with the sources nd_bus_pio_hw.c enables. It comes
 * g_irq_latency cycles after its cause - entry and the C code together, since
 * the code takes no time here - whatever the bus task is doing (slow_work). */
#define IRQ_LATENCY  75u                    /* 0.5 us (assumed; the board has to show it) */
static unsigned g_irq_latency = IRQ_LATENCY;
static unsigned g_irq_wait    = 0u;

static bool irq_line(void)
{
    const unsigned edges = NDB_EDGE_BIOXE | NDB_EDGE_INIDENT |
                           ((g_dev_now->mem_claims != NULL) ? NDB_EDGE_BDAP : 0u);

    return (W.strobe_edge & edges) != 0u || W.mcl_edge ||
           S.blk[k_sm_block[NDB_SM_DBUS]].sm[k_sm_index[NDB_SM_DBUS]].rx_n > 0u ||
           S.blk[k_sm_block[NDB_SM_CYCLE]].sm[k_sm_index[NDB_SM_CYCLE]].rx_n > 0u ||
           ll_flag(NULL, NDB_FLAG_SCRIPT_DONE);
}

static void irq_service(void)
{
    if (!irq_line())
    {
        g_irq_wait = 0u;
    }
    else if (++g_irq_wait >= g_irq_latency)
    {
        g_irq_wait = 0u;
        nd_bus_pio_event();
    }
}

/* One cycle of the system clock. */
static void tick(void)
{
    ps_t edge = g_t0 + (ps_t)S.cycle * T_CLK;
    uint64_t pads = 0u;
    uint32_t dbus;
    unsigned i;
    int enabled = 0, which = 0, k;

    run_events_until(edge);

    if (g_polling && (S.cycle % g_poll_period) == g_poll_phase % g_poll_period)
    {
        poll_driver();
        /* A pass may take time (slow_work): the clock has then gone on. */
        edge = g_t0 + (ps_t)S.cycle * T_CLK;
        run_events_until(edge);
    }
    irq_service();

    /* what the pads show at this clock edge */
    for (k = 0; k < 3; k++)
        if (W.in_en[k]) { enabled++; which = k; }
    if (W.dbus_dir)        dbus = W.dbus_out;
    else if (enabled == 1) dbus = W.u123[which];
    else                   dbus = 0xFFu;
    pads |= (uint64_t)dbus << NDB_PIN_DBUS_BASE;
    for (k = 0; k < L_COUNT; k++)
        if (k_line_gpio[k] >= 0 && W.in_pad[k].v)
            pads |= 1ull << k_line_gpio[k];

    pio_sim_clock(&S, pads);

    /* what the PIO wrote appears at the pads after the edge that ends the cycle */
    for (i = 0u; i < N_OUT_PINS; i++)
    {
        const unsigned gpio = k_out_pins[i];
        const int lvl = pio_sim_gpio_level(&S, gpio) ? 1 : 0;

        if (lvl != g_prev_pin[gpio])
        {
            g_prev_pin[gpio] = lvl;
            at(edge + T_CLK + W.d_pad, EV_PIN, (int)gpio, (uint32_t)lvl);
        }
    }
    dbus = 0u;
    for (i = 0u; i < 8u; i++)
        if (pio_sim_gpio_level(&S, NDB_PIN_DBUS_BASE + i))
            dbus |= 1u << i;
    if (pio_sim_gpio_is_output(&S, NDB_PIN_DBUS_BASE))
        dbus |= 0x100u;
    else
        dbus &= 0x100u;                     /* inputs: the level register does not matter */
    if (dbus != g_prev_dbus)
    {
        g_prev_dbus = dbus;
        at(edge + T_CLK + W.d_pad, EV_DBUS, 0, dbus);
    }
}

static void run_cycles(unsigned n)
{
    while (n-- > 0u)
        tick();
}

/* Work inside a pass that takes `n` clock cycles: the bus and the PIO go on,
 * core 1 does not look at them until it is done. */
static inline void slow_work(unsigned n)
{
    const bool was = g_polling;

    g_polling = false;
    run_cycles(n);
    g_polling = was;
}

/* A fresh board, bus, PIO and driver. `phase` moves the system clock against
 * everything else (0 .. T_CLK). The driver is called every g_poll_period
 * cycles (set it before the call). */
static void world_reset(corner c, uint32_t seed, unsigned sync_stages, unsigned irq_latency, ps_t phase)
{
    const ps_t long_ago = -NS(1000000);
    int i;

    memset(&W, 0, sizeof W);
    memset(&D, 0, sizeof D);
    g_ev_n = 0;
    g_ev_seq = 0u;
    g_corner = c;
    g_rng = seed * 2654435761u + 12345u;
    g_polling = true;
    g_poll_phase = seed % g_poll_period;
    g_irq_wait = 0u;

    W.d_pad = pick(D_PAD);
    for (i = 0; i < 3; i++)
    {
        W.d_cq[i]     = pick(D_574_CQ);
        W.d_in_en[i]  = pick(D_574_EN);
        W.d_in_dis[i] = pick(D_574_DIS);
    }
    W.d_bd_pd  = pick(D_245_PD);
    W.d_bd_en  = pick(D_245_EN);
    W.d_bd_dis = pick(D_245_DIS);
    for (i = 0; i < L_BMCL; i++)
    {
        W.d_rx[i]  = pick(D_RX);
        W.d_on[i]  = pick(D_DRV_ON);
        W.d_off[i] = pick(D_DRV_OFF);
    }
    /* BMCL~ came last and draws nothing from the random stream, so every
     * other test sees the same delays as before it was added. Received only. */
    W.d_rx[L_BMCL] = NS(5);
    W.d_u16 = pick(D_574_CQ);
    W.d_xor = pick(D_XOR);
    W.d_u14_pd  = pick(D_125_PD);
    W.d_u14_en  = pick(D_125_EN);
    W.d_u14_dis = pick(D_125_DIS);
    W.d_bcu_start = pick(D_BCU_START);
    W.d_bcu_grant = NS(60);                 /* BMEM~ -> INGRANT~ at our slot; the scenarios vary it */
    W.d_bcu_rel   = pick(D_BCU_REL);
    W.d_mem_en    = pick(D_MEM_EN);
    W.d_mem_rdy   = pick(D_MEM_RDY);
    if (W.d_mem_rdy < W.d_mem_en + NS(10))
        W.d_mem_rdy = W.d_mem_en + NS(10);  /* data is valid before BDRY~ */
    W.d_mem_relrdy = pick(D_MEM_RELRDY);
    W.d_mem_relbd  = pick(D_MEM_RELBD);
    W.d_cpu_asetup = pick(D_CPU_ASETUP);
    W.d_cpu_ahold  = pick(D_CPU_AHOLD);
    W.d_cpu_apulse = pick(D_CPU_APULSE);
    W.d_cpu_ioxe   = pick(D_CPU_IOXE);
    W.d_cpu_bdoff  = pick(D_CPU_BDOFF);
    W.d_cpu_binack = pick(D_CPU_BINACK);
    W.d_cpu_take   = pick(D_CPU_TAKE);
    W.d_cpu_end    = pick(D_CPU_END);
    W.d_cpu_tail   = pick(D_CPU_TAIL);
    W.d_cpu_ident  = pick(D_CPU_IDENT);
    W.d_other      = NS(150);
    W.iox_bdap     = (seed & 1u) != 0u;
    W.d_other_ident = NS(120);

    for (i = 0; i < L_COUNT; i++)
    {
        W.line[i].v = 1;
        W.line[i].t = long_ago;
        W.in_pad[i].v = 0;
        W.in_pad[i].t = long_ago;
    }
    W.outgrant.v = 1;
    W.u14_on = true;
    W.outident.v = 1;
    W.u14i_on = true;
    W.u16 = 0x8Fu;                          /* power-up: anything */
    W.bd = 0xFFFFFFu;
    W.bd_t = long_ago;
    W.dbus_t = long_ago;
    W.le_int_rise_t = long_ago;
    W.latch_clk_rise_t = long_ago;
    for (i = 0; i < 3; i++)
        W.le_rise_t[i] = long_ago;
    W.addr_hold_until = long_ago;
    W.t_bapr_edge = long_ago;
    W.chain_checks = true;                  /* every test: the chain only at BAPR~ edges */
    W.t_grant = W.t_bapr_fall = W.t_bapr_rise = W.t_bdap_fall = W.t_bdap_rise = W.t_bdry_fall = W.t_capture = -1;
    W.m_addr_setup = W.m_addr_hold = W.m_data_setup = W.m_dir_setup = -1;
    W.cpu_t_start = W.cpu_t_strobe = W.cpu_t_bdry = W.cpu_t_strobe_end = W.cpu_t_done = -1;
    W.m_answer_setup = W.m_loki_release = -1;
    W.mem_word = 0xA5C3u;
    W.other_code = 0177u;
    D.read_value = 0x1234u;

    pio_setup(sync_stages, irq_latency);
    for (i = 0; i < PIO_SIM_NGPIO; i++)
    {
        W.pin[i] = pio_sim_gpio_level(&S, (unsigned)i) ? 1 : 0;
        g_prev_pin[i] = W.pin[i];
    }
    g_prev_dbus = 0u;
    g_t0 = phase;

    /* the driver: binds, opens the chain, writes "no interrupt" into U16 */
    nd_bus_pio_init(&g_ll);
    run_cycles(120u + 3u * g_poll_period);
}

/* ====================================================================== *
 *  helpers for the tests                                                  *
 * ====================================================================== */
#define INT_MASK  0x05u                      /* levels 10 and 12 held on the bus meanwhile */

static const nd_bus_hal *g_hal;

static const uint32_t k_level_code[4] = { 0004u, 0011u, 0022u, 0043u };     /* levels 10-13 */

static uint8_t bus_mask(void)
{
    return (uint8_t)(W.u16 & NDB_INTLATCH_BINT_MASK);
}

/* Run until the interrupt lines on the bus are `mask`. */
static bool wait_mask(uint8_t mask)
{
    unsigned n;

    for (n = 0u; n < 3000u + 40u * g_poll_period && bus_mask() != mask; n++)
        tick();
    return bus_mask() == mask;
}

static void dma_begin(uint32_t addr, bool is_write, uint16_t data)
{
    W.mem_cycles = 0;
    W.capture_clocks = 0;
    W.t_bapr_fall = -1;
    W.m_addr_hold = -1;
    W.m_alloc_to_bdry = W.m_grant_to_bdry = W.m_grant_to_bdap = -1;
    g_hal->dma_start(NULL, addr, is_write, data);
}

typedef struct
{
    bool     done;
    bool     berror;
    uint16_t rdata;
    ps_t     alloc_to_bdry;     /* BMEM~ low -> BDRY~ low: what the bus timer measures */
    ps_t     grant_to_bdry;     /* INGRANT~ low at our slot -> BDRY~ low               */
    ps_t     grant_to_bdap;     /* our part of it: memory's answer time not included    */
} word_result;

/* Run until the driver reports the word done (or give up). */
static word_result dma_finish(unsigned max_cycles)
{
    word_result r;
    unsigned n;

    memset(&r, 0, sizeof r);
    for (n = 0u; n < max_cycles && S.error == NULL; n++)
    {
        tick();
        if (g_hal->dma_poll(NULL, &r.rdata, &r.berror))
        {
            r.done = true;
            break;
        }
    }
    run_cycles(40u);                         /* let the tail of the cycle run out */
    r.alloc_to_bdry = W.m_alloc_to_bdry;
    r.grant_to_bdry = W.m_grant_to_bdry;
    r.grant_to_bdap = W.m_grant_to_bdap;
    return r;
}

/* Ask the CPU for one IOX or IDENT cycle, `delay` from now. */
static void cpu_request(int kind, uint32_t addr, uint16_t wdata, bool other_answers, ps_t delay)
{
    W.cpu_req_kind = kind;
    W.cpu_addr = addr;
    W.cpu_wdata = wdata;
    W.cpu_other_answers = other_answers;
    W.cpu_done = false;
    W.cpu_timed_out = false;
    W.cpu_got = 0u;
    W.ident_expect = -2;
    W.ident_expect_set = false;
    W.loki_bdry_falls = W.loki_binput_falls = 0;
    at(W.now + delay, EV_CPU_IO, CS_BEGIN, 0u);
}

static bool cpu_finish(unsigned max_cycles)
{
    unsigned n;

    for (n = 0u; n < max_cycles && !W.cpu_done && S.error == NULL; n++)
        tick();
    return W.cpu_done;
}

/* One whole cycle; true if it ended without the CPU's timer running out. */
static bool cpu_cycle(int kind, uint32_t addr, uint16_t wdata, bool other_answers)
{
    cpu_request(kind, addr, wdata, other_answers, NS(20));
    return cpu_finish(6000u) && !W.cpu_timed_out;
}

/* Nothing of ours left anywhere (the IDENT chain enable aside: it follows
 * the interrupt requests). */
static bool all_idle(void)
{
    return W.pin[NDB_PIN_BAPR_OUT] == 1 && W.pin[NDB_PIN_BDAP_OUT] == 1 &&
           W.pin[NDB_PIN_BINPUT_OUT] == 1 && W.pin[NDB_PIN_BREQ_OUT] == 1 &&
           W.pin[NDB_PIN_BDRY_OUT] == 1 && W.pin[NDB_PIN_BD_OE_BUS] == 1 &&
           W.pin[NDB_PIN_OE_DAISY_GRANT] == 0 && W.pin[NDB_PIN_LE_INT] == 1 &&
           W.pin[NDB_PIN_OE_IN_0] == 1 && W.pin[NDB_PIN_OE_IN_1] == 1 && W.pin[NDB_PIN_OE_IN_2] == 1 &&
           W.pin[NDB_PIN_LE_OUT_0] == 0 && W.pin[NDB_PIN_LE_OUT_1] == 0 && W.pin[NDB_PIN_LE_OUT_2] == 0 &&
           !W.dbus_dir && !W.bd_ours && !W.in_en[0] && !W.in_en[1] && !W.in_en[2] &&
           W.capture.v == 0 && W.u14_on &&
           W.line[L_BAPR].v == 1 && W.line[L_BDAP].v == 1 && W.line[L_BINPUT].v == 1 &&
           W.line[L_BREQ].v == 1 && W.line[L_BDRY].v == 1 && W.bd == 0xFFFFFFu;
}

/* The driver had nothing to recover from. */
static bool no_recovery(void)
{
    nd_bus_pio_stats st;

    nd_bus_pio_get_stats(&st);
    return st.cmd_timeouts == 0u && st.script_aborts == 0u && st.dma_stuck == 0u;
}

/* ---- the numbers the run collects ---------------------------------------- */
typedef struct
{
    int  words;
    ps_t max_alloc_to_bdry, max_grant_to_bdry, max_grant_to_bdap, min_grant_to_bdap;
    ps_t min_addr_setup, min_addr_hold, min_data_setup, min_dir_setup;
    ps_t min_bapr_low, max_bapr_low;
    ps_t max_capture_after_bdry;            /* how long memory must keep read data after BDRY~ */
    ps_t min_bdap_after_capture;            /* BDAP~ still low this long after the latches took it */
} tally;

static tally g_tally;

static void tally_reset(void)
{
    memset(&g_tally, 0, sizeof g_tally);
    g_tally.min_grant_to_bdap = g_tally.min_addr_setup = g_tally.min_addr_hold =
        g_tally.min_data_setup = g_tally.min_dir_setup = g_tally.min_bapr_low =
        g_tally.min_bdap_after_capture = NS(1000000);
}

#define KEEP_MAX(dst, v) do { if ((v) > (dst)) (dst) = (v); } while (0)
#define KEEP_MIN(dst, v) do { if ((v) < (dst)) (dst) = (v); } while (0)

static void tally_word(const word_result *r, bool is_write)
{
    g_tally.words++;
    KEEP_MAX(g_tally.max_alloc_to_bdry, r->alloc_to_bdry);
    KEEP_MAX(g_tally.max_grant_to_bdry, r->grant_to_bdry);
    KEEP_MAX(g_tally.max_grant_to_bdap, r->grant_to_bdap);
    KEEP_MIN(g_tally.min_grant_to_bdap, r->grant_to_bdap);
    KEEP_MIN(g_tally.min_addr_setup, W.m_addr_setup);
    KEEP_MIN(g_tally.min_addr_hold, W.m_addr_hold);
    KEEP_MIN(g_tally.min_dir_setup, W.m_dir_setup);
    KEEP_MIN(g_tally.min_bapr_low, W.t_bapr_rise - W.t_bapr_fall);
    KEEP_MAX(g_tally.max_bapr_low, W.t_bapr_rise - W.t_bapr_fall);
    if (is_write)
    {
        KEEP_MIN(g_tally.min_data_setup, W.m_data_setup);
    }
    else
    {
        KEEP_MAX(g_tally.max_capture_after_bdry, W.t_capture - W.t_dma_bdry);
        KEEP_MIN(g_tally.min_bdap_after_capture, W.t_bdap_rise - W.t_capture);
    }
}

/* One complete word in a fresh world, with two interrupt lines held on the
 * bus (a DMA read must leave them alone). Returns true if everything held. */
static bool one_word(corner c, uint32_t seed, unsigned sync_stages, unsigned irq_latency,
                     bool is_write, uint32_t addr, uint16_t data, uint16_t mem_word)
{
    static const unsigned periods[3] = { 8u, 30u, 150u };
    word_result r;
    bool ok, mask_ok;

    g_poll_period = periods[seed % 3u];
    world_reset(c, seed, sync_stages, irq_latency, (ps_t)(seed % (uint32_t)T_CLK));
    W.mem_word = mem_word;
    irq_raise(10u);
    irq_raise(12u);
    mask_ok = wait_mask(INT_MASK);
    run_cycles(20u + seed % 7u);
    dma_begin(addr, is_write, data);
    r = dma_finish(6000u);

    ok = mask_ok && r.done && S.error == NULL && W.violations == 0 && !r.berror &&
         W.mem_addr == (addr & 0xFFFFFFu) && W.mem_write == is_write &&
         (is_write ? (W.mem_data == data) : (r.rdata == mem_word)) &&
         W.mem_cycles == 1 && all_idle() && no_recovery() && W.u16 == INT_MASK &&
         (is_write ? (W.capture_clocks == 0) : (W.capture_clocks == 1));
    if (ok)
        tally_word(&r, is_write);
    else if (g_failures < 6)
        printf("    word failed: corner %d seed %u sync %u irq %u %s: mask=%d done=%d err=%s viol=%d (%s) "
               "addr=%o data=%o rd=%o cyc=%d idle=%d cap=%d u16=%02x\n",
               (int)c, (unsigned)seed, sync_stages, irq_latency, is_write ? "write" : "read",
               (int)mask_ok, (int)r.done, S.error ? S.error : "-", W.violations, W.first_violation,
               (unsigned)W.mem_addr, (unsigned)W.mem_data, (unsigned)r.rdata,
               W.mem_cycles, (int)all_idle(), W.capture_clocks, (unsigned)W.u16);
    return ok;
}

/* ====================================================================== *
 *  tests                                                                   *
 * ====================================================================== */

/* ---- the simulator itself: the timing conventions the rest relies on ---- *
 * Hand-assembled words (the encodings are the ones pioasm prints). */
static void test_simulator(void)
{
    static const uint16_t blink[]   = { 0xe001u,            /* set pins, 1      */
                                        0xe200u };          /* set pins, 0 [2]  */
    static const uint16_t on_pin[]  = { 0x20a0u,            /* wait 1 pin 0     */
                                        0xe001u,            /* set pins, 1      */
                                        0x0002u };          /* jmp 2            */
    static const uint16_t raise[]   = { 0xc018u,            /* irq next set 0   */
                                        0x0001u };          /* jmp 1            */
    static const uint16_t on_irq[]  = { 0x20c0u,            /* wait 1 irq 0     */
                                        0xe001u,            /* set pins, 1      */
                                        0x0002u };          /* jmp 2            */
    static const uint16_t loop[]    = { 0x80a0u,            /* pull block       */
                                        0x6308u,            /* out pins, 8 [3]  */
                                        0x4008u,            /* in pins, 8       */
                                        0x8000u,            /* push noblock     */
                                        0x0004u };          /* jmp 4            */
    static const uint16_t exec[]    = { 0x60f0u };          /* out exec, 16     */
    static const uint16_t on_stat[] = { 0xa045u,            /* mov y, status    */
                                        0x0060u,            /* jmp !y 0         */
                                        0xe001u,            /* set pins, 1      */
                                        0x0003u };          /* jmp 3            */
    static const uint16_t to_prev[] = { 0xc00fu,            /* irq prev set 7   */
                                        0x0001u };          /* jmp 1            */
    static const uint16_t held[]    = { 0x205du,            /* wait 0 irq next 5 */
                                        0xe001u,            /* set pins, 1      */
                                        0x0002u };          /* jmp 2            */
    pio_sim sim;
    pio_sim_sm *m;
    int seen[8];
    unsigned i, stages, latency;
    uint32_t word = 0u;

    /* delay and wrap: 1,0,0,0,1,0 */
    pio_sim_init(&sim);
    m = pio_sim_get_sm(&sim, 0u, 0u);
    m->prog = blink; m->len = 2u; m->wrap_target = 0u; m->wrap = 1u; m->name = "blink";
    m->set_base = 5u; m->set_count = 1u;
    pio_sim_claim_gpio(&sim, 5u, 0u);
    pio_sim_preset_pin(&sim, 0u, 5u, false, true);
    pio_sim_sm_start(&sim, 0u, 0u);
    for (i = 0u; i < 6u; i++)
    {
        pio_sim_clock(&sim, 0u);
        seen[i] = pio_sim_gpio_level(&sim, 5u) ? 1 : 0;
    }
    CHECK(seen[0] == 1 && seen[1] == 0 && seen[2] == 0 && seen[3] == 0 && seen[4] == 1 && seen[5] == 0,
          "sim: a pin changes at the end of its instruction's cycle; a delay of 2 adds two cycles");

    /* the input synchroniser: a pin that rises at clock edge k is acted on
     * `stages` cycles later */
    for (stages = 2u; stages <= 3u; stages++)
    {
        unsigned first_high = 99u;

        pio_sim_init(&sim);
        sim.sync_stages = stages;
        m = pio_sim_get_sm(&sim, 0u, 0u);
        m->prog = on_pin; m->len = 3u; m->wrap_target = 0u; m->wrap = 2u; m->name = "on_pin";
        m->in_base = 7u; m->set_base = 5u; m->set_count = 1u;
        pio_sim_claim_gpio(&sim, 5u, 0u);
        pio_sim_preset_pin(&sim, 0u, 5u, false, true);
        pio_sim_sm_start(&sim, 0u, 0u);
        for (i = 0u; i < 12u; i++)
        {
            pio_sim_clock(&sim, (i >= 4u) ? (1ull << 7) : 0u);    /* rises at edge 4 */
            if (first_high == 99u && pio_sim_gpio_level(&sim, 5u))
                first_high = i;
        }
        /* edge 4 -> seen by the WAIT in cycle 4 + (stages-1) -> SET one cycle
         * later -> pin high at the end of that cycle */
        CHECK_EQ(first_high, 4u + (stages - 1u) + 1u, "sim: input synchroniser latency");
    }

    /* an IRQ flag of the next block: seen `latency` cycles after it is set,
     * and cleared by the WAIT that takes it */
    for (latency = 1u; latency <= 2u; latency++)
    {
        unsigned first_high = 99u;

        pio_sim_init(&sim);
        sim.irq_latency = latency;
        sim.blk[1].gpio_base = 16u;
        sim.blk[2].gpio_base = 16u;
        m = pio_sim_get_sm(&sim, 1u, 0u);
        m->prog = raise; m->len = 2u; m->wrap_target = 0u; m->wrap = 1u; m->name = "raise";
        pio_sim_sm_start(&sim, 1u, 0u);
        m = pio_sim_get_sm(&sim, 2u, 0u);
        m->prog = on_irq; m->len = 3u; m->wrap_target = 0u; m->wrap = 2u; m->name = "on_irq";
        m->set_base = 40u; m->set_count = 1u;
        pio_sim_claim_gpio(&sim, 40u, 2u);
        pio_sim_preset_pin(&sim, 2u, 40u, false, true);
        pio_sim_sm_start(&sim, 2u, 0u);
        for (i = 0u; i < 10u; i++)
        {
            pio_sim_clock(&sim, 0u);
            if (first_high == 99u && pio_sim_gpio_level(&sim, 40u))
                first_high = i;
        }
        CHECK_EQ(first_high, latency + 1u, "sim: IRQ flag of the next block, latency");
        CHECK_EQ(sim.blk[2].irq, 0u, "sim: WAIT 1 IRQ clears the flag");
        CHECK_EQ(sim.blk[1].irq, 0u, "sim: the flag was raised in the NEXT block, not our own");
    }

    /* FIFO, OUT to pins, IN from pins (through the synchroniser), PUSH */
    pio_sim_init(&sim);
    m = pio_sim_get_sm(&sim, 0u, 0u);
    m->prog = loop; m->len = 5u; m->wrap_target = 0u; m->wrap = 4u; m->name = "loop";
    m->out_base = 12u; m->out_count = 8u; m->in_base = 12u; m->in_shift_right = true;
    for (i = 0u; i < 8u; i++)
    {
        pio_sim_claim_gpio(&sim, 12u + i, 0u);
        pio_sim_preset_pin(&sim, 0u, 12u + i, false, true);
    }
    pio_sim_sm_start(&sim, 0u, 0u);
    pio_sim_tx_put(&sim, 0u, 0u, 0xA5u);
    for (i = 0u; i < 12u; i++)
    {
        uint64_t pads = 0u;
        unsigned bit;

        for (bit = 0u; bit < 8u; bit++)
            if (pio_sim_gpio_level(&sim, 12u + bit))
                pads |= 1ull << (12u + bit);
        pio_sim_clock(&sim, pads);
    }
    CHECK(pio_sim_rx_get(&sim, 0u, 0u, &word), "sim: PUSH put a word into the RX FIFO");
    CHECK_EQ(word, 0xA5000000u, "sim: OUT PINS then IN PINS, shifted in from the left");
    CHECK(sim.error == NULL, "sim: no unmodelled instruction");

    /* OUT EXEC with autopull and a joined TX FIFO: two instructions per word,
     * each one cycle after the OUT that fetched it */
    pio_sim_init(&sim);
    m = pio_sim_get_sm(&sim, 0u, 0u);
    m->prog = exec; m->len = 1u; m->wrap_target = 0u; m->wrap = 0u; m->name = "exec";
    m->set_base = 5u; m->set_count = 1u;
    m->autopull = true; m->fjoin_tx = true;
    pio_sim_claim_gpio(&sim, 5u, 0u);
    pio_sim_preset_pin(&sim, 0u, 5u, false, true);
    pio_sim_sm_start(&sim, 0u, 0u);
    for (i = 0u; i < 8u; i++)
        CHECK(pio_sim_tx_put(&sim, 0u, 0u, 0xE000E001u), "sim: a joined TX FIFO takes 8 words");
    CHECK(!pio_sim_tx_put(&sim, 0u, 0u, 0u), "sim: ... and not a ninth");
    for (i = 0u; i < 7u; i++)
    {
        pio_sim_clock(&sim, 0u);
        seen[i] = pio_sim_gpio_level(&sim, 5u) ? 1 : 0;
    }
    /* cycle 0: the empty shift register is refilled; 1: OUT EXEC; 2: set pins,1;
     * 3: OUT EXEC (and the next word is fetched); 4: set pins,0; 5: OUT EXEC; 6: set pins,1 */
    CHECK(seen[0] == 0 && seen[1] == 0 && seen[2] == 1 && seen[3] == 1 && seen[4] == 0 && seen[5] == 0 && seen[6] == 1,
          "sim: OUT EXEC runs the word's two instructions, two cycles each, after one cycle to refill");
    CHECK(sim.error == NULL, "sim: OUT EXEC and autopull are modelled");

    /* MOV from STATUS with an IRQ flag as its source */
    pio_sim_init(&sim);
    m = pio_sim_get_sm(&sim, 0u, 0u);
    m->prog = on_stat; m->len = 4u; m->wrap_target = 0u; m->wrap = 3u; m->name = "on_stat";
    m->set_base = 5u; m->set_count = 1u;
    m->status_irq = true; m->status_n = 7u;
    pio_sim_claim_gpio(&sim, 5u, 0u);
    pio_sim_preset_pin(&sim, 0u, 5u, false, true);
    pio_sim_sm_start(&sim, 0u, 0u);
    for (i = 0u; i < 6u; i++)
        pio_sim_clock(&sim, 0u);
    CHECK(!pio_sim_gpio_level(&sim, 5u), "sim: STATUS is zero while the flag is clear");
    sim.blk[0].irq |= 0x80u;
    for (i = 0u; i < 4u; i++)
        pio_sim_clock(&sim, 0u);
    CHECK(pio_sim_gpio_level(&sim, 5u), "sim: STATUS is all ones once the flag is set");
    CHECK_EQ(sim.blk[0].irq, 0x80u, "sim: reading STATUS does not clear the flag");

    /* a flag of the PREVIOUS block, and WAIT 0 on a flag of the next one */
    pio_sim_init(&sim);
    sim.blk[1].gpio_base = 16u;
    sim.blk[2].gpio_base = 16u;
    m = pio_sim_get_sm(&sim, 1u, 0u);
    m->prog = to_prev; m->len = 2u; m->wrap_target = 0u; m->wrap = 1u; m->name = "to_prev";
    pio_sim_sm_start(&sim, 1u, 0u);
    m = pio_sim_get_sm(&sim, 1u, 1u);
    m->prog = held; m->len = 3u; m->wrap_target = 0u; m->wrap = 2u; m->name = "held";
    m->set_base = 46u; m->set_count = 1u;
    pio_sim_claim_gpio(&sim, 46u, 1u);
    pio_sim_preset_pin(&sim, 1u, 46u, false, true);
    pio_sim_sm_start(&sim, 1u, 1u);
    sim.blk[2].irq = 0x20u;                  /* flag 5 of the next block: held back */
    for (i = 0u; i < 6u; i++)
        pio_sim_clock(&sim, 0u);
    CHECK_EQ(sim.blk[0].irq, 0x80u, "sim: IRQ PREV sets the flag in the previous block");
    CHECK(!pio_sim_gpio_level(&sim, 46u), "sim: WAIT 0 IRQ NEXT waits while the flag is set");
    sim.blk[2].irq = 0u;
    for (i = 0u; i < 3u; i++)
        pio_sim_clock(&sim, 0u);
    CHECK(pio_sim_gpio_level(&sim, 46u), "sim: ... and goes on when it is cleared");
    CHECK(sim.error == NULL, "sim: no unmodelled instruction in the ring tests");
}

/* ---- programs fit the chip ---------------------------------------------- */
static void test_sizes(void)
{
    g_poll_period = 30u;
    world_reset(CORNER_TYP, 1u, 2u, 1u, 0);
    CHECK(pio_sim_block_instructions(&S, BLK_DATA)  <= 32u, "size: ndb_load + ndb_dbus fit one PIO block (32 instructions)");
    CHECK(pio_sim_block_instructions(&S, BLK_GRANT) <= 32u, "size: ndb_grant + ndb_cgate + ndb_ichain fit one PIO block");
    CHECK(pio_sim_block_instructions(&S, BLK_CYCLE) <= 32u, "size: ndb_dma_cycle + ndb_berr + ndb_exec fit one PIO block");
    printf("  instructions used: PIO0 %u, PIO1 %u, PIO2 %u (of 32 each)\n",
           pio_sim_block_instructions(&S, BLK_DATA), pio_sim_block_instructions(&S, BLK_GRANT),
           pio_sim_block_instructions(&S, BLK_CYCLE));
    CHECK(bus_mask() == 0u && W.u16_writes >= 1, "init: the driver wrote \"no interrupt\" into U16");
    CHECK(all_idle() && W.violations == 0, "init: nothing on the bus, no rule broken");
}

/* ---- single DMA words over every corner ----------------------------------- */
static void test_words(void)
{
    static const corner corners[3] = { CORNER_MIN, CORNER_TYP, CORNER_MAX };
    int bad = 0, total = 0;
    unsigned c, sync, irq, seed;

    for (c = 0u; c < 3u; c++)
        for (sync = 2u; sync <= 3u; sync++)
            for (irq = 1u; irq <= 2u; irq++)
                for (seed = 1u; seed <= 12u; seed++)
                {
                    total += 4;
                    if (!one_word(corners[c], seed, sync, irq, true,  0123456u, 0x1234u, 0u)) bad++;
                    if (!one_word(corners[c], seed, sync, irq, false, 0654321u, 0u, 0xA5C3u)) bad++;
                    if (!one_word(corners[c], seed, sync, irq, false, 077777777u, 0u, 0x0000u)) bad++;
                    if (!one_word(corners[c], seed, sync, irq, true,  0u, 0xFFFFu, 0u)) bad++;
                }
    CHECK_EQ(bad, 0, "DMA corners: every word right, every timing rule kept (all-min, typical, all-max delays)");

    for (seed = 100u; seed < 900u; seed++)
    {
        const uint32_t addr = (seed * 2654435761u) & 0xFFFFFFu;
        const uint16_t data = (uint16_t)(seed * 40503u);

        total += 2;
        if (!one_word(CORNER_RANDOM, seed, 2u + (seed & 1u), 1u + ((seed >> 1) & 1u), true, addr, data, 0u)) bad++;
        if (!one_word(CORNER_RANDOM, seed, 2u + (seed & 1u), 1u + ((seed >> 1) & 1u), false, addr, 0u, (uint16_t)~data)) bad++;
    }
    CHECK_EQ(bad, 0, "DMA random: every word right, every timing rule kept (each delay drawn at random)");
    printf("  %d DMA words run, each through the driver\n", total);
}

/* ---- several words in a row, with the CPU busy on the bus ----------------- */
static void test_burst(bool cpu_busy)
{
    int bad = 0;
    unsigned i;

    g_poll_period = 30u;
    world_reset(CORNER_RANDOM, 4242u, 2u, 1u, 3210);
    W.cpu_busy = cpu_busy;
    if (cpu_busy)
        at(W.now + NS(40), EV_CPU_BEGIN, 0, 0u);
    run_cycles(60u);

    for (i = 0u; i < 12u; i++)
    {
        const bool     is_write = (i & 1u) != 0u;
        const uint32_t addr = 0100000u + i;
        const uint16_t data = (uint16_t)(0x1000u + i);
        word_result r;

        W.mem_word = (uint16_t)(0x2000u + i);
        dma_begin(addr, is_write, data);
        r = dma_finish(30000u);
        if (!(r.done && S.error == NULL && W.violations == 0 && !r.berror &&
              W.mem_addr == addr && W.mem_write == is_write && W.mem_cycles == 1 &&
              (is_write ? (W.mem_data == data) : (r.rdata == W.mem_word)) && all_idle()))
        {
            bad++;
            if (bad == 1)
                printf("    burst word %u failed: done=%d viol=%d (%s) err=%s\n", i, (int)r.done,
                       W.violations, W.first_violation, S.error ? S.error : "-");
        }
        else
        {
            tally_word(&r, is_write);
        }
        run_cycles(10u + i);
    }
    CHECK_EQ(bad, 0, cpu_busy ? "DMA burst: 12 words between the CPU's own memory cycles"
                              : "DMA burst: 12 words back to back");
    CHECK(no_recovery(), "DMA burst: the driver had nothing to recover from");
}

/* ---- a round that is not ours, at every moment around our request -------- *
 * A card BEHIND us has asked for the bus. The bus control unit starts its
 * round (BMEM~, then the grant) at a chosen time before, at, or after our
 * own request. Every time, exactly one of two things may happen in that
 * round: we take the grant (our request was frozen in: we are nearer the
 * CPU), or it reaches the card behind us untouched. Returns how many of the
 * tried moments went wrong. */
static int foreign_sweep(ps_t bmem_to_grant, int *runs, int *taken, int *passed)
{
    int bad = 0;
    ps_t offset;
    uint32_t seed = 1u;

    g_poll_period = 8u;
    for (offset = -NS(250); offset <= NS(450); offset += NS(1.5))
    {
        word_result r;
        ps_t t_push;

        seed++;
        world_reset(CORNER_RANDOM, seed, 2u, 1u, (ps_t)(seed * 977u % (uint32_t)T_CLK));
        W.d_bcu_grant = bmem_to_grant;
        run_cycles(50u);
        t_push = W.now + NS(300);
        at(t_push + offset, EV_BCU_START, 1, 0u);
        while (g_t0 + (ps_t)S.cycle * T_CLK < t_push)
            tick();
        dma_begin(0200000u, (seed & 1u) != 0u, 0x5A5Au);
        r = dma_finish(12000u);

        (*runs)++;
        *taken  += W.rounds_taken;
        *passed += W.rounds_passed;
        if (!(r.done && S.error == NULL && W.violations == 0 && !W.grant_lost &&
              W.mem_addr == 0200000u && W.mem_cycles == 1 && all_idle()))
        {
            bad++;
            if (bad == 1 && bmem_to_grant >= NS(60))     /* below that, misses are expected */
                printf("    grant %0.0f ns after BMEM, round %+.1f ns from our request: done=%d lost=%d viol=%d (%s)\n",
                       (double)bmem_to_grant / 1000.0, (double)offset / 1000.0, (int)r.done,
                       (int)W.grant_lost, W.violations, W.first_violation);
        }
    }
    return bad;
}

static void test_foreign_rounds(void)
{
    static const double delays_ns[] = { 5.0, 10.0, 20.0, 30.0, 40.0, 50.0, 60.0, 80.0, 120.0 };
    double needed = -1.0;
    unsigned i;

    printf("  a round for a card behind us, started at 467 moments around our request:\n");
    for (i = 0u; i < sizeof delays_ns / sizeof delays_ns[0]; i++)
    {
        int runs = 0, taken = 0, passed = 0;
        const int bad = foreign_sweep(NS(delays_ns[i]), &runs, &taken, &passed);

        printf("    grant %5.0f ns after BMEM: %3d of %d wrong (rounds taken %d, passed on %d)\n",
               delays_ns[i], bad, runs, taken, passed);
        if (bad != 0)
            needed = -1.0;
        else if (needed < 0.0)
            needed = delays_ns[i];
        if (delays_ns[i] >= 60.0)
            CHECK_EQ(bad, 0, "foreign round: taken or passed on, never both, never neither (grant >= 60 ns after BMEM)");
    }
    printf("  => the grant gate is clean when the grant reaches our slot %.0f ns or more after BMEM falls\n", needed);
    CHECK(needed > 0.0 && needed <= 60.0, "foreign round: clean from 60 ns BMEM-to-grant delay at the latest");
}

/* ---- the CPU's bus timeout in our DMA cycle -------------------------------- */
static void test_dma_timeout(void)
{
    word_result r;
    nd_bus_pio_stats st;

    /* memory never answers; the CPU ends the cycle after 8 us with BERROR~
     * and BDRY~, 50 ns each */
    g_poll_period = 30u;
    world_reset(CORNER_TYP, 9u, 2u, 1u, 1111);
    W.mem_dead = true;
    W.bcu_timeout_on = true;
    run_cycles(30u);
    dma_begin(0300000u, true, 0xDEADu);
    r = dma_finish(3000u);
    CHECK(r.done, "DMA timeout: the cycle ends on the CPU's BDRY pulse");
    CHECK(r.berror, "DMA timeout: the driver reports the bus error");
    CHECK(all_idle(), "DMA timeout: everything released afterwards");
    CHECK_EQ(W.violations, 0, "DMA timeout: no rule broken on the way");
    CHECK(r.alloc_to_bdry > NS(7900) && r.alloc_to_bdry < NS(8100), "DMA timeout: it was the 8 us timer");
    nd_bus_pio_get_stats(&st);
    CHECK_EQ(st.dma_berror, 1u, "DMA timeout: counted as a bus error");

    /* and the next word, memory alive again, is clean */
    W.mem_dead = false;
    W.bcu_timeout_on = false;
    dma_begin(0300001u, true, 0x1111u);
    r = dma_finish(3000u);
    CHECK(r.done && !r.berror && W.mem_data == 0x1111u && all_idle(),
          "DMA timeout: the word after it is clean (the latch was re-armed)");

    /* a read that times out: an error, whatever the latches caught */
    W.mem_dead = true;
    W.bcu_timeout_on = true;
    dma_begin(0300004u, false, 0u);
    r = dma_finish(3000u);
    CHECK(r.done && r.berror && all_idle(), "DMA timeout: a read ends with the bus error too");
    W.mem_dead = false;
    W.bcu_timeout_on = false;

    /* a BERROR~ from somebody else's cycle BEFORE our grant does not count */
    world_reset(CORNER_TYP, 10u, 2u, 1u, 2222);
    W.d_bcu_start = NS(1500);
    run_cycles(30u);
    dma_begin(0300002u, false, 0u);
    at(W.now + NS(600), EV_LINE, L_BERROR, 0u);
    at(W.now + NS(650), EV_LINE, L_BERROR, 1u);
    r = dma_finish(3000u);
    CHECK(r.done && r.rdata == 0xA5C3u, "foreign BERROR: our read completes");
    CHECK(!r.berror, "foreign BERROR: a pulse before our grant is not latched");

    /* a BERROR~ of 50 ns DURING our cycle is */
    world_reset(CORNER_TYP, 11u, 2u, 1u, 3333);
    W.d_bcu_start = NS(100);
    run_cycles(30u);
    dma_begin(0300003u, false, 0u);
    while (W.t_grant < 0 && S.cycle < 20000u)
        tick();
    at(W.now + NS(200), EV_LINE, L_BERROR, 0u);
    at(W.now + NS(250), EV_LINE, L_BERROR, 1u);
    r = dma_finish(3000u);
    CHECK(r.done, "own BERROR: the cycle completes");
    CHECK(r.berror, "own BERROR: a 50 ns pulse during our cycle is latched");
}

/* ---- a granted cycle that never ends (no CPU timer at all) ----------------- */
static void test_dma_stuck(void)
{
    word_result r;
    nd_bus_pio_stats st;

    g_poll_period = 8u;
    world_reset(CORNER_TYP, 12u, 2u, 1u, 4444);
    W.mem_dead = true;
    dma_begin(0300010u, true, 0x2222u);
    r = dma_finish(4200u * 8u);
    nd_bus_pio_get_stats(&st);
    CHECK(r.done && r.berror, "stuck DMA: the driver gives the word up with an error");
    CHECK_EQ(st.dma_stuck, 1u, "stuck DMA: counted");
    run_cycles(200u);
    CHECK(W.line[L_BAPR].v == 1 && W.line[L_BDAP].v == 1 && W.line[L_BINPUT].v == 1 &&
          W.line[L_BREQ].v == 1 && !W.bd_ours,
          "stuck DMA: every line of ours is off the bus");

    /* the bus control unit ends that round; then all is normal again */
    at(W.now + NS(10), EV_BCU_RELEASE, W.bcu_round_id, 0u);
    run_cycles(300u);
    W.mem_dead = false;
    W.violations = 0;
    dma_begin(0300011u, false, 0u);
    r = dma_finish(6000u);
    CHECK(r.done && !r.berror && r.rdata == 0xA5C3u && W.mem_addr == 0300011u,
          "stuck DMA: the next word is clean");
    CHECK(all_idle() && W.violations == 0, "stuck DMA: and leaves nothing behind");
}

/* ====================================================================== *
 *  the slave side: IOX and IDENT through the driver                       *
 * ====================================================================== */
typedef struct
{
    unsigned period;
    int  cycles;
    ps_t max_read, max_write, max_ident;    /* BAPR~ low -> our BDRY~ low */
    ps_t min_setup;                         /* answer on BD before BDRY~  */
    ps_t max_release;                       /* strobe high -> BDRY~ let go */
} slave_tally;

static void note_cycle(slave_tally *t, int kind)
{
    const ps_t answer = W.cpu_t_bdry - W.cpu_t_start;

    t->cycles++;
    if (kind == CPU_IOX_READ)       KEEP_MAX(t->max_read, answer);
    else if (kind == CPU_IOX_WRITE) KEEP_MAX(t->max_write, answer);
    else                            KEEP_MAX(t->max_ident, answer);
    if (kind != CPU_IOX_WRITE)
        KEEP_MIN(t->min_setup, W.m_answer_setup);
    KEEP_MAX(t->max_release, W.m_loki_release);
}

/* Run until BREQ~ is out (the DMA word is queued and asking). */
static bool wait_breq(void)
{
    unsigned n;

    for (n = 0u; n < 600u + 3u * g_poll_period && W.pin[NDB_PIN_BREQ_OUT] != 0; n++)
        tick();
    return W.pin[NDB_PIN_BREQ_OUT] == 0;
}

/* Run until C has asked ndb_ichain for the chain `blocked`. The pin itself
 * follows at the next BAPR~ edge (the chain is frozen there, as on ND's
 * cards), which EV_CHAIN_CHECK checks at every edge. */
static bool wait_chain(bool blocked)
{
    unsigned n;

    for (n = 0u; n < 600u + 8u * g_poll_period && W.chain_req_last != (int)blocked; n++)
        tick();
    run_cycles(3u * g_poll_period);
    return W.chain_req_last == (int)blocked;
}

#define NEED(cond, what) do {                                                        \
        if (!(cond) && ok)                                                           \
        {                                                                            \
            ok = false;                                                              \
            printf("    a pass every %u cycles, seed %u: %s  [violations %d: %s; sim: %s]\n", \
                   g_poll_period, (unsigned)seed, (what), W.violations,              \
                   W.violations ? W.first_violation : "-", S.error ? S.error : "-"); \
        }                                                                            \
    } while (0)

/* Everything a card has to do as a slave, in one run. */
static bool slave_scenario(corner c, uint32_t seed, slave_tally *t)
{
    const uint16_t wdata = (uint16_t)(0xBEEFu ^ seed);
    nd_bus_pio_stats st;
    word_result r;
    bool ok = true;

    world_reset(c, seed, 2u + (seed & 1u), 1u + ((seed >> 1) & 1u), (ps_t)(seed * 131u % (uint32_t)T_CLK));
    D.read_value = (uint16_t)(0x1234u + seed);

    /* -- IOX read and write of our register -- */
    NEED(cpu_cycle(CPU_IOX_READ, DEV_READ_ADDR, 0x5A5Au, false), "IOX read: not answered inside 8 us");
    NEED(W.cpu_got == D.read_value && D.reads == 1, "IOX read: the CPU did not get the register");
    NEED(W.loki_bdry_falls == 1 && W.loki_binput_falls == 1, "IOX read: not exactly one BINPUT and one BDRY");
    note_cycle(t, CPU_IOX_READ);

    NEED(cpu_cycle(CPU_IOX_WRITE, DEV_WRITE_ADDR, wdata, false), "IOX write: not answered inside 8 us");
    NEED(D.writes == 1 && D.w_addr == DEV_WRITE_ADDR && D.w_data == wdata, "IOX write: the device did not get the word");
    NEED(W.loki_bdry_falls == 1 && W.loki_binput_falls == 0, "IOX write: not exactly one BDRY, or a BINPUT");
    note_cycle(t, CPU_IOX_WRITE);

    /* -- a cycle for another card: hands off -- */
    NEED(cpu_cycle(CPU_IOX_WRITE, 0401u, 0x7777u, true), "foreign IOX: the cycle did not complete");
    NEED(W.loki_bdry_falls == 0 && W.loki_binput_falls == 0 && D.reads == 1 && D.writes == 1,
         "foreign IOX: LOKI touched the bus or a device");

    /* -- ours, 76 ns after a cycle for another card, and after one of ours -- */
    cpu_request(CPU_IOX_WRITE, 0401u, 0x7777u, true, NS(20));
    NEED(cpu_finish(6000u) && !W.cpu_timed_out, "foreign IOX (2): the cycle did not complete");
    cpu_request(CPU_IOX_READ, DEV_READ_ADDR, 0u, false, NS(76));
    NEED(cpu_finish(6000u) && !W.cpu_timed_out && W.cpu_got == D.read_value && D.reads == 2,
         "IOX read 76 ns after a cycle for another card: not answered right");
    note_cycle(t, CPU_IOX_READ);
    cpu_request(CPU_IOX_WRITE, DEV_WRITE_ADDR, 0x0F0Fu, false, NS(76));
    NEED(cpu_finish(6000u) && !W.cpu_timed_out && D.writes == 2 && D.w_data == 0x0F0Fu,
         "IOX write 76 ns after a read of ours: not answered right");
    note_cycle(t, CPU_IOX_WRITE);

    /* -- an interrupt on level 12: chain blocked, then the line -- */
    irq_raise(12u);
    NEED(wait_mask(0x04u), "interrupt: BINT12 did not go low");
    NEED(W.chain_req_last == 1, "interrupt: the IDENT chain block was not asked for");
    run_cycles(3u * g_poll_period);

    /* -- a search for level 10: not ours, the card behind us is flagged -- */
    NEED(cpu_cycle(CPU_IDENT, k_level_code[0], 0u, true), "IDENT for another level: no answer inside 8 us");
    NEED(W.cpu_got == W.other_code && W.loki_bdry_falls == 0 && W.outident_falls == 1 && D.idents == 0,
         "IDENT for another level: not passed on to the card behind us");
    NEED(wait_chain(true), "IDENT for another level: the chain was not blocked again afterwards");
    NEED(bus_mask() == 0x04u, "IDENT for another level: our own line did not stay low");

    /* -- the search for level 12: ours -- */
    NEED(cpu_cycle(CPU_IDENT, k_level_code[2], 0u, true), "IDENT for our level: not answered inside 8 us");
    NEED(W.cpu_got == IDENT_CODE(12u) && D.idents == 1, "IDENT for our level: the CPU did not get our ident code");
    NEED(W.loki_bdry_falls == 1 && W.loki_binput_falls == 0 && W.outident_falls == 0,
         "IDENT for our level: passed on as well, or a BINPUT");
    NEED(bus_mask() == 0u, "IDENT for our level: BINT12 was not released with the answer");
    note_cycle(t, CPU_IDENT);
    NEED(wait_chain(false), "IDENT for our level: the chain was not opened again");

    /* -- no interrupt of ours: any search goes straight through -- */
    NEED(cpu_cycle(CPU_IDENT, k_level_code[1], 0u, true) && W.cpu_got == W.other_code &&
         W.loki_bdry_falls == 0 && D.idents == 1,
         "IDENT with no interrupt of ours: not passed straight through");

    /* -- two requests waiting on level 13: the line stays for the second -- */
    irq_raise(13u);
    irq_raise(13u);
    NEED(wait_mask(0x08u), "two on one level: BINT13 did not go low");
    run_cycles(3u * g_poll_period);
    NEED(cpu_cycle(CPU_IDENT, k_level_code[3], 0u, false) && W.cpu_got == IDENT_CODE(13u),
         "two on one level: the first search was not answered");
    note_cycle(t, CPU_IDENT);
    run_cycles(4u * g_poll_period + 40u);
    NEED(bus_mask() == 0x08u, "two on one level: BINT13 did not stay low for the second request");
    NEED(cpu_cycle(CPU_IDENT, k_level_code[3], 0u, false) && W.cpu_got == IDENT_CODE(13u),
         "two on one level: the second search was not answered");
    note_cycle(t, CPU_IDENT);
    NEED(bus_mask() == 0u, "two on one level: BINT13 was not released after the last");

    /* -- CPU cycles to us while a DMA word waits for its grant: the answer
     *    goes into the output latches first, the DMA word after it -- */
    W.mem_word = 0x6A6Au;
    dma_begin(0123456u, false, 0u);
    NEED(wait_breq(), "DMA + IOX read: BREQ did not go out");
    cpu_request(CPU_IOX_READ, DEV_READ_ADDR, 0u, false, 0);
    NEED(cpu_finish(6000u) && !W.cpu_timed_out && W.cpu_got == D.read_value,
         "DMA + IOX read: the read was not answered right");
    note_cycle(t, CPU_IOX_READ);
    r = dma_finish(20000u);
    NEED(r.done && !r.berror && r.rdata == 0x6A6Au && W.mem_addr == 0123456u && W.mem_cycles == 1,
         "DMA + IOX read: the DMA read after it is wrong");

    dma_begin(0234567u, true, 0x3C3Cu);
    NEED(wait_breq(), "DMA + IOX write: BREQ did not go out");
    cpu_request(CPU_IOX_WRITE, DEV_WRITE_ADDR, 0x1111u, false, 0);
    NEED(cpu_finish(6000u) && !W.cpu_timed_out && D.w_data == 0x1111u,
         "DMA + IOX write: the write was not answered right");
    note_cycle(t, CPU_IOX_WRITE);
    r = dma_finish(20000u);
    NEED(r.done && !r.berror && W.mem_write && W.mem_data == 0x3C3Cu && W.mem_addr == 0234567u && W.mem_cycles == 1,
         "DMA + IOX write: the DMA write after it is wrong");

    irq_raise(11u);
    NEED(wait_mask(0x02u), "DMA + IDENT: BINT11 did not go low");
    run_cycles(3u * g_poll_period);
    W.mem_word = 0x7B7Bu;
    dma_begin(0345671u, false, 0u);
    NEED(wait_breq(), "DMA + IDENT: BREQ did not go out");
    cpu_request(CPU_IDENT, k_level_code[1], 0u, false, 0);
    NEED(cpu_finish(6000u) && !W.cpu_timed_out && W.cpu_got == IDENT_CODE(11u),
         "DMA + IDENT: the search was not answered right");
    note_cycle(t, CPU_IDENT);
    r = dma_finish(20000u);
    NEED(r.done && !r.berror && r.rdata == 0x7B7Bu && W.mem_addr == 0345671u && W.capture_clocks == 1,
         "DMA + IDENT: the DMA read after it is wrong");
    NEED(W.u16 == 0u, "DMA + IDENT: the DMA read strobe put the released interrupt line back");

    /* -- the end -- */
    run_cycles(6u * g_poll_period + 100u);
    nd_bus_pio_get_stats(&st);
    NEED(all_idle(), "something of ours is left on the bus");
    NEED(W.violations == 0, "a rule was broken");
    NEED(S.error == NULL, "the simulator stopped");
    NEED(no_recovery(), "the driver had to restart the engine");
    NEED(st.iox_answered == 6u && st.ident_answered == 4u && st.dma_words == 3u, "the driver's counts are wrong");
    return ok;
}

static void test_slave(unsigned period, slave_tally *t)
{
    uint32_t seed;
    int bad = 0;

    memset(t, 0, sizeof *t);
    t->period = period;
    t->min_setup = NS(1000000);
    for (seed = 1u; seed <= 20u; seed++)
    {
        const corner c = (seed == 1u) ? CORNER_MIN : (seed == 2u) ? CORNER_TYP : (seed == 3u) ? CORNER_MAX : CORNER_RANDOM;

        g_poll_period = period;
        if (!slave_scenario(c, seed, t))
            bad++;
    }
    CHECK_EQ(bad, 0, "slave: IOX read/write, foreign cycles, interrupts, IDENT, with and without a DMA word waiting");
}

/* ---- our own RAM on the bus ------------------------------------------------ *
 * Reads and writes by the CPU and by another DMA card, with BMEM~ let go early
 * or late, mixed with register cycles, a search, our own DMA and cycles to
 * other cards' memory. */
typedef struct { ps_t read, write, setup; } mem_tally;

static bool mem_cycle(int kind, uint32_t addr, uint16_t data, bool other, ps_t gap)
{
    cpu_request(kind, addr, data, other, gap);
    return cpu_finish(6000u) && !W.cpu_timed_out;
}

static bool mem_scenario(corner c, uint32_t seed, mem_tally *t)
{
    static const uint32_t foreign[] = { 0u, MEM_START - 1u, MEM_START + MEM_WORDS, 1u,
                                        MEM_START & 0xFFFFu, 0x500000u, 0xFFFFFFu };
    nd_bus_pio_stats st;
    word_result r;
    unsigned i;
    int reads = 0, writes = 0;
    bool ok = true;

    world_reset(c, seed, 2u + (seed & 1u), 1u + ((seed >> 1) & 1u), (ps_t)(seed * 131u % (uint32_t)T_CLK));
    D.read_value = (uint16_t)(0x4321u + seed);

    for (i = 0u; i < 24u; i++)
    {
        const uint32_t addr = MEM_START + ((seed * 7u + i * 5u) % MEM_WORDS);
        const uint16_t data = (uint16_t)(0x9E37u * (i + 1u) + seed);
        const ps_t     gap  = (i & 1u) ? NS(20) : NS(76) + (ps_t)((seed * 37u + i * 53u) % 400u) * 1000;

        W.mem_master = ((i >> 1) & 1u) != 0u;
        W.bmem_short = ((i >> 2) & 1u) != 0u;
        NEED(mem_cycle(CPU_MEM_WRITE, addr, data, false, gap), "RAM write: not answered inside 8 us");
        NEED(W.loki_bdry_falls == 1 && W.loki_binput_falls == 0, "RAM write: not exactly one BDRY");
        NEED(D.mem_writes == ++writes && D.mem[addr - MEM_START] == data, "RAM write: the word is not in the RAM");
        if (W.cpu_t_bdry - W.cpu_t_start > t->write) t->write = W.cpu_t_bdry - W.cpu_t_start;

        D.mem[addr - MEM_START] |= (uint32_t)(i & 077u) << 16;     /* BD16-21 */
        NEED(mem_cycle(CPU_MEM_READ, addr, 0u, false, gap), "RAM read: not answered inside 8 us");
        NEED(W.loki_bdry_falls == 1 && W.loki_binput_falls == 0, "RAM read: not exactly one BDRY");
        NEED(D.mem_reads == ++reads && W.cpu_got == data && W.cpu_got_high == (i & 077u), "RAM read: wrong word");
        if (W.cpu_t_bdry - W.cpu_t_start > t->read) t->read = W.cpu_t_bdry - W.cpu_t_start;
        if (W.m_answer_setup < t->setup) t->setup = W.m_answer_setup;

        /* another card's memory, quick or slow: hands off, whatever came before
         * it. A slow one is still running when we have its address. */
        W.d_other = (i & 2u) ? NS(150) : NS(4000);
        NEED(mem_cycle((i & 1u) ? CPU_MEM_READ : CPU_MEM_WRITE, foreign[i % 7u], 0x1111u, true, gap) &&
             ((i & 1u) == 0u || W.cpu_got == W.other_code),
             "foreign memory: the cycle did not complete");
        NEED(W.loki_bdry_falls == 0 && W.loki_binput_falls == 0 && D.mem_reads == reads && D.mem_writes == writes,
             "foreign memory: LOKI touched the bus or its RAM");
        W.d_other = NS(150);
        if ((i % 3u) == 0u)             /* several of them at full speed, ours right after */
        {
            NEED(mem_cycle(CPU_MEM_READ, 0100u, 0u, true, NS(20)) &&
                 mem_cycle(CPU_MEM_WRITE, 0101u, 5u, true, NS(20)) &&
                 mem_cycle(CPU_MEM_READ, 0102u, 0u, true, NS(20)), "foreign memory: a row of cycles");
        }
        if ((i % 4u) == 1u)
            NEED(cpu_cycle(CPU_IOX_READ, DEV_READ_ADDR, 0u, false) && W.cpu_got == D.read_value,
                 "a register read between memory cycles: wrong");
        if ((i % 4u) == 2u)
        {
            /* an address that is ours in memory, on an IOX: not ours */
            W.d_other = NS(4000);
            NEED(cpu_cycle(CPU_IOX_WRITE, MEM_START & 0xFFFFFFu, 0x2222u, true) && W.loki_bdry_falls == 0 &&
                 D.mem_writes == writes, "an IOX to a RAM address was taken for a memory cycle");
            W.d_other = NS(150);
        }
        if ((i % 8u) == 3u)
        {
            irq_raise(12u);
            NEED(wait_mask(0x04u), "interrupt between memory cycles: BINT12 did not go low");
            NEED(mem_cycle(CPU_MEM_READ, addr, 0u, false, NS(20)) && W.cpu_got == data, "RAM read with a line low: wrong");
            reads++;
            NEED(cpu_cycle(CPU_IDENT, k_level_code[2], 0u, false) && W.cpu_got == IDENT_CODE(12u),
                 "IDENT between memory cycles: not answered");
        }
        if ((i % 4u) == 3u)
        {
            /* our own DMA word waits for its grant while the CPU uses our RAM */
            const bool wr = (i & 4u) != 0u;

            W.mem_word = (uint16_t)(0x6000u + i);
            dma_begin(0123456u + i, wr, (uint16_t)(0x3300u + i));
            NEED(wait_breq(), "DMA + RAM read: BREQ did not go out");
            NEED(mem_cycle(CPU_MEM_READ, addr, 0u, false, 0) && W.cpu_got == data, "DMA + RAM read: the read is wrong");
            reads++;
            r = dma_finish(20000u);
            NEED(r.done && !r.berror && W.mem_addr == 0123456u + i && W.mem_write == wr &&
                 (wr ? (W.mem_data == 0x3300u + i) : (r.rdata == W.mem_word)), "DMA + RAM read: the DMA word is wrong");
        }
    }

    run_cycles(6u * g_poll_period + 100u);
    nd_bus_pio_get_stats(&st);
    NEED(all_idle(), "something of ours is left on the bus");
    NEED(W.violations == 0, "a rule was broken");
    NEED(S.error == NULL, "the simulator stopped");
    NEED(no_recovery(), "the driver had to restart the engine");
    NEED(st.mem_reads == (uint32_t)reads && st.mem_writes == (uint32_t)writes, "the driver's counts are wrong");
    return ok;
}

static void test_memory(void)
{
    static const unsigned periods[]   = { 8u, 30u, 300u };
    static const unsigned latencies[] = { 1u, 20u, IRQ_LATENCY, 150u, 300u };
    unsigned p, l;
    uint32_t seed;

    for (l = 0u; l < sizeof latencies / sizeof latencies[0]; l++)
    {
        mem_tally t = { 0, 0, NS(1000000) };
        int bad = 0;

        for (p = 0u; p < sizeof periods / sizeof periods[0]; p++)
            for (seed = 1u; seed <= 12u; seed++)
            {
                const corner c = (seed == 1u) ? CORNER_MIN : (seed == 2u) ? CORNER_TYP :
                                 (seed == 3u) ? CORNER_MAX : CORNER_RANDOM;

                g_poll_period = periods[p];
                g_irq_latency = latencies[l];
                if (!mem_scenario(c, seed, &t))
                    bad++;
            }
        printf("  own RAM, interrupt after %4.2f us: BAPR low -> BDRY low, worst read %.0f ns, write %.0f ns; "
               "data on BD %.0f ns before BDRY\n", (double)latencies[l] * (double)T_CLK / 1.0e6,
               (double)t.read / 1000.0, (double)t.write / 1000.0, (double)t.setup / 1000.0);
        CHECK_EQ(bad, 0, "own RAM: reads and writes by the CPU and a DMA card, among every other kind of cycle");
        CHECK(t.read < BUS_TIMEOUT && t.write < BUS_TIMEOUT, "own RAM: every answer inside the 8 us of the bus timer");
        CHECK(t.setup >= NS(80), "own RAM: read data on BD at least 80 ns before BDRY");
    }
    g_irq_latency = IRQ_LATENCY;
}

/* ---- a cycle for another card that ends just before our grant ------------- *
 * The driver sees BIOXE~ low and has the latches read. That command may come
 * long after the cycle - even while our own DMA cycle starts, which needs
 * DBUS for itself. The PIO programs must sort that out (ndb_cgate, BUSY). */
static void test_interlock(void)
{
    static const unsigned periods[] = { 8u, 30u, 75u, 150u };
    int bad = 0, runs = 0;
    uint32_t seed = 7000u;
    unsigned p;
    ps_t gap;

    for (p = 0u; p < sizeof periods / sizeof periods[0]; p++)
        for (gap = 0; gap <= NS(700); gap += NS(5))
        {
            const uint32_t addr = 0177000u + (seed & 0777u);
            bool is_write, cpu_ok;
            word_result r;

            seed++;
            is_write = (seed & 1u) != 0u;
            g_poll_period = periods[p];
            world_reset(CORNER_RANDOM, seed, 2u + (seed & 1u), 1u + ((seed >> 1) & 1u),
                        (ps_t)(seed * 977u % (uint32_t)T_CLK));
            W.d_bcu_gap = gap;
            W.mem_word = 0x9E9Eu;
            dma_begin(addr, is_write, 0x6D6Du);
            wait_breq();
            cpu_request(CPU_IOX_WRITE, 0401u, 0x7777u, true, 0);
            cpu_ok = cpu_finish(6000u) && !W.cpu_timed_out && W.loki_bdry_falls == 0;
            r = dma_finish(20000u);
            run_cycles(60u + 2u * g_poll_period);

            runs++;
            if (!(cpu_ok && r.done && !r.berror && S.error == NULL && W.violations == 0 &&
                  W.mem_addr == addr && W.mem_cycles == 1 && W.mem_write == is_write &&
                  (is_write ? (W.mem_data == 0x6D6Du) : (r.rdata == 0x9E9Eu)) &&
                  all_idle() && no_recovery()))
            {
                bad++;
                if (bad <= 3)
                    printf("    a pass every %u cycles, grant round %.0f ns after the cycle: cpu=%d done=%d err=%d "
                           "addr=%o cyc=%d rd=%04x viol=%d (%s) sim=%s idle=%d\n",
                           g_poll_period, (double)gap / 1000.0, (int)cpu_ok, (int)r.done, (int)r.berror,
                           (unsigned)W.mem_addr, W.mem_cycles, (unsigned)r.rdata, W.violations,
                           W.violations ? W.first_violation : "-", S.error ? S.error : "-", (int)all_idle());
            }
        }
    printf("  %d runs: a cycle for another card, then our DMA round 0 to 700 ns after it\n", runs);
    CHECK_EQ(bad, 0, "interlock: the driver's late look at the latches never disturbs our own DMA cycle");

    /* The same, forced: on the RP2350 a pass can be interrupted between
     * seeing BIOXE~ low and queueing the command, so the command may reach
     * the PIO at ANY moment - before, at the start of, in the middle of our
     * DMA cycle. Put one in by hand at every such moment. */
    bad = 0;
    runs = 0;
    for (gap = 0; gap <= NS(1400); gap += NS(3))
    {
        const uint32_t addr = 0155000u + (seed & 0777u);
        bool is_write, injected = false;
        word_result r;
        ps_t t_inject = 0;
        unsigned n;

        seed++;
        is_write = (seed & 1u) != 0u;
        g_poll_period = 30u;
        world_reset(CORNER_RANDOM, seed, 2u + (seed & 1u), 1u + ((seed >> 1) & 1u),
                    (ps_t)(seed * 977u % (uint32_t)T_CLK));
        W.d_bcu_start = NS(300);
        W.mem_word = 0x5C5Cu;
        dma_begin(addr, is_write, 0x3A3Au);
        memset(&r, 0, sizeof r);
        for (n = 0u; n < 20000u && S.error == NULL; n++)
        {
            if (t_inject == 0 && W.pin[NDB_PIN_BREQ_OUT] == 0)
                t_inject = W.now + gap;             /* BMEM~ follows 300 ns after BREQ~ */
            if (!injected && t_inject != 0 && W.now >= t_inject)
            {
                /* what read_latches() queues: the mask twice, the address tag; then the token */
                ll_tx_put(NULL, NDB_SM_DBUS, 0x00A10000u | bus_mask() | ((uint32_t)bus_mask() << 8));
                ll_tx_put(NULL, NDB_SM_CGATE, 1u);
                injected = true;
            }
            tick();
            if (!r.done && g_hal->dma_poll(NULL, &r.rdata, &r.berror))
                r.done = true;
            if (r.done && injected)
                break;                              /* the latest ones come just after the cycle */
        }
        run_cycles(100u + 2u * g_poll_period);

        runs++;
        if (!(injected && r.done && !r.berror && S.error == NULL && W.violations == 0 &&
              W.mem_addr == addr && W.mem_cycles == 1 && W.mem_write == is_write &&
              (is_write ? (W.mem_data == 0x3A3Au) : (r.rdata == 0x5C5Cu)) &&
              all_idle() && no_recovery()))
        {
            bad++;
            if (bad <= 3)
                printf("    command put in %.0f ns after BREQ went out: done=%d err=%d addr=%o cyc=%d rd=%04x "
                       "viol=%d (%s) sim=%s idle=%d\n",
                       (double)gap / 1000.0, (int)r.done, (int)r.berror, (unsigned)W.mem_addr, W.mem_cycles,
                       (unsigned)r.rdata, W.violations, W.violations ? W.first_violation : "-",
                       S.error ? S.error : "-", (int)all_idle());
        }
    }
    printf("  %d runs: a latch read put in at every moment around our DMA cycle\n", runs);
    CHECK_EQ(bad, 0, "interlock: a command that arrives at any moment waits for our DMA cycle, or the cycle for it");
}

/* ---- an interrupt raised around the moment of a search --------------------- *
 * The card behind us is flagged for level 12 and the CPU searches. We raise
 * level 12 ourselves at a chosen moment before, during or after. Whatever
 * the moment: exactly one card answers, and the search is never cut short. */
static void test_ident_race(void)
{
    static const unsigned periods[] = { 8u, 30u, 150u };
    int bad = 0, ours = 0, theirs = 0, runs = 0;
    uint32_t seed = 9000u;
    unsigned p, step;

    for (p = 0u; p < sizeof periods / sizeof periods[0]; p++)
    {
        const ps_t early = (ps_t)(5u * periods[p]) * T_CLK + NS(400);

        for (step = 0u; step <= 140u; step++)
        {
            const ps_t offset = -early + (ps_t)step * ((early + NS(500)) / 140);
            bool raised = false, answered, passed, ok;
            ps_t t_cpu;
            unsigned n;

            seed++;
            g_poll_period = periods[p];
            world_reset(CORNER_RANDOM, seed, 2u + (seed & 1u), 1u + ((seed >> 1) & 1u),
                        (ps_t)(seed * 613u % (uint32_t)T_CLK));
            if (seed % 3u == 0u)
                W.d_other_ident = NS(700);      /* a slow card: the search stays at our slot for long */
            t_cpu = W.now + early + NS(100);
            cpu_request(CPU_IDENT, k_level_code[2], 0u, true, early + NS(100));
            for (n = 0u; n < 12000u && !W.cpu_done && S.error == NULL; n++)
            {
                if (!raised && W.now >= t_cpu + offset)
                {
                    irq_raise(12u);
                    raised = true;
                }
                tick();
            }
            if (!raised)
                irq_raise(12u);

            answered = W.cpu_got == IDENT_CODE(12u);
            passed   = W.cpu_got == W.other_code;
            ok = W.cpu_done && !W.cpu_timed_out && W.violations == 0 && S.error == NULL &&
                 ((answered && W.loki_bdry_falls == 1 && W.outident_falls == 0 && D.idents == 1) ||
                  (passed && W.loki_bdry_falls == 0 && D.idents == 0));
            if (ok && answered)
                ours++;
            if (ok && passed)
            {
                /* our request is still there: the next search finds it */
                theirs++;
                ok = wait_mask(0x04u) && wait_chain(true) &&
                     cpu_cycle(CPU_IDENT, k_level_code[2], 0u, false) && W.cpu_got == IDENT_CODE(12u) &&
                     W.violations == 0;
            }
            runs++;
            if (!ok)
            {
                bad++;
                if (bad <= 3)
                    printf("    a pass every %u cycles, raised %+.0f ns from the search: done=%d timeout=%d got=%o "
                           "bdry=%d outident=%d idents=%d viol=%d (%s)\n",
                           g_poll_period, (double)offset / 1000.0, (int)W.cpu_done, (int)W.cpu_timed_out,
                           (unsigned)W.cpu_got, W.loki_bdry_falls, W.outident_falls, D.idents,
                           W.violations, W.violations ? W.first_violation : "-");
            }
        }
    }
    printf("  %d runs: we answered %d searches, the card behind us %d\n", runs, ours, theirs);
    CHECK_EQ(bad, 0, "IDENT race: one card answers, never both, never neither; no search cut short");
    CHECK(ours > 0 && theirs > 0, "IDENT race: the sweep covers both outcomes");
}

/* ---- a slow bus: the search comes long after BAPR~ -------------------------- *
 * The rule of the real cards (ND-06.016.01 p IV-2-9/IV-2-10: the interrupt
 * status is frozen at BAPR~, STOPIDENT = interrupt on the level AND the status
 * at BAPR~; the 3207 clocks a 74LS273 on the BAPR~ falling edge): the IDENT
 * chain may only change at a BAPR~ falling edge and holds until the next one.
 * Here the search reaches our slot 800 ns or 1.2 us after BAPR~ goes high -
 * far more than the 100-160 ns of the other tests - and the card behind us is
 * flagged for level 12. We raise level 12 at moments before BAPR~, inside the
 * pulse, in the gap and during the search. Checked, all through:
 *   - the chain is never blocked while BINIDENT~ is low, and changes only
 *     just after a BAPR~ edge (the late re-open of a search that stopped at
 *     us and is not ours aside);
 *   - no search is cut short;
 *   - a block C asked for before a BAPR~ edge is in place after it, one
 *     asked for after the edge waits for the next edge;
 *   - so: block asked for before the IDENT's BAPR~ -> we answer; after it ->
 *     the card behind us answers, and our request is answered by the next
 *     search. */
static void test_ident_slow_bus(void)
{
    static const unsigned periods[] = { 8u, 30u, 150u };
    static const double   gaps_ns[] = { 800.0, 1200.0 };
    int bad = 0, ours = 0, theirs = 0, runs = 0, unsure = 0;
    uint32_t seed = 31000u;
    unsigned p, gi, step;

    for (gi = 0u; gi < sizeof gaps_ns / sizeof gaps_ns[0]; gi++)
    {
        for (p = 0u; p < sizeof periods / sizeof periods[0]; p++)
        {
            const ps_t early = (ps_t)(5u * periods[p]) * T_CLK + NS(400);
            const ps_t late  = NS(100) + NS(gaps_ns[gi]) + NS(700);

            for (step = 0u; step <= 120u; step++)
            {
                ps_t offset, t_bapr;
                bool raised = false, answered, passed, ok;
                unsigned n;

                seed++;
                g_poll_period = periods[p];
                world_reset(CORNER_RANDOM, seed, 2u + (seed & 1u), 1u + ((seed >> 1) & 1u),
                            (ps_t)(seed * 613u % (uint32_t)T_CLK));
                W.d_ident_gap = NS(gaps_ns[gi]);
                W.chain_checks = true;
                if (seed % 3u == 0u)
                    W.d_other_ident = NS(700);      /* a slow card: the search stays long */
                /* from well before BAPR~ to well into the search, plus a random part */
                offset = -early + (ps_t)step * ((early + late) / 120) + (ps_t)(rng_next() % 20000u) - NS(10);
                cpu_request(CPU_IDENT, k_level_code[2], 0u, true, early + NS(100));
                t_bapr = W.now + early + NS(100) + W.d_cpu_asetup;
                for (n = 0u; n < 20000u && !W.cpu_done && S.error == NULL; n++)
                {
                    if (!raised && W.now >= t_bapr + offset)
                    {
                        irq_raise(12u);
                        raised = true;
                    }
                    tick();
                }
                if (!raised)
                    irq_raise(12u);

                answered = W.cpu_got == IDENT_CODE(12u);
                passed   = W.cpu_got == W.other_code;
                ok = W.cpu_done && !W.cpu_timed_out && W.violations == 0 && S.error == NULL &&
                     ((answered && W.loki_bdry_falls == 1 && W.outident_falls == 0 && D.idents == 1) ||
                      (passed && W.loki_bdry_falls == 0 && D.idents == 0));
                /* who answers follows from what C had asked for at the BAPR~ edge */
                if (ok && W.ident_expect == 1 && !answered)
                    ok = false;
                if (ok && W.ident_expect == 0 && !passed)
                    ok = false;
                if (W.ident_expect < 0)
                    unsure++;
                if (ok && answered)
                    ours++;
                if (ok && passed)
                {
                    /* our request is still there: the next (slow) search finds it */
                    theirs++;
                    run_cycles(200u + 3u * g_poll_period);
                    ok = wait_mask(0x04u) &&
                         cpu_cycle(CPU_IDENT, k_level_code[2], 0u, false) && W.cpu_got == IDENT_CODE(12u) &&
                         W.ident_expect == 1 && W.violations == 0;
                }
                runs++;
                if (!ok)
                {
                    bad++;
                    if (bad <= 4)
                        printf("    gap %.0f ns, a pass every %u cycles, raised %+.0f ns from BAPR: done=%d timeout=%d "
                               "got=%o expect=%d bdry=%d outident=%d idents=%d viol=%d (%s)\n",
                               gaps_ns[gi], g_poll_period, (double)offset / 1000.0, (int)W.cpu_done,
                               (int)W.cpu_timed_out, (unsigned)W.cpu_got, W.ident_expect, W.loki_bdry_falls,
                               W.outident_falls, D.idents, W.violations, W.violations ? W.first_violation : "-");
                }
            }
        }
    }
    printf("  %d runs on a slow bus (search 0.8 / 1.2 us after BAPR): we answered %d, the card behind us %d, "
           "%d raised too close to the edge to call\n", runs, ours, theirs, unsure);
    CHECK_EQ(bad, 0, "slow bus: the IDENT chain changes only at a BAPR edge; no search cut; "
                     "a block asked for before the edge counts at that edge, one after it at the next");
    CHECK(ours > 0 && theirs > 0, "slow bus: the sweep covers both outcomes");
}

/* ---- the bus loop far too slow: the CPU gives up on us ---------------------- *
 * One pass every 4 us cannot answer a write inside 8 us (it takes three
 * passes). The CPU ends the cycle itself. Whatever state that leaves the
 * driver in, it must get everything of ours off the bus and work again. */
static void test_cpu_gives_up(void)
{
    int bad = 0, timeouts = 0, late_writes = 0, restarts = 0;
    uint32_t seed;

    for (seed = 1u; seed <= 24u; seed++)
    {
        const bool is_write = (seed & 1u) != 0u;
        nd_bus_pio_stats st;
        bool ok;

        /* An interrupt that takes 4 us (nothing on core 1 may hold it up that
         * long). The pace of the bus task does not matter: see test_slave. */
        g_poll_period = 600u;
        world_reset(CORNER_RANDOM, seed, 2u, 1u, (ps_t)(seed * 409u % (uint32_t)T_CLK));
        g_irq_latency = 600u;
        cpu_request(is_write ? CPU_IOX_WRITE : CPU_IOX_READ, is_write ? DEV_WRITE_ADDR : DEV_READ_ADDR,
                    0x4242u, false, NS(20) + (ps_t)seed * NS(170));
        cpu_finish(9000u);
        if (W.cpu_timed_out)
            timeouts++;
        run_cycles(40u * 600u);              /* time for the driver to sort itself out */
        if (is_write && W.cpu_timed_out && D.writes != 0)
            late_writes++;
        nd_bus_pio_get_stats(&st);
        restarts += (int)st.script_aborts;
        ok = W.cpu_done && all_idle();

        /* at a normal pace the next cycle is answered */
        g_poll_period = 30u;
        g_irq_latency = IRQ_LATENCY;
        W.violations = 0;
        D.read_value = 0x2468u;
        ok = ok && cpu_cycle(CPU_IOX_READ, DEV_READ_ADDR, 0u, false) && W.cpu_got == 0x2468u;
        run_cycles(200u);
        ok = ok && W.violations == 0 && all_idle() && S.error == NULL;
        if (!ok)
        {
            bad++;
            if (bad <= 3)
                printf("    seed %u (%s): done=%d timeout=%d idle=%d got=%04x viol=%d (%s)\n", (unsigned)seed,
                       is_write ? "write" : "read", (int)W.cpu_done, (int)W.cpu_timed_out, (int)all_idle(),
                       (unsigned)W.cpu_got, W.violations, W.violations ? W.first_violation : "-");
        }
    }
    printf("  an interrupt that takes 4 us: the CPU gave up on %d of 24 cycles; the engine was restarted %d times\n",
           timeouts, restarts);
    CHECK(timeouts >= 12, "too slow: the CPU's timer does run out (every write, at this pace)");
    CHECK_EQ(late_writes, 0, "too slow: a write the CPU gave up on is not done to the device");
    CHECK_EQ(bad, 0, "too slow: afterwards nothing of ours is on the bus and the next cycle is answered");

    /* Two cases with the interrupts placed on purpose: a step comes one
     * latency after its cause. */
    {
        static const struct { unsigned latency; bool is_write; const char *what; } cases[2] = {
            /* steps at 3, 6 and 9 us: the address is read in time, the data word
             * is looked at after the CPU gave up */
            { 450u, true,  "too slow: a write given up on between its address and its data touches nothing" },
            /* steps at 4.7 and 9.3 us: even the address comes back too late */
            { 700u, false, "too slow: a read given up on before its address was seen touches nothing" }
        };
        unsigned k;

        for (k = 0u; k < 2u; k++)
        {
            nd_bus_pio_stats st;

            g_poll_period = 300u;
            world_reset(CORNER_TYP, 31u + k, 2u, 1u, 777);
            g_irq_latency = cases[k].latency;
            cpu_request(cases[k].is_write ? CPU_IOX_WRITE : CPU_IOX_READ,
                        cases[k].is_write ? DEV_WRITE_ADDR : DEV_READ_ADDR, 0x4242u, false, NS(20));
            cpu_finish(9000u);
            run_cycles(6u * cases[k].latency);
            g_irq_latency = IRQ_LATENCY;
            nd_bus_pio_get_stats(&st);
            CHECK(W.cpu_timed_out && W.cpu_done && D.reads == 0 && D.writes == 0 &&
                  W.loki_bdry_falls == 0 && W.loki_binput_falls == 0 && W.violations == 0 &&
                  all_idle() && st.stale_cycles >= 1u && no_recovery(),
                  cases[k].what);
        }
    }
}

/* ---- a DMA word asked for in the middle of a CPU cycle to us --------------- *
 * The device may start a transfer at any moment. BREQ~ may go out while the
 * CPU's cycle runs; the cycle's answer must still come first and be right,
 * and the DMA word after it. */
static void test_dma_during_cycle(void)
{
    static const unsigned periods[] = { 8u, 30u, 150u };
    int bad = 0, runs = 0;
    uint32_t seed = 12000u;
    unsigned p, kind;
    ps_t when;

    for (p = 0u; p < sizeof periods / sizeof periods[0]; p++)
        for (kind = 0u; kind < 3u; kind++)
            for (when = 0; when <= NS(1200) + (ps_t)(3u * periods[p]) * T_CLK; when += NS(23))
            {
                const uint32_t addr = 0166000u + (seed & 0777u);
                bool started = false, cpu_ok, is_write;
                word_result r;
                ps_t t_cpu;
                unsigned n;

                seed++;
                is_write = (seed & 1u) != 0u;
                g_poll_period = periods[p];
                world_reset(CORNER_RANDOM, seed, 2u + (seed & 1u), 1u + ((seed >> 1) & 1u),
                            (ps_t)(seed * 313u % (uint32_t)T_CLK));
                W.mem_word = 0x4E4Eu;
                D.read_value = 0x7171u;
                if (kind == 2u)
                {
                    irq_raise(11u);
                    wait_mask(0x02u);
                    run_cycles(3u * g_poll_period);
                }
                t_cpu = W.now;
                if (kind == 0u)      cpu_request(CPU_IOX_READ, DEV_READ_ADDR, 0u, false, NS(20));
                else if (kind == 1u) cpu_request(CPU_IOX_WRITE, DEV_WRITE_ADDR, 0x2B2Bu, false, NS(20));
                else                 cpu_request(CPU_IDENT, k_level_code[1], 0u, false, NS(20));
                for (n = 0u; n < 12000u && !W.cpu_done && S.error == NULL; n++)
                {
                    if (!started && W.now >= t_cpu + when)
                    {
                        dma_begin(addr, is_write, 0x1D1Du);
                        started = true;
                    }
                    tick();
                }
                if (!started)
                    dma_begin(addr, is_write, 0x1D1Du);
                cpu_ok = W.cpu_done && !W.cpu_timed_out &&
                         (kind == 0u ? (W.cpu_got == 0x7171u && D.reads == 1)
                        : kind == 1u ? (D.writes == 1 && D.w_data == 0x2B2Bu)
                                     : (W.cpu_got == IDENT_CODE(11u) && D.idents == 1));
                r = dma_finish(20000u);
                run_cycles(60u + 2u * g_poll_period);

                runs++;
                if (!(cpu_ok && r.done && !r.berror && S.error == NULL && W.violations == 0 &&
                      W.mem_addr == addr && W.mem_cycles == 1 && W.mem_write == is_write &&
                      (is_write ? (W.mem_data == 0x1D1Du) : (r.rdata == 0x4E4Eu)) &&
                      bus_mask() == 0u && all_idle() && no_recovery()))
                {
                    bad++;
                    if (bad <= 3)
                        printf("    a pass every %u cycles, %s, DMA asked for %.0f ns into it: cpu=%d got=%04x done=%d "
                               "err=%d addr=%o cyc=%d rd=%04x mask=%x viol=%d (%s)\n",
                               g_poll_period, kind == 0u ? "IOX read" : kind == 1u ? "IOX write" : "IDENT",
                               (double)when / 1000.0, (int)cpu_ok, (unsigned)W.cpu_got, (int)r.done, (int)r.berror,
                               (unsigned)W.mem_addr, W.mem_cycles, (unsigned)r.rdata, (unsigned)bus_mask(),
                               W.violations, W.violations ? W.first_violation : "-");
                }
            }
    printf("  %d runs: a DMA word asked for at every moment of an IOX read, an IOX write and an IDENT to us\n", runs);
    CHECK_EQ(bad, 0, "DMA during a cycle: the CPU's cycle is answered right, and the DMA word after it");
}

/* ---- an answer that hangs: the driver takes it back -------------------------- *
 * A read of ours, and a CPU that never gives BINACK~: the answer script
 * waits for it with BINPUT~ pulled low. After 8 us the CPU ends the cycle.
 * BINPUT~ left low would turn every later memory cycle on the bus into a
 * write, so the driver must notice (BIOXE~ high, script not ended) and take
 * everything back. */
static void test_script_abort(void)
{
    nd_bus_pio_stats st;
    unsigned n;

    g_poll_period = 30u;
    world_reset(CORNER_TYP, 21u, 2u, 1u, 555);
    W.cpu_no_binack = true;
    cpu_request(CPU_IOX_READ, DEV_READ_ADDR, 0u, false, NS(20));
    cpu_finish(1300u);
    CHECK(W.cpu_timed_out, "hung answer: the CPU's timer ran out (no BINACK was given)");
    CHECK(W.loki_binput_falls == 1 && W.loki_bdry_falls == 0, "hung answer: LOKI had pulled BINPUT and was waiting");
    for (n = 0u; n < 400u && W.line[L_BINPUT].v == 0; n++)
        tick();
    CHECK(W.line[L_BINPUT].v == 1, "hung answer: BINPUT is let go");
    CHECK((ps_t)n * T_CLK < NS(1500), "hung answer: ... within 1.5 us of the end of the cycle");
    run_cycles(400u);
    nd_bus_pio_get_stats(&st);
    CHECK_EQ(st.script_aborts, 1u, "hung answer: counted");
    CHECK(W.cpu_done && all_idle(), "hung answer: nothing of ours is left on the bus");

    /* and everything works again: a read, an interrupt, a DMA word */
    W.cpu_no_binack = false;
    W.violations = 0;
    CHECK(cpu_cycle(CPU_IOX_READ, DEV_READ_ADDR, 0u, false) && W.cpu_got == D.read_value,
          "hung answer: the next read is answered");
    irq_raise(10u);
    CHECK(wait_mask(0x01u) && W.chain_req_last == 1, "hung answer: an interrupt goes out again, the chain block asked for first");
    run_cycles(3u * g_poll_period);
    CHECK(cpu_cycle(CPU_IDENT, k_level_code[0], 0u, false) && W.cpu_got == IDENT_CODE(10u),
          "hung answer: and its search is answered");
    {
        word_result r;

        dma_begin(0111222u, true, 0x0BADu);
        r = dma_finish(6000u);
        CHECK(r.done && !r.berror && W.mem_addr == 0111222u && W.mem_data == 0x0BADu,
              "hung answer: and a DMA word goes through");
    }
    run_cycles(300u);
    CHECK(W.violations == 0 && all_idle(), "hung answer: no rule broken after the recovery");
}

/* ---- master clear (BMCL~) ------------------------------------------------------ *
 * BMCL~ resets the card's bus side, not the firmware: everything of ours off
 * the bus at once, the DMA word in flight dropped, interrupt lines released,
 * both chains open; nothing driven while BMCL~ stays low; afterwards every
 * kind of cycle works again. BMCL~ is driven by the test (the CPU's master
 * clear), not by the bus model's CPU, which keeps its own state. */
static void bmcl_pulse(ps_t from_now, ps_t width)
{
    at(W.now + from_now, EV_LINE, L_BMCL, 0u);
    at(W.now + from_now + width, EV_LINE, L_BMCL, 1u);
}

static void test_master_clear(void)
{
    nd_bus_pio_stats st;
    word_result r;
    unsigned n;
    int taken_before;

    printf("test_master_clear\n");

    /* (a) in the middle of our own DMA read, with an interrupt line low */
    g_poll_period = 30u;
    world_reset(CORNER_TYP, 31u, 2u, 1u, 777);
    irq_raise(12u);
    CHECK(wait_mask(0x04u), "BMCL: BINT12 is low before the clear");
    run_cycles(3u * g_poll_period);
    taken_before = g_mcl_taken;
    W.mem_dead = true;                       /* memory never answers: the cycle is surely ours when BMCL~ comes */
    W.bcu_timeout_on = true;                 /* the model's BCU ends its round by itself (it has no BMCL) */
    dma_begin(0200100u, false, 0u);
    while (W.t_grant < 0 && S.cycle < 40000u)
        tick();
    run_cycles(2u * g_poll_period);
    CHECK(W.line[L_BAPR].v == 0 || W.line[L_BDAP].v == 0 || W.bd_ours,
          "BMCL: our DMA cycle is on the bus when BMCL comes");
    bmcl_pulse(NS(10), NS(200));
    for (n = 0u; n < 20u * g_poll_period && !all_idle(); n++)
        tick();
    CHECK(all_idle(), "BMCL: everything of ours off the bus");
    CHECK((ps_t)n * T_CLK < NS(1000), "BMCL: ... within 1 us");
    CHECK(wait_mask(0x00u), "BMCL: interrupt line released");
    nd_bus_pio_get_stats(&st);
    CHECK_EQ(st.master_clears, 1u, "BMCL: counted once");
    CHECK_EQ(st.mcl_dma_dropped, 1u, "BMCL: the DMA word in flight was dropped");
    CHECK_EQ(g_mcl_taken - taken_before, 1, "BMCL: the bus loop is told exactly once");
    CHECK(!g_hal->dma_busy(NULL), "BMCL: the DMA hal is free again (no completion, no re-queue)");
    run_cycles(20u * g_poll_period);
    CHECK(all_idle() && W.line[L_BREQ].v == 1, "BMCL: the dropped word is not requested again");

    /* afterwards: a read, a write, an interrupt + IDENT, a DMA word. The
     * model's BCU first ends the round it was in (its 8 us timer). */
    run_cycles(1500u);
    W.mem_dead = false;
    W.bcu_timeout_on = false;
    W.violations = 0;
    run_cycles(200u);
    CHECK(cpu_cycle(CPU_IOX_READ, DEV_READ_ADDR, 0u, false) && W.cpu_got == D.read_value,
          "BMCL: an IOX read is answered afterwards");
    CHECK(cpu_cycle(CPU_IOX_WRITE, DEV_WRITE_ADDR, 0x3C3Cu, false) && D.w_data == 0x3C3Cu,
          "BMCL: an IOX write is answered afterwards");
    irq_raise(11u);
    CHECK(wait_mask(0x02u), "BMCL: an interrupt goes out again");
    run_cycles(3u * g_poll_period);
    CHECK(cpu_cycle(CPU_IDENT, k_level_code[1], 0u, false) && W.cpu_got == IDENT_CODE(11u),
          "BMCL: and its search is answered");
    dma_begin(0200200u, true, 0x5A5Au);
    r = dma_finish(6000u);
    if (!(r.done && !r.berror && W.mem_addr == 0200200u && W.mem_data == 0x5A5Au))
        printf("    DMA after BMCL: done=%d berror=%d addr=%o data=%04x cycles=%d round=%d tail=%d grant=%d breq=%d\n",
               (int)r.done, (int)r.berror, (unsigned)W.mem_addr, (unsigned)W.mem_data, W.mem_cycles,
               (int)W.bcu_round, (int)W.bus_tail, (int)(W.t_grant >= 0), W.line[L_BREQ].v);
    CHECK(r.done && !r.berror && W.mem_addr == 0200200u && W.mem_data == 0x5A5Au,
          "BMCL: a DMA word goes through afterwards");
    run_cycles(300u);
    if (W.violations != 0)
        printf("    first rule broken: %s\n", W.first_violation);
    CHECK(W.violations == 0 && all_idle(), "BMCL: no rule broken after the clear");

    /* (b) a pulse far shorter than a pass: the pad latch catches it */
    g_poll_period = 300u;                    /* one pass every 2 us */
    world_reset(CORNER_TYP, 32u, 2u, 1u, 888);
    irq_raise(10u);
    CHECK(wait_mask(0x01u), "short BMCL: BINT10 low before");
    run_cycles(3u * g_poll_period);
    taken_before = g_mcl_taken;
    bmcl_pulse(NS(100), NS(60));
    run_cycles(3u * g_poll_period);
    nd_bus_pio_get_stats(&st);
    CHECK_EQ(st.master_clears, 1u, "short BMCL: a 60 ns pulse between two passes is not lost");
    CHECK_EQ(g_mcl_taken - taken_before, 1, "short BMCL: the bus loop is told once");
    CHECK(wait_mask(0x00u) && all_idle(), "short BMCL: line released, nothing of ours on the bus");

    /* (c) BMCL~ held: nothing is driven and nothing starts until it goes */
    g_poll_period = 30u;
    world_reset(CORNER_TYP, 33u, 2u, 1u, 999);
    at(W.now + NS(10), EV_LINE, L_BMCL, 0u);
    run_cycles(4u * g_poll_period);
    CHECK(nd_bus_pio_master_clear_held(), "held BMCL: seen as held");
    irq_raise(13u);
    dma_begin(0200300u, true, 0x1234u);
    run_cycles(60u * g_poll_period);
    CHECK(bus_mask() == 0u && all_idle() && W.line[L_BREQ].v == 1,
          "held BMCL: no interrupt line, no BREQ, nothing driven while it is held");
    nd_bus_pio_get_stats(&st);
    CHECK_EQ(st.master_clears, 1u, "held BMCL: one clear for one assertion, however long");
    at(W.now + NS(10), EV_LINE, L_BMCL, 1u);
    r = dma_finish(8000u);
    CHECK(!nd_bus_pio_master_clear_held(), "held BMCL: released");
    CHECK(r.done && !r.berror && W.mem_data == 0x1234u,
          "held BMCL: a word asked for during the hold goes out after it");
    CHECK(wait_mask(0x08u), "held BMCL: an interrupt raised after the reset goes out after it");
    run_cycles(300u);
    CHECK(W.violations == 0 && no_recovery(), "held BMCL: no rule broken, nothing to recover");
}

/* test_pio_devices.c includes this file for its bus and board model and has
 * its own main(). */
#ifndef TEST_PIO_BUS_NO_MAIN
int main(void)
{
    static const unsigned periods[] = { 8u, 30u, 150u, 300u };
    slave_tally st[sizeof periods / sizeof periods[0]];
    unsigned i;

    g_hal = nd_bus_pio_dma_hal();

    test_simulator();
    test_sizes();

    tally_reset();
    test_words();
    test_burst(false);
    test_burst(true);

    printf("  DMA timing over %d words (ns):\n", g_tally.words);
    printf("    BMEM low  -> BDRY low   max %7.1f   (the bus timer allows 8000)\n", (double)g_tally.max_alloc_to_bdry / 1000.0);
    printf("    grant     -> BDRY low   max %7.1f\n", (double)g_tally.max_grant_to_bdry / 1000.0);
    printf("    grant     -> BDAP low   %7.1f .. %.1f   (LOKI's own part)\n",
           (double)g_tally.min_grant_to_bdap / 1000.0, (double)g_tally.max_grant_to_bdap / 1000.0);
    printf("    address before BAPR     min %7.1f   (checked >= 40)\n", (double)g_tally.min_addr_setup / 1000.0);
    printf("    address after BAPR fell min %7.1f   (checked >= 50)\n", (double)g_tally.min_addr_hold / 1000.0);
    printf("    BINPUT before BAPR      min %7.1f   (checked >= 20)\n", (double)g_tally.min_dir_setup / 1000.0);
    printf("    BAPR low                %7.1f .. %.1f\n",
           (double)g_tally.min_bapr_low / 1000.0, (double)g_tally.max_bapr_low / 1000.0);
    printf("    write data before BDAP  min %7.1f   (checked >= 40)\n", (double)g_tally.min_data_setup / 1000.0);
    printf("    read data taken after BDRY fell: up to %.1f  (memory must hold it that long)\n",
           (double)g_tally.max_capture_after_bdry / 1000.0);
    printf("    BDAP still low after that       min %7.1f   (checked >= 20)\n",
           (double)g_tally.min_bdap_after_capture / 1000.0);

    CHECK(g_tally.max_alloc_to_bdry < NS(1500),
          "limit: from bus allocation to BDRY in under 1.5 us, against the 8 us the bus timer allows");
    CHECK(g_tally.max_grant_to_bdap < NS(700), "limit: LOKI's own part, grant to BDAP, under 0.7 us");
    CHECK(g_tally.min_bdap_after_capture >= NS(20),
          "read: BDAP is held low at least 20 ns after the input latches took the word");

    test_foreign_rounds();
    test_dma_timeout();
    test_dma_stuck();

    for (i = 0u; i < sizeof periods / sizeof periods[0]; i++)
        test_slave(periods[i], &st[i]);
    printf("  IOX and IDENT, BAPR low -> our BDRY low, worst case (ns; the bus timer allows 8000):\n");
    printf("    one pass every      read     write     IDENT   answer on BD before BDRY   BDRY let go after strobe\n");
    for (i = 0u; i < sizeof periods / sizeof periods[0]; i++)
    {
        printf("    %4u cycles %5.2f us %7.0f  %7.0f  %7.0f   min %6.1f                 max %6.1f\n",
               st[i].period, (double)st[i].period * (double)T_CLK / 1.0e6,
               (double)st[i].max_read / 1000.0, (double)st[i].max_write / 1000.0, (double)st[i].max_ident / 1000.0,
               (double)st[i].min_setup / 1000.0, (double)st[i].max_release / 1000.0);
        CHECK(st[i].max_read < BUS_TIMEOUT && st[i].max_write < BUS_TIMEOUT && st[i].max_ident < BUS_TIMEOUT,
              "slave: every answer inside the 8 us of the bus timer");
        CHECK(st[i].min_setup >= NS(80), "slave: read data and ident code on BD at least 80 ns before BDRY");
        CHECK(st[i].max_release < NS(150), "slave: BDRY let go within 150 ns of BIOXE / BINIDENT going high");
    }

    {
        slave_tally none;

        g_dev_now = &g_dev_no_mem;
        test_slave(30u, &none);         /* the card without memory */
        g_dev_now = &g_dev;
    }
    test_memory();
    test_interlock();
    test_ident_race();
    test_ident_slow_bus();
    test_dma_during_cycle();
    test_cpu_gives_up();
    test_script_abort();
    test_master_clear();

    TD_DONE();
}
#endif /* TEST_PIO_BUS_NO_MAIN */
