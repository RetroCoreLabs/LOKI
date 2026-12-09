/**************************************************************************
** ND-100 DMA GRANT CHAIN GATE - take or pass the bus grant (portable)     **
**                                                                        **
** The DMA grant is a daisy chain like the interrupt search: INGRANT~      **
** comes in from the slot nearer the CPU, OUTGRANT~ goes on to the next    **
** slot. A card either TAKES the grant or PASSES it on - never both. On    **
** LOKI the chain runs through U14 (74AHCT125): its enable is              **
** NDB_PIN_OE_DAISY_GRANT, LOW = pass, HIGH = blocked (OUTGRANT~ held high **
** by its pull-up).                                                       **
**                                                                        **
** This module decides, each bus step:                                     **
**   - whether the chain is blocked,                                       **
**   - whether BREQ~ may be on the bus,                                    **
**   - whether a grant that arrives is OURS (shown to nd_bus_master) or    **
**     somebody else's (hidden from it and passed on).                     **
**                                                                        **
** THE RULES (ND-06.016.01 sec V.3/V.4, Fig. V.3.1, V.4.1, V.4.2; the 3207 **
** readings; docs/BUS-INTERFACE-HW.md (was BUS-GLUE-LOGIC.md) "DMA grant **
** chain"):                                                              **
**   1. Block BEFORE requesting. BREQ~ is asserted only after the chain    **
**      block has been seen in place with no grant in flight.              **
**   2. Freeze at BMEM~. The bus control unit's BMEM~ leading edge freezes **
**      the request status: a grant is ours only if, at that edge, our     **
**      BREQ~ was already on the bus and the chain already blocked. A      **
**      request raised later waits for the next round.                     **
**   3. Not ours -> pass it on, even though we are blocked for our own     **
**      request. Opening the chain late is safe; blocking late is not.     **
**   4. Ours -> the chain stays blocked until INGRANT~ goes high (the BCU  **
**      releases it at the BDRY~ leading edge).                            **
**                                                                        **
** THE SAFETY PROPERTY: `ingrant_n` is asserted (the master may start its  **
** cycle) ONLY for a grant for which the chain has been blocked, without a **
** gap, since before that round's BMEM~ edge. So LOKI can never take a     **
** grant that has also gone on to the next slot - two bus masters at once. **
**                                                                        **
** nd_bus_master.c keeps its own freeze latch (it is a port of the RTL,    **
** where OUTGRANT~ is a combinational output). On LOKI the chain is U14    **
** and a pin, so this gate is the authority: the master's outgrant_n is    **
** not used, and the master never sees a grant this gate did not flag.     **
** The gate's flag implies the master's (BREQ~ is on the bus only after    **
** the master asked for it), so a grant shown here is always taken there.  **
**                                                                        **
** WHAT IT CANNOT DO: the caller writes the pin. Raising the block while a  **
** grant is passing through U14 cuts it short for the cards behind us, so  **
** the caller must check INGRANT~ immediately before it raises the pin.    **
** The time between that check and the write is the window that remains.   **
**                                                                        **
** Dependency-free (stdint/stdbool only). Signal convention as in          **
** nd_bus_slave.h: *_n is the wire level, true = released/high.            **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef ND_BUS_GRANT_GATE_H
#define ND_BUS_GRANT_GATE_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What the caller sampled this step. */
typedef struct nd_grant_gate_in
{
    bool bmem_n;            /* BMEM~ wire level                                  */
    bool ingrant_n;         /* INGRANT~ wire level, as it arrives at LOKI        */
    bool want_breq;         /* the DMA master wants BREQ~ asserted               */
    bool chain_is_blocked;  /* level of the chain pin WHEN THE INPUTS ABOVE WERE *
                             * SAMPLED: true = blocked. It must be what was      *
                             * written in an EARLIER step.                       */
} nd_grant_gate_in;

/** What the caller must apply after this step. */
typedef struct nd_grant_gate_out
{
    bool chain_block;       /* true = block the chain, false = pass. Raise the   *
                             * pin only while INGRANT~ is high; if it is low,    *
                             * leave the pin and try next step.                  */
    bool breq_n;            /* BREQ~ to put on the bus (false = asserted)        */
    bool ingrant_n;         /* INGRANT~ as nd_bus_master may see it: asserted    *
                             * (false) only for a grant that is ours             */
} nd_grant_gate_out;

typedef struct nd_bus_grant_gate
{
    bool prev_bmem_n;
    bool prev_ingrant_n;

    bool block;             /* we want the chain blocked                         */
    bool confirmed;         /* the block was seen in place with INGRANT~ high,   *
                             * and not opened since                              */
    bool breq_on_bus;       /* BREQ~ is asserted on the bus                      */
    bool flagged;           /* frozen in at the last BMEM~ leading edge          */

    bool granting;          /* INGRANT~ is low                                   */
    bool ours;              /* this grant was flagged for us                     */
    bool passing;           /* this grant is passed on (chain opened)            */
} nd_bus_grant_gate;

/** One-time init: chain passing, no request. */
void nd_bus_grant_gate_init(nd_bus_grant_gate *g);

/** Advance one step. Call once per bus-loop iteration, BEFORE nd_bus_master_step,
 *  and feed out->ingrant_n to the master in place of the raw INGRANT~. */
void nd_bus_grant_gate_step(nd_bus_grant_gate *g, const nd_grant_gate_in *in,
                            nd_grant_gate_out *out);

/** The master was shown a grant (out->ingrant_n asserted) but will not run a
 *  cycle (gave up, timed out): pass the grant on. Updates `out`: the chain opens
 *  and ingrant_n is released. Harmless to repeat. */
void nd_bus_grant_gate_declined(nd_bus_grant_gate *g, nd_grant_gate_out *out);

#ifdef __cplusplus
}
#endif

#endif /* ND_BUS_GRANT_GATE_H */
