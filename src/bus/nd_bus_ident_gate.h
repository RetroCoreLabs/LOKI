/**************************************************************************
** ND-100 IDENT CHAIN GATE - block or pass the interrupt search (portable) **
**                                                                        **
** The interrupt search is a daisy chain: BINIDENT~ comes in from the slot **
** nearer the CPU, BOUTIDENT~ goes on to the next slot. A card either      **
** ANSWERS the search or PASSES it on - never both. On LOKI the chain runs **
** through U14 (74AHCT125): its enable is NDB_PIN_OE_DAISY_IDENT, LOW =     **
** pass, HIGH = blocked (BOUTIDENT~ held high by its pull-up).             **
**                                                                        **
** This module decides, each bus step:                                     **
**   - whether the chain is blocked,                                       **
**   - which interrupt lines (BINT10-13) may be asserted,                  **
**   - whether a search that arrives is OURS (shown to nd_bus_slave) or    **
**     somebody else's (hidden from it and passed on).                     **
**                                                                        **
** THE RULES (ND-06.016.01 Fig. IV.2.3 and IV.2.5, text p129; see          **
** docs/BUS-INTERFACE-HW.md (was BUS-GLUE-LOGIC.md) "IDENT cycle"):                           **
**   1. Block BEFORE asserting. A BINT line is asserted only after the     **
**      chain block has been seen in place with the bus quiet.             **
**   2. Freeze at BAPR~. A search is ours only if, at the BAPR~ falling    **
**      edge that carried its level code, that BINT line was already       **
**      asserted and the chain already blocked. An interrupt raised later  **
**      waits for the next search.                                        **
**   3. Not ours -> pass it on, even if we are blocked for another level.  **
**      Opening the chain late is safe; blocking late is not.              **
**   4. While we answer, the chain stays blocked until BINIDENT~ goes high.**
**                                                                        **
** THE SAFETY PROPERTY: `ident_n` is asserted (the slave may answer) ONLY  **
** in a search for which the chain has been blocked, without a gap, since  **
** before that search's BAPR~. So LOKI can never answer a search that has  **
** also gone on to the next slot.                                         **
**                                                                        **
** WHAT IT CANNOT DO: the caller writes the pin. Raising the block while a  **
** search pulse is passing through U14 cuts that pulse short for the cards  **
** behind us, so the caller must check BINIDENT~ immediately before it     **
** raises the pin. The time between that check and the write is the        **
** window that remains (bit-bang: tens of ns; a PIO version: about 15 ns). **
**                                                                        **
** Dependency-free (stdint/stdbool only): host-tested, and compiled into   **
** the bus loop unchanged. Signal convention as in nd_bus_slave.h: *_n is  **
** the wire level, true = released/high, false = asserted/low.             **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef ND_BUS_IDENT_GATE_H
#define ND_BUS_IDENT_GATE_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** What the caller sampled this step. */
typedef struct nd_ident_gate_in
{
    bool     bapr_n;            /* BAPR~  wire level                             */
    bool     bioxe_n;           /* BIOXE~ wire level                             */
    bool     inident_n;         /* BINIDENT~ wire level, as it arrives at LOKI   */
    uint32_t bd_out_n;          /* BD 0-23 raw (active low); used only on the    *
                                 * BAPR~ falling edge, where it is the level code*/
    uint8_t  want_mask;         /* interrupt lines the firmware wants asserted:  *
                                 * bit n = BINT(10+n)                            */
    bool     chain_is_blocked;  /* level of the chain pin WHEN THE INPUTS ABOVE  *
                                 * WERE SAMPLED: true = blocked. It must be what *
                                 * was written in an EARLIER step.               */
} nd_ident_gate_in;

/** What the caller must apply after this step. */
typedef struct nd_ident_gate_out
{
    bool    chain_block;        /* true = block the chain, false = pass. Raise   *
                                 * the pin only while BINIDENT~ is high; if it   *
                                 * is low, leave the pin and try next step.      */
    uint8_t bus_mask;           /* interrupt mask to hold on BINT10-13 now       */
    bool    ident_n;            /* BINIDENT~ as nd_bus_slave may see it: asserted *
                                 * (false) only for a search that is ours        */
} nd_ident_gate_out;

typedef struct nd_bus_ident_gate
{
    bool    prev_bapr_n;
    bool    prev_bioxe_n;
    bool    prev_inident_n;

    bool    block;              /* we want the chain blocked                     */
    bool    confirmed;          /* the block was seen in place with BAPR~ and    *
                                 * BINIDENT~ both high, and not opened since     */
    uint8_t bus_mask;           /* interrupt lines currently allowed on the bus  */
    uint8_t flag_level;         /* 10..13 = flagged at the last BAPR~, 0 = not   */

    bool    searching;          /* BINIDENT~ is low                              */
    bool    ours;               /* this search was flagged for us                */
    bool    passing;            /* this search is passed on (chain opened)       */
} nd_bus_ident_gate;

/** One-time init: chain passing, no interrupt asserted. */
void nd_bus_ident_gate_init(nd_bus_ident_gate *g);

/** Advance one step. Call once per bus-loop iteration, BEFORE nd_bus_slave_step,
 *  and feed out->ident_n to the slave in place of the raw BINIDENT~. */
void nd_bus_ident_gate_step(nd_bus_ident_gate *g, const nd_ident_gate_in *in,
                            nd_ident_gate_out *out);

/** The slave was shown a search (out->ident_n asserted) but no device had an
 *  ident code for it: pass the search on. Updates `out`: the chain opens and
 *  ident_n is released, so the slave sees its search end and the safety
 *  property above still holds. Call it after nd_bus_slave_step; harmless to
 *  repeat. */
void nd_bus_ident_gate_declined(nd_bus_ident_gate *g, nd_ident_gate_out *out);

/** Release, at once, every interrupt line that is not in `still_wanted`
 *  (bit n = BINT(10+n)), and update `out`. For the step in which an IDENT is
 *  answered: the device that answered has dropped its request, and its line
 *  must go with the answer, not a step later - unless another device still
 *  wants it. It only ever RELEASES lines; the chain block is not touched, so
 *  an answer in progress stays behind a blocked chain. Feed the same mask as
 *  want_mask from the next step on, or the line is asserted again. */
void nd_bus_ident_gate_release(nd_bus_ident_gate *g, uint8_t still_wanted,
                               nd_ident_gate_out *out);

/** Decode the level code the CPU puts on BD in an IDENT address cycle
 *  (logical value, already de-inverted): 004, 011, 022, 043 octal -> 10, 11,
 *  12, 13. Anything else -> 0. Same table as nd_bus_slave.c. */
uint8_t nd_bus_ident_level(uint32_t logical_address);

#ifdef __cplusplus
}
#endif

#endif /* ND_BUS_IDENT_GATE_H */
