/**************************************************************************
** HOST TEST - the PIO DMA engine (src/bus/nd_bus_dma.pio), timed         **
**                                                                       **
** Runs the five PIO programs exactly as pioasm assembled them, in the    **
** cycle-accurate PIO model (pio_sim.c), against a model of LOKI's board   **
** and of the ND-100 bus that keeps time in picoseconds:                   **
**                                                                       **
**   PIO pins -> pad delay -> 74LVC574A latches, 74LVT16245B BD drivers,   **
**   inverter + MOSFET strobe drivers -> the bus lines -> a bus control    **
**   unit and a memory -> 74LVC14 receivers -> PIO pins                    **
**                                                                       **
** Every chip has a delay between a minimum and a maximum (datasheet       **
** values, docs/hardware/CHIP-SELECTION.md; assumed where the table says   **
** so). A run fixes each delay: all minimum, all maximum, the middle, or   **
** a random mix. The test then CHECKS, at the bus and at each chip:        **
**   - how long the cycle takes from the grant to BDRY~ (the ND-100's bus  **
**     timer allows 8 us);                                                 **
**   - address valid before and after BAPR~, data before BDAP~, direction  **
**     before BAPR~;                                                       **
**   - set-up and hold of every latch that is clocked;                     **
**   - that BD and DBUS never have two drivers;                            **
**   - that a grant is taken or passed on, never both and never neither;   **
**   - that the read word and the written word are right.                  **
**                                                                       **
** This is a SIMULATION. It proves the programs against these models and   **
** these numbers - not against a real ND-100. What the models assume is    **
** listed in docs/design/PIO-DMA-ENGINE.md.                                **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "td_test.h"
#include "pio_sim.h"
#include "nd_bus_pins.h"

#define PICO_NO_HARDWARE 1
#include "nd_bus_dma.pio.h"

typedef int64_t ps_t;                       /* time in picoseconds */
#define NS(x)      ((ps_t)((x) * 1000.0))
#define T_CLK      ((ps_t)6667)             /* 150 MHz system clock */

/* ====================================================================== *
 *  delays                                                                 *
 * ====================================================================== */
typedef struct { double min_ns, max_ns; } span;

/* The board. Maxima from the datasheets (CHIP-SELECTION.md); minima taken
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

/* What the memory needs from a master, as checked here (targets, not ND
 * figures: ND's own 3207 gives 30-40 ns of address before BAPR~ and holds
 * the address about 70-100 ns in all). */
#define REQ_ADDR_SETUP   NS(40)     /* address valid before BAPR~ falls   */
#define REQ_ADDR_HOLD    NS(50)     /* ... and after it falls             */
#define REQ_DATA_SETUP   NS(40)     /* write data valid before BDAP~ falls */
#define REQ_DIR_SETUP    NS(20)     /* BINPUT~ settled before BAPR~ falls  */
#define REQ_LATCH_SETUP  NS(2)      /* 74LVC574A set-up and hold           */
#define REQ_LATCH_HOLD   NS(2)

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

enum { L_BAPR, L_BDAP, L_BINPUT, L_BREQ, L_BDRY, L_BERROR, L_BMEM, L_INGRANT, L_COUNT };
/* which GPIO reads which line (through a 74LVC14: pin = NOT line) */
static const int k_line_gpio[L_COUNT] = {
    NDB_PIN_BAPR_IN, NDB_PIN_BDAP_IN, NDB_PIN_BINPUT_IN, -1,
    NDB_PIN_BDRY_IN, NDB_PIN_BERROR_IN, NDB_PIN_BMEM_IN, NDB_PIN_INGRANT_IN
};

typedef struct
{
    /* fixed for one run */
    ps_t d_pad, d_cq[3], d_bd_pd, d_bd_en, d_bd_dis, d_rx[L_COUNT];
    ps_t d_on[L_COUNT], d_off[L_COUNT];
    ps_t d_u16, d_xor, d_in_en[3], d_in_dis[3], d_u14_pd, d_u14_en, d_u14_dis;
    ps_t d_bcu_start, d_bcu_grant, d_bcu_rel;
    ps_t d_mem_en, d_mem_rdy, d_mem_relrdy, d_mem_relbd;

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
    ps_t     le_int_rise_t;
    sig      capture, latch_clk;
    uint8_t  u123[3];
    bool     in_en[3];
    ps_t     latch_clk_rise_t;
    int      capture_clocks;
    /* grant chain U14 */
    bool     u14_on;
    sig      outgrant;

    /* the bus */
    sig      line[L_COUNT];
    sig      in_pad[L_COUNT];               /* the receivers' outputs */
    bool     mem_drives;
    uint32_t mem_bd;
    uint32_t bd;
    ps_t     bd_t;

    /* bus control unit */
    bool     bcu_round;                     /* BMEM~ is low for a DMA round */
    bool     bcu_start_pending;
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
    uint16_t mem_word;                      /* what a read returns */
    uint32_t mem_addr;                      /* what memory saw */
    bool     mem_write;
    uint16_t mem_data;
    int      mem_cycles;
    ps_t     addr_hold_until;
    bool     data_hold;                     /* write data must stay until BDRY~ */

    /* measurements of the last cycle */
    ps_t     t_grant, t_bapr_fall, t_bapr_rise, t_bdap_fall, t_bdap_rise, t_bdry_fall, t_capture;
    ps_t     m_addr_setup, m_addr_hold, m_data_setup, m_dir_setup;
    int      outgrant_falls;                /* in the current round */
    bool     we_drove_bapr;                 /* in the current round */
    bool     grant_lost;                    /* a foreign grant never got through */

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

/* ---- events ----------------------------------------------------------- */
enum {
    EV_PIN, EV_DBUS, EV_U789, EV_BD_OURS, EV_LINE, EV_INPAD, EV_CAPTURE, EV_LATCHCLK,
    EV_IN_EN, EV_U14, EV_OUTGRANT, EV_MEM_BD, EV_BCU_START, EV_BCU_GRANT, EV_BCU_TIMEOUT,
    EV_BCU_RELEASE, EV_FOREIGN_BDRY, EV_CPU_BEGIN, EV_CPU_END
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

static void set_line(int id, int level);

/* BD as the bus sees it: our drivers, or memory, or nobody (all high). */
static void resolve_bd(void)
{
    uint32_t v = 0xFFFFFFu;

    if (W.bd_ours && W.mem_drives)
        violation("BD driven by LOKI and by memory at the same time");
    if (W.bd_ours)
        v = ((uint32_t)W.u789[2] << 16) | ((uint32_t)W.u789[1] << 8) | W.u789[0];
    else if (W.mem_drives)
        v = W.mem_bd;

    if (v != W.bd)
    {
        if (W.now < W.addr_hold_until)
            violation("address changed on BD less than 50 ns after BAPR fell");
        if (W.data_hold)
            violation("write data changed on BD before memory answered with BDRY");
        if (W.now - W.latch_clk_rise_t < REQ_LATCH_HOLD)
            violation("BD changed inside the hold time of the input latches");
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
static void mem_on_bapr_fall(void)
{
    if (W.line[L_BMEM].v != 0)
        return;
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
    W.t_bdap_fall = W.now;
    if (W.line[L_BAPR].v == 0)
        violation("BDAP fell while BAPR was still low");
    if (W.mem_dead)
        return;
    W.mem_cycles++;
    if (W.mem_write)
    {
        W.m_data_setup = W.now - W.bd_t;
        if (W.m_data_setup < REQ_DATA_SETUP)
            violation("write data on BD less than 40 ns before BDAP fell");
        if (!W.bd_ours)
            violation("BDAP fell for a write with nothing driven on BD");
        W.mem_data  = (uint16_t)((~W.bd) & 0xFFFFu);
        W.data_hold = true;
    }
    else
    {
        at(W.now + W.d_mem_en, EV_MEM_BD, 1, ((~(uint32_t)W.mem_word) & 0xFFFFu) | 0xFF0000u);
    }
    at(W.now + W.d_mem_rdy, EV_LINE, L_BDRY, 0u);
}

static void mem_on_bdap_rise(void)
{
    if (W.mem_dead)
        return;
    at(W.now + W.d_mem_relrdy, EV_LINE, L_BDRY, 1u);
    at(W.now + W.d_mem_relbd,  EV_MEM_BD, 0, 0xFFFFFFu);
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
                at(W.now + W.d_bcu_rel, EV_BCU_RELEASE, W.bcu_round_id, 0u);
        }
        break;
    case L_INGRANT:
        if (level == 0)
            W.t_grant = W.now;
        update_outgrant();
        break;
    default:
        break;
    }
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
            if (!W.dbus_dir)
                violation("LE_INT rose while the PIO was not driving DBUS");
            if (W.now - W.dbus_t < REQ_LATCH_SETUP)
                violation("DBUS changed less than 2 ns before LE_INT rose");
            W.le_int_rise_t = W.now;
            W.u16 = W.dbus_out;
            at(W.now + W.d_u16, EV_CAPTURE, 0, (uint32_t)((W.dbus_out & NDB_INTLATCH_CAPTURE) ? 1 : 0));
        }
        if (gpio == (int)NDB_PIN_BD_OE_BUS)
            at(W.now + (lvl ? W.d_bd_dis : W.d_bd_en), EV_BD_OURS, 0, (uint32_t)!lvl);
        if (gpio == (int)NDB_PIN_BAPR_OUT)
            at(W.now + (lvl ? W.d_off[L_BAPR] : W.d_on[L_BAPR]), EV_LINE, L_BAPR, (uint32_t)lvl);
        if (gpio == (int)NDB_PIN_BDAP_OUT)
            at(W.now + (lvl ? W.d_off[L_BDAP] : W.d_on[L_BDAP]), EV_LINE, L_BDAP, (uint32_t)lvl);
        if (gpio == (int)NDB_PIN_BINPUT_OUT)
            at(W.now + (lvl ? W.d_off[L_BINPUT] : W.d_on[L_BINPUT]), EV_LINE, L_BINPUT, (uint32_t)lvl);
        if (gpio == (int)NDB_PIN_BREQ_OUT)
            at(W.now + (lvl ? W.d_off[L_BREQ] : W.d_on[L_BREQ]), EV_LINE, L_BREQ, (uint32_t)lvl);
        if (gpio == (int)NDB_PIN_BDRY_OUT && lvl == 0)
            violation("the master drove BDRY");
        if (gpio == (int)NDB_PIN_OE_DAISY_GRANT)
            at(W.now + (lvl ? W.d_u14_dis : W.d_u14_en), EV_U14, 0, (uint32_t)!lvl);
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
        if (W.bd_ours && W.line[L_INGRANT].v != 0 && !W.we_drove_bapr)
            violation("BD drivers on without a grant");
        resolve_bd();
        break;

    case EV_LINE:
        set_line(e->a, (int)e->b);
        break;

    case EV_INPAD:
        W.in_pad[e->a].v = (int)e->b;
        W.in_pad[e->a].t = W.now;
        if (e->a == L_BAPR)
            at(W.now + W.d_xor, EV_LATCHCLK, 0, (uint32_t)(W.in_pad[L_BAPR].v ^ W.capture.v));
        break;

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

    case EV_FOREIGN_BDRY:
        if (e->a == W.bcu_round_id && W.bcu_round)
        {
            set_line(L_BDRY, 0);
            at(W.now + NS(100), EV_LINE, L_BDRY, 1u);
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
        if (!W.bcu_round && (e->a != 0 || W.line[L_BREQ].v == 0))
            bcu_begin_round(e->a != 0);
        break;

    case EV_CPU_BEGIN:                  /* the CPU would start a memory cycle now */
        if (!W.cpu_busy)
            break;
        if (W.bcu_round)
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
            at(W.now + NS(5),  EV_LINE, L_BDRY, 0u);
            at(W.now + NS(55), EV_LINE, L_BDRY, 1u);
            at(W.now + NS(55), EV_LINE, L_BERROR, 1u);
        }
        break;

    default:
        break;
    }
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
 *  the PIO: three blocks, five state machines                             *
 * ====================================================================== *
 * This is what a firmware driver has to configure (sm_config_set_*). */
enum { BLK_DATA = 0, BLK_GRANT = 1, BLK_CYCLE = 2 };
enum { SM_OUT = 0, SM_IN = 1 };             /* in BLK_DATA  */
enum { SM_GRANT = 0 };                      /* in BLK_GRANT */
enum { SM_CYCLE = 0, SM_BERR = 1 };         /* in BLK_CYCLE */

#define IRQ_BERR_SEEN  0x04u                /* BLK_CYCLE flag 2 */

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
    NDB_PIN_BREQ_OUT, NDB_PIN_OE_DAISY_GRANT
};
#define N_OUT_PINS (sizeof k_out_pins / sizeof k_out_pins[0])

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

    m = pio_sim_get_sm(&S, BLK_DATA, SM_OUT);
    PROGRAM(m, ndb_dma_out);
    m->sideset_bits = 3u;  m->sideset_base = NDB_PIN_LE_OUT_0;
    m->out_base = NDB_PIN_DBUS_BASE;  m->out_count = 8u;
    m->in_base  = NDB_PIN_BAPR_IN;
    m->in_shift_right = true;

    m = pio_sim_get_sm(&S, BLK_DATA, SM_IN);
    PROGRAM(m, ndb_dma_in);
    m->sideset_bits = 1u;  m->sideset_base = NDB_PIN_LE_INT;
    m->out_base = NDB_PIN_DBUS_BASE;  m->out_count = 8u;
    m->in_base  = NDB_PIN_DBUS_BASE;
    m->set_base = NDB_PIN_OE_IN_0;    m->set_count = 3u;
    m->in_shift_right = true;

    m = pio_sim_get_sm(&S, BLK_GRANT, SM_GRANT);
    PROGRAM(m, ndb_grant);
    m->set_base = NDB_PIN_BREQ_OUT;   m->set_count = 2u;
    m->in_base  = NDB_PIN_BMEM_IN;    m->in_count = 1u;
    m->jmp_pin  = NDB_PIN_INGRANT_IN;
    m->in_shift_right = true;

    m = pio_sim_get_sm(&S, BLK_CYCLE, SM_CYCLE);
    PROGRAM(m, ndb_dma_cycle);
    m->sideset_bits = 2u;  m->sideset_opt = true;  m->sideset_base = NDB_PIN_BD_OE_BUS;
    m->out_base = NDB_PIN_BAPR_OUT;   m->out_count = 4u;
    m->in_base  = NDB_PIN_BDRY_IN;
    m->in_shift_right = true;

    m = pio_sim_get_sm(&S, BLK_CYCLE, SM_BERR);
    PROGRAM(m, ndb_berr);
    m->in_base = NDB_PIN_BERROR_IN;
    m->in_shift_right = true;

    /* pin functions and the idle levels C sets before starting */
    for (i = 0u; i < 8u; i++)
    {
        pio_sim_claim_gpio(&S, NDB_PIN_DBUS_BASE + i, BLK_DATA);
        pio_sim_preset_pin(&S, BLK_DATA, NDB_PIN_DBUS_BASE + i, false, false);
    }
    for (i = 0u; i < 3u; i++)
    {
        pio_sim_claim_gpio(&S, NDB_PIN_LE_OUT_0 + i, BLK_DATA);
        pio_sim_preset_pin(&S, BLK_DATA, NDB_PIN_LE_OUT_0 + i, false, true);
        pio_sim_claim_gpio(&S, NDB_PIN_OE_IN_0 + i, BLK_DATA);
        pio_sim_preset_pin(&S, BLK_DATA, NDB_PIN_OE_IN_0 + i, true, true);
    }
    pio_sim_claim_gpio(&S, NDB_PIN_LE_INT, BLK_DATA);
    pio_sim_preset_pin(&S, BLK_DATA, NDB_PIN_LE_INT, false, true);

    pio_sim_claim_gpio(&S, NDB_PIN_BREQ_OUT, BLK_GRANT);
    pio_sim_preset_pin(&S, BLK_GRANT, NDB_PIN_BREQ_OUT, true, true);
    pio_sim_claim_gpio(&S, NDB_PIN_OE_DAISY_GRANT, BLK_GRANT);
    pio_sim_preset_pin(&S, BLK_GRANT, NDB_PIN_OE_DAISY_GRANT, false, true);

    pio_sim_claim_gpio(&S, NDB_PIN_BD_OE_BUS, BLK_CYCLE);
    pio_sim_preset_pin(&S, BLK_CYCLE, NDB_PIN_BD_OE_BUS, true, true);
    for (i = 0u; i < 4u; i++)
    {
        pio_sim_claim_gpio(&S, NDB_PIN_BAPR_OUT + i, BLK_CYCLE);
        pio_sim_preset_pin(&S, BLK_CYCLE, NDB_PIN_BAPR_OUT + i, true, true);
    }

    pio_sim_sm_start(&S, BLK_DATA, SM_OUT);
    pio_sim_sm_start(&S, BLK_DATA, SM_IN);
    pio_sim_sm_start(&S, BLK_GRANT, SM_GRANT);
    pio_sim_sm_start(&S, BLK_CYCLE, SM_CYCLE);
    pio_sim_sm_start(&S, BLK_CYCLE, SM_BERR);
}

/* A fresh board, bus and PIO. `phase` moves the system clock against
 * everything else (0 .. T_CLK). */
static void world_reset(corner c, uint32_t seed, unsigned sync_stages, unsigned irq_latency, ps_t phase)
{
    const ps_t long_ago = -NS(1000000);
    int i;

    memset(&W, 0, sizeof W);
    g_ev_n = 0;
    g_ev_seq = 0u;
    g_corner = c;
    g_rng = seed * 2654435761u + 12345u;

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
    for (i = 0; i < L_COUNT; i++)
    {
        W.d_rx[i]  = pick(D_RX);
        W.d_on[i]  = pick(D_DRV_ON);
        W.d_off[i] = pick(D_DRV_OFF);
    }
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

    for (i = 0; i < L_COUNT; i++)
    {
        W.line[i].v = 1;
        W.line[i].t = long_ago;
        W.in_pad[i].v = 0;
        W.in_pad[i].t = long_ago;
    }
    W.outgrant.v = 1;
    W.u14_on = true;
    W.bd = 0xFFFFFFu;
    W.bd_t = long_ago;
    W.dbus_t = long_ago;
    W.le_int_rise_t = long_ago;
    W.latch_clk_rise_t = long_ago;
    for (i = 0; i < 3; i++)
        W.le_rise_t[i] = long_ago;
    W.addr_hold_until = long_ago;
    W.t_grant = W.t_bapr_fall = W.t_bapr_rise = W.t_bdap_fall = W.t_bdap_rise = W.t_bdry_fall = W.t_capture = -1;
    W.m_addr_setup = W.m_addr_hold = W.m_data_setup = W.m_dir_setup = -1;
    W.mem_word = 0xA5C3u;

    pio_setup(sync_stages, irq_latency);
    for (i = 0; i < PIO_SIM_NGPIO; i++)
    {
        W.pin[i] = pio_sim_gpio_level(&S, (unsigned)i) ? 1 : 0;
        g_prev_pin[i] = W.pin[i];
    }
    g_prev_dbus = 0u;
    g_t0 = phase;
}

/* One cycle of the system clock. */
static void tick(void)
{
    const ps_t edge = g_t0 + (ps_t)S.cycle * T_CLK;
    uint64_t pads = 0u;
    uint32_t dbus;
    unsigned i;
    int enabled = 0, which = 0, k;

    run_events_until(edge);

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

/* ---- what the C driver does for one word -------------------------------- */
#define INT_MASK  0x05u                      /* the interrupt mask held in U16 meanwhile */

static void dma_start(uint32_t addr, bool is_write, uint16_t data)
{
    const uint32_t patterns = is_write ? 0x06BABu : 0x0FFEFu;   /* see ndb_dma_cycle */

    /* the BERROR latch: back to its first instruction, flags cleared */
    pio_sim_sm_start(&S, BLK_CYCLE, SM_BERR);
    S.blk[BLK_CYCLE].irq &= (uint8_t)~0x06u;

    pio_sim_tx_put(&S, BLK_DATA, SM_OUT, (~addr) & 0xFFFFFFu);
    pio_sim_tx_put(&S, BLK_DATA, SM_OUT, is_write ? ((~(uint32_t)data) & 0xFFFFFFu) : 0xFFFFFFu);
    if (!is_write)
        pio_sim_tx_put(&S, BLK_DATA, SM_IN, (INT_MASK | NDB_INTLATCH_CAPTURE) | ((uint32_t)INT_MASK << 8));
    pio_sim_tx_put(&S, BLK_CYCLE, SM_CYCLE, patterns);
    pio_sim_tx_put(&S, BLK_GRANT, SM_GRANT, 0u);            /* last: go */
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

/* Run until the cycle state machine reports the word done (or give up). */
static word_result dma_finish(bool is_write, unsigned max_cycles)
{
    word_result r;
    uint32_t word;
    unsigned n;

    memset(&r, 0, sizeof r);
    for (n = 0u; n < max_cycles && S.error == NULL; n++)
    {
        tick();
        if (pio_sim_rx_get(&S, BLK_CYCLE, SM_CYCLE, &word))
        {
            r.done = true;
            break;
        }
    }
    run_cycles(40u);                         /* let the tail of the cycle run out */
    if (r.done && !is_write && pio_sim_rx_get(&S, BLK_DATA, SM_IN, &word))
        r.rdata = (uint16_t)((~(word >> 16)) & 0xFFFFu);
    r.berror = (S.blk[BLK_CYCLE].irq & IRQ_BERR_SEEN) != 0u;
    r.alloc_to_bdry = W.t_bdry_fall - W.bcu_round_t;
    r.grant_to_bdry = W.t_bdry_fall - W.t_grant;
    r.grant_to_bdap = W.t_bdap_fall - W.t_grant;
    return r;
}

/* Nothing of ours left anywhere. */
static bool all_idle(void)
{
    return W.pin[NDB_PIN_BAPR_OUT] == 1 && W.pin[NDB_PIN_BDAP_OUT] == 1 &&
           W.pin[NDB_PIN_BINPUT_OUT] == 1 && W.pin[NDB_PIN_BREQ_OUT] == 1 &&
           W.pin[NDB_PIN_BDRY_OUT] == 1 && W.pin[NDB_PIN_BD_OE_BUS] == 1 &&
           W.pin[NDB_PIN_OE_DAISY_GRANT] == 0 && W.pin[NDB_PIN_LE_INT] == 0 &&
           W.pin[NDB_PIN_OE_IN_0] == 1 && W.pin[NDB_PIN_OE_IN_1] == 1 && W.pin[NDB_PIN_OE_IN_2] == 1 &&
           W.pin[NDB_PIN_LE_OUT_0] == 0 && W.pin[NDB_PIN_LE_OUT_1] == 0 && W.pin[NDB_PIN_LE_OUT_2] == 0 &&
           !W.dbus_dir && !W.bd_ours && !W.in_en[0] && !W.in_en[1] && !W.in_en[2] &&
           W.capture.v == 0 && W.u14_on &&
           W.line[L_BAPR].v == 1 && W.line[L_BDAP].v == 1 && W.line[L_BINPUT].v == 1 &&
           W.line[L_BREQ].v == 1 && W.bd == 0xFFFFFFu;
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

#define KEEP_MAX(field, v) do { if ((v) > g_tally.field) g_tally.field = (v); } while (0)
#define KEEP_MIN(field, v) do { if ((v) < g_tally.field) g_tally.field = (v); } while (0)

static void tally_word(const word_result *r, bool is_write)
{
    g_tally.words++;
    KEEP_MAX(max_alloc_to_bdry, r->alloc_to_bdry);
    KEEP_MAX(max_grant_to_bdry, r->grant_to_bdry);
    KEEP_MAX(max_grant_to_bdap, r->grant_to_bdap);
    KEEP_MIN(min_grant_to_bdap, r->grant_to_bdap);
    KEEP_MIN(min_addr_setup, W.m_addr_setup);
    KEEP_MIN(min_addr_hold, W.m_addr_hold);
    KEEP_MIN(min_dir_setup, W.m_dir_setup);
    KEEP_MIN(min_bapr_low, W.t_bapr_rise - W.t_bapr_fall);
    KEEP_MAX(max_bapr_low, W.t_bapr_rise - W.t_bapr_fall);
    if (is_write)
        KEEP_MIN(min_data_setup, W.m_data_setup);
    else
    {
        KEEP_MAX(max_capture_after_bdry, W.t_capture - W.t_bdry_fall);
        KEEP_MIN(min_bdap_after_capture, W.t_bdap_rise - W.t_capture);
    }
}

/* One complete word in a fresh world. Returns true if everything held. */
static bool one_word(corner c, uint32_t seed, unsigned sync_stages, unsigned irq_latency,
                     bool is_write, uint32_t addr, uint16_t data, uint16_t mem_word)
{
    word_result r;
    bool ok;

    world_reset(c, seed, sync_stages, irq_latency, (ps_t)(seed % (uint32_t)T_CLK));
    W.mem_word = mem_word;
    run_cycles(20u + seed % 7u);
    dma_start(addr, is_write, data);
    r = dma_finish(is_write, 4000u);

    ok = r.done && S.error == NULL && W.violations == 0 && !r.berror &&
         W.mem_addr == (addr & 0xFFFFFFu) && W.mem_write == is_write &&
         (is_write ? (W.mem_data == data) : (r.rdata == mem_word)) &&
         W.mem_cycles == 1 && all_idle() &&
         (is_write ? (W.capture_clocks == 0) : (W.capture_clocks == 1 && W.u16 == INT_MASK));
    if (ok)
        tally_word(&r, is_write);
    else if (g_failures < 6)
        printf("    word failed: corner %d seed %u sync %u irq %u %s: done=%d err=%s viol=%d (%s) "
               "addr=%o data=%o rd=%o cyc=%d idle=%d cap=%d\n",
               (int)c, (unsigned)seed, sync_stages, irq_latency, is_write ? "write" : "read",
               (int)r.done, S.error ? S.error : "-", W.violations, W.first_violation,
               (unsigned)W.mem_addr, (unsigned)W.mem_data, (unsigned)r.rdata,
               W.mem_cycles, (int)all_idle(), W.capture_clocks);
    return ok;
}

/* ====================================================================== *
 *  tests                                                                   *
 * ====================================================================== */

/* ---- the simulator itself: the timing conventions the rest relies on ---- *
 * Hand-assembled words (the encodings are the ones pioasm prints for the
 * programs above). */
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
}

/* ---- programs fit the chip ---------------------------------------------- */
static void test_sizes(void)
{
    world_reset(CORNER_TYP, 1u, 2u, 1u, 0);
    CHECK(pio_sim_block_instructions(&S, BLK_DATA)  <= 32u, "size: data path fits one PIO block (32 instructions)");
    CHECK(pio_sim_block_instructions(&S, BLK_GRANT) <= 32u, "size: grant gate fits one PIO block");
    CHECK(pio_sim_block_instructions(&S, BLK_CYCLE) <= 32u, "size: cycle + BERROR latch fit one PIO block");
    printf("  instructions used: data path %u, grant %u, cycle %u (of 32 each)\n",
           pio_sim_block_instructions(&S, BLK_DATA), pio_sim_block_instructions(&S, BLK_GRANT),
           pio_sim_block_instructions(&S, BLK_CYCLE));
}

/* ---- single words over every corner -------------------------------------- */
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
    CHECK_EQ(bad, 0, "corners: every word right, every timing rule kept (all-min, typical, all-max delays)");

    for (seed = 100u; seed < 900u; seed++)
    {
        const uint32_t addr = (seed * 2654435761u) & 0xFFFFFFu;
        const uint16_t data = (uint16_t)(seed * 40503u);

        total += 2;
        if (!one_word(CORNER_RANDOM, seed, 2u + (seed & 1u), 1u + ((seed >> 1) & 1u), true, addr, data, 0u)) bad++;
        if (!one_word(CORNER_RANDOM, seed, 2u + (seed & 1u), 1u + ((seed >> 1) & 1u), false, addr, 0u, (uint16_t)~data)) bad++;
    }
    CHECK_EQ(bad, 0, "random: every word right, every timing rule kept (each delay drawn at random)");
    printf("  %d words run\n", total);
}

/* ---- several words in a row, with the CPU busy on the bus ----------------- */
static void test_burst(bool cpu_busy)
{
    int bad = 0;
    unsigned i;

    world_reset(CORNER_RANDOM, 4242u, 2u, 1u, 3210);
    W.cpu_busy = cpu_busy;
    if (cpu_busy)
        at(NS(40), EV_CPU_BEGIN, 0, 0u);
    run_cycles(60u);

    for (i = 0u; i < 12u; i++)
    {
        const bool     is_write = (i & 1u) != 0u;
        const uint32_t addr = 0100000u + i;
        const uint16_t data = (uint16_t)(0x1000u + i);
        word_result r;

        W.mem_word = (uint16_t)(0x2000u + i);
        W.mem_cycles = 0;
        W.capture_clocks = 0;
        W.t_bapr_fall = -1;
        W.m_addr_hold = -1;
        dma_start(addr, is_write, data);
        r = dma_finish(is_write, 30000u);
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
    CHECK_EQ(bad, 0, cpu_busy ? "burst: 12 words between the CPU's own memory cycles"
                              : "burst: 12 words back to back");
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
        dma_start(0200000u, (seed & 1u) != 0u, 0x5A5Au);
        r = dma_finish((seed & 1u) != 0u, 12000u);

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

/* ---- the CPU's bus timeout ------------------------------------------------ */
static void test_timeout(void)
{
    word_result r;

    /* memory never answers; the CPU ends the cycle after 8 us with BERROR~
     * and BDRY~, 50 ns each */
    world_reset(CORNER_TYP, 9u, 2u, 1u, 1111);
    W.mem_dead = true;
    W.bcu_timeout_on = true;
    run_cycles(30u);
    dma_start(0300000u, true, 0xDEADu);
    r = dma_finish(true, 3000u);
    CHECK(r.done, "timeout: the PIO cycle ends on the CPU's BDRY pulse");
    CHECK(r.berror, "timeout: the BERROR latch is set");
    CHECK(all_idle(), "timeout: everything released afterwards");
    CHECK_EQ(W.violations, 0, "timeout: no rule broken on the way");
    CHECK(r.alloc_to_bdry > NS(7900) && r.alloc_to_bdry < NS(8100), "timeout: it was the 8 us timer");

    /* and the next word, memory alive again, is clean */
    W.mem_dead = false;
    W.bcu_timeout_on = false;
    W.mem_cycles = 0;
    dma_start(0300001u, true, 0x1111u);
    r = dma_finish(true, 3000u);
    CHECK(r.done && !r.berror && W.mem_data == 0x1111u && all_idle(),
          "timeout: the word after it is clean (the latch was re-armed)");

    /* a BERROR~ from somebody else's cycle BEFORE our grant does not count */
    world_reset(CORNER_TYP, 10u, 2u, 1u, 2222);
    W.d_bcu_start = NS(1500);
    run_cycles(30u);
    dma_start(0300002u, false, 0u);
    at(W.now + NS(400), EV_LINE, L_BERROR, 0u);
    at(W.now + NS(450), EV_LINE, L_BERROR, 1u);
    r = dma_finish(false, 3000u);
    CHECK(r.done && r.rdata == 0xA5C3u, "foreign BERROR: our read completes");
    CHECK(!r.berror, "foreign BERROR: a pulse before our grant is not latched");

    /* a BERROR~ of 50 ns DURING our cycle is */
    world_reset(CORNER_TYP, 11u, 2u, 1u, 3333);
    W.d_bcu_start = NS(100);
    run_cycles(30u);
    dma_start(0300003u, false, 0u);
    while (W.t_grant < 0)
        tick();
    at(W.now + NS(200), EV_LINE, L_BERROR, 0u);
    at(W.now + NS(250), EV_LINE, L_BERROR, 1u);
    r = dma_finish(false, 3000u);
    CHECK(r.done, "own BERROR: the cycle completes");
    CHECK(r.berror, "own BERROR: a 50 ns pulse during our cycle is latched");
}

int main(void)
{
    test_simulator();
    test_sizes();

    tally_reset();
    test_words();
    test_burst(false);
    test_burst(true);

    printf("  timing over %d words (ns):\n", g_tally.words);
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
    test_timeout();

    TD_DONE();
}
