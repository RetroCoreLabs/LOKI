/**************************************************************************
** ND-100 IDENT CHAIN GATE - see nd_bus_ident_gate.h for the rules.        **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include "nd_bus_ident_gate.h"

uint8_t nd_bus_ident_level(uint32_t logical_address)
{
    switch (logical_address & 0xFFFFu)
    {
    case 0004u: return 10u;
    case 0011u: return 11u;
    case 0022u: return 12u;
    case 0043u: return 13u;
    default:    return 0u;
    }
}

/* Interrupt-mask bit of a level 10..13 (bit n = level 10+n). */
static uint8_t level_bit(uint8_t level)
{
    return (uint8_t)(1u << (level - 10u));
}

/* We are answering: a search that is ours and has not been passed on. The
 * chain must stay blocked for as long as this is true. */
static bool answering(const nd_bus_ident_gate *g)
{
    return g->searching && g->ours && !g->passing;
}

static void publish(const nd_bus_ident_gate *g, nd_ident_gate_out *out)
{
    out->chain_block = g->block && !g->passing;
    out->bus_mask    = g->bus_mask;
    out->ident_n     = !answering(g);
}

void nd_bus_ident_gate_init(nd_bus_ident_gate *g)
{
    /* Released (high) is the idle level of every active-low line. */
    g->prev_bapr_n    = true;
    g->prev_bioxe_n   = true;
    g->prev_inident_n = true;

    g->block      = false;
    g->confirmed  = false;
    g->bus_mask   = 0u;
    g->flag_level = 0u;

    g->searching = false;
    g->ours      = false;
    g->passing   = false;
}

void nd_bus_ident_gate_step(nd_bus_ident_gate *g, const nd_ident_gate_in *in,
                            nd_ident_gate_out *out)
{
    const bool bapr_fall    = (!in->bapr_n)    &&   g->prev_bapr_n;
    const bool bioxe_fall   = (!in->bioxe_n)   &&   g->prev_bioxe_n;
    const bool inident_fall = (!in->inident_n) &&   g->prev_inident_n;
    const bool inident_rise = ( in->inident_n) && (!g->prev_inident_n);

    /* --- BAPR~ falling: the freeze --------------------------------------- *
     * BD carries the level code. We are flagged only if that interrupt line
     * was already on the bus and the chain block already in place. Both are
     * state from EARLIER steps, so nothing decided in this step can count. */
    if (bapr_fall)
    {
        const uint8_t level =
            nd_bus_ident_level((~in->bd_out_n) & 0xFFFFFFu);

        g->flag_level = 0u;
        if (level != 0u && g->confirmed && in->chain_is_blocked &&
            (g->bus_mask & level_bit(level)) != 0u)
        {
            g->flag_level = level;
        }
    }

    /* --- BIOXE~ falling: that address cycle was an IOX, not an IDENT ------ */
    if (bioxe_fall)
        g->flag_level = 0u;

    /* --- BINIDENT~ falling: the search arrives --------------------------- */
    if (inident_fall)
    {
        g->searching = true;
        g->ours      = (g->flag_level != 0u) && in->chain_is_blocked;
        g->passing   = !g->ours;
        if (g->passing)
            g->confirmed = false;      /* the chain is about to be opened */
    }

    /* --- BINIDENT~ rising: the search is over ---------------------------- */
    if (inident_rise)
    {
        g->searching  = false;
        g->ours       = false;
        g->passing    = false;
        g->flag_level = 0u;
    }

    /* --- the chain block and the interrupt mask --------------------------- */
    if (in->want_mask == 0u)
    {
        /* Nothing to interrupt for: release every line at once. The chain may
         * open again, except in the middle of our own answer. */
        g->bus_mask = 0u;
        if (!answering(g))
        {
            g->block      = false;
            g->confirmed  = false;
            g->flag_level = 0u;
        }
    }
    else
    {
        g->block = true;

        /* Releasing a line is always allowed, at once. */
        g->bus_mask &= in->want_mask;

        /* The block counts once it has been SEEN in place (it was written in
         * an earlier step) with no address strobe and no search in flight. */
        if (!g->confirmed && in->chain_is_blocked &&
            in->bapr_n && in->inident_n && !g->searching)
        {
            g->confirmed = true;
        }

        /* Block before asserting: new lines only behind a confirmed block. */
        if (g->confirmed)
            g->bus_mask = in->want_mask;
    }

    g->prev_bapr_n    = in->bapr_n;
    g->prev_bioxe_n   = in->bioxe_n;
    g->prev_inident_n = in->inident_n;

    publish(g, out);
}

void nd_bus_ident_gate_declined(nd_bus_ident_gate *g, nd_ident_gate_out *out)
{
    if (answering(g))
    {
        g->passing   = true;       /* open the chain: late, but safe */
        g->confirmed = false;
    }
    publish(g, out);
}

void nd_bus_ident_gate_release(nd_bus_ident_gate *g, uint8_t still_wanted,
                               nd_ident_gate_out *out)
{
    g->bus_mask &= still_wanted;
    publish(g, out);
}
