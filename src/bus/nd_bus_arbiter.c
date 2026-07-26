/**************************************************************************
** ND-100 BUS OWNERSHIP ARBITER - see nd_bus_arbiter.h.                    **
**                                                                        **
** The logic is deliberately tiny and branch-obvious: the whole value is   **
** that the drive enables are computed in ONE place, gated on the owner,    **
** so no client can ever assert /BD_OE_BUS out of turn. Do not "optimise"   **
** by letting a client set a drive flag directly - that reintroduces the    **
** collision this module exists to make impossible.                        **
**                                                                        **
** Priority rule (documented, tested): when the bus is IDLE and both a      **
** slave cycle and a DMA request appear, the SLAVE wins - answering the CPU **
** is never deferred behind our own DMA. The DMA request simply waits one   **
** more cycle. Once we are MASTER, a late IOX addressed at us cannot be     **
** answered (we hold the bus); that is FLAGGED (anomaly_missed_iox) rather  **
** than silently driving into a collision. See the PIO plan for how the     **
** real grant timing keeps that window vanishingly small.                  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include "nd_bus_arbiter.h"

void nd_bus_arbiter_init(nd_bus_arbiter *a)
{
    a->state = ND_ARB_STATE_IDLE;
}

void nd_bus_arbiter_step(nd_bus_arbiter *a, const nd_arb_in *in, nd_arb_out *out)
{
    /* --- 1. advance the ownership state machine ------------------------- *
     * Transitions are level-based (the client "active" flags are the truth
     * of whether a cycle is in flight); no edge history is needed here. */
    switch (a->state)
    {
    case ND_ARB_STATE_IDLE:
        if (in->slave_active)
            a->state = ND_ARB_STATE_SLAVE;         /* SLAVE has priority (see banner) */
        else if (in->master_want_bus)
            a->state = ND_ARB_STATE_MASTER;        /* "armed" - grant handled by master */
        break;

    case ND_ARB_STATE_SLAVE:
        if (!in->slave_active)
            a->state = ND_ARB_STATE_IDLE;          /* cycle done -> release */
        break;

    case ND_ARB_STATE_MASTER:
        /* Hold mastership until the engine is both idle AND no longer wants
         * the bus - so a retry gap between granted words does not drop us
         * back to IDLE and let a slave cycle slip in mid-transfer. */
        if (!in->master_active && !in->master_want_bus)
            a->state = ND_ARB_STATE_IDLE;
        break;

    default:
        a->state = ND_ARB_STATE_IDLE;
        break;
    }

    /* --- 2. gate every drive to the current owner ---------------------- *
     * This is the safety kernel: drives are enabled ONLY inside the SLAVE /
     * MASTER arms, and ONLY for that owner's own request. */
    out->state              = a->state;
    out->owner              = ND_ARB_NONE;
    out->master_go          = false;
    out->bd_oe_enable       = false;
    out->ctrl_drive_enable  = false;
    out->anomaly_missed_iox = false;

    switch (a->state)
    {
    case ND_ARB_STATE_SLAVE:
        out->owner             = ND_ARB_SLAVE;
        out->bd_oe_enable      = in->slave_drive_bd;
        /* Driving BD implies the matching control lines (BDAP/BDRY) go too. */
        out->ctrl_drive_enable = in->slave_drive_ctrl || in->slave_drive_bd;
        break;

    case ND_ARB_STATE_MASTER:
        out->owner             = ND_ARB_MASTER;
        out->master_go         = true;             /* the master may run/request */
        out->bd_oe_enable      = in->master_drive_bd;
        out->ctrl_drive_enable = in->master_drive_ctrl || in->master_drive_bd;
        /* A CPU IOX addressed at us during our master cycle cannot be served. */
        if (in->bapr_fall_at_us)
            out->anomaly_missed_iox = true;
        break;

    case ND_ARB_STATE_IDLE:
    default:
        break;                                     /* NONE owns - nothing driven */
    }

    /* --- 3. interrupts are orthogonal ---------------------------------- *
     * BINT lines are their own open-drain wires; they never touch the BD
     * transceiver, so ownership does not gate them. Pass straight through. */
    out->int_drive = in->int_pending;
}

bool nd_bus_arbiter_invariant_ok(const nd_arb_out *out)
{
    /* The BD transceiver may only be enabled when a real owner holds it. */
    if (out->bd_oe_enable && out->owner == ND_ARB_NONE)
        return false;
    /* master_go must never coincide with the SLAVE arm (would mean both the
     * slave response and the DMA engine believe they may run). */
    if (out->master_go && out->owner == ND_ARB_SLAVE)
        return false;
    return true;
}
