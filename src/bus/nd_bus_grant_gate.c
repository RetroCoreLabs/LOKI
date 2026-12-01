/**************************************************************************
** ND-100 DMA GRANT CHAIN GATE - see nd_bus_grant_gate.h for the rules.    **
**                                                                        **
** The same structure as nd_bus_ident_gate.c: there the freeze point is    **
** BAPR~ and the token is BINIDENT~; here it is BMEM~ and INGRANT~.        **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include "nd_bus_grant_gate.h"

/* We hold the grant: it is ours and has not been passed on. The chain must
 * stay blocked for as long as this is true. */
static bool taking(const nd_bus_grant_gate *g)
{
    return g->granting && g->ours && !g->passing;
}

static void publish(const nd_bus_grant_gate *g, nd_grant_gate_out *out)
{
    out->chain_block = g->block && !g->passing;
    out->breq_n      = !g->breq_on_bus;
    out->ingrant_n   = !taking(g);
}

void nd_bus_grant_gate_init(nd_bus_grant_gate *g)
{
    /* Released (high) is the idle level of every active-low line. */
    g->prev_bmem_n    = true;
    g->prev_ingrant_n = true;

    g->block       = false;
    g->confirmed   = false;
    g->breq_on_bus = false;
    g->flagged     = false;

    g->granting = false;
    g->ours     = false;
    g->passing  = false;
}

void nd_bus_grant_gate_step(nd_bus_grant_gate *g, const nd_grant_gate_in *in,
                            nd_grant_gate_out *out)
{
    const bool bmem_fall    = (!in->bmem_n)    &&   g->prev_bmem_n;
    const bool ingrant_fall = (!in->ingrant_n) &&   g->prev_ingrant_n;
    const bool ingrant_rise = ( in->ingrant_n) && (!g->prev_ingrant_n);

    /* --- BMEM~: the freeze ------------------------------------------------ *
     * At the leading edge the bus control unit freezes who is requesting. We
     * are in this round only if our BREQ~ was already on the bus and the chain
     * block already in place - both are state from EARLIER steps. BMEM~ high
     * means no round is running. */
    if (bmem_fall)
        g->flagged = g->breq_on_bus && g->confirmed && in->chain_is_blocked;
    else if (in->bmem_n)
        g->flagged = false;

    /* --- INGRANT~ falling: the grant arrives ------------------------------ */
    if (ingrant_fall)
    {
        g->granting = true;
        g->ours     = g->flagged && in->chain_is_blocked;
        g->passing  = !g->ours;
        if (g->passing)
            g->confirmed = false;      /* the chain is about to be opened */
    }

    /* --- INGRANT~ rising: the grant is over ------------------------------- */
    if (ingrant_rise)
    {
        g->granting = false;
        g->ours     = false;
        g->passing  = false;
    }

    /* --- the chain block and the request ---------------------------------- */
    if (!in->want_breq)
    {
        /* No request: release BREQ~ at once. The chain may open again, except
         * while we hold a grant (the master drops BREQ~ when it is granted). */
        g->breq_on_bus = false;
        if (!taking(g))
        {
            g->block     = false;
            g->confirmed = false;
            g->flagged   = false;
        }
    }
    else
    {
        g->block = true;

        /* The block counts once it has been SEEN in place (it was written in
         * an earlier step) with no grant in flight. */
        if (!g->confirmed && in->chain_is_blocked &&
            in->ingrant_n && !g->granting)
        {
            g->confirmed = true;
        }

        /* Block before requesting: BREQ~ only behind a confirmed block. */
        g->breq_on_bus = g->confirmed;
    }

    g->prev_bmem_n    = in->bmem_n;
    g->prev_ingrant_n = in->ingrant_n;

    publish(g, out);
}

void nd_bus_grant_gate_declined(nd_bus_grant_gate *g, nd_grant_gate_out *out)
{
    if (taking(g))
    {
        g->passing   = true;       /* open the chain: late, but safe */
        g->confirmed = false;
    }
    publish(g, out);
}
