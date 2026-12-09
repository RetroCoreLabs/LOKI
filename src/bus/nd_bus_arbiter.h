/**************************************************************************
** ND-100 BUS OWNERSHIP ARBITER - the anti-collision interlock (portable)  **
**                                                                        **
** The card can drive the shared ND bus in TWO fundamentally different     **
** roles, and they must NEVER overlap:                                     **
**                                                                        **
**   SLAVE  - responding to a CPU-initiated cycle (IOX read data, IDENT    **
**            code, or the BDRY/BDAP/BINPUT handshake of an IOX write).     **
**   MASTER - running our own DMA cycle after a bus grant (drive the        **
**            address, then drive write-data or read the next phase).       **
**                                                                        **
** nd_bus_slave.c knows the slave protocol; nd_bus_master.c knows the       **
** master protocol; NEITHER knows the other exists. This module is the      **
** missing referee that guarantees, BY CONSTRUCTION, that at most one of    **
** them ever holds the bus - so a DMA write can't stomp an incoming IOX,    **
** and answering an IOX can't corrupt a DMA transfer.                       **
**                                                                        **
** THE SAFETY PROPERTY (the whole point):                                  **
**   The BD transceiver enable (/BD_OE_BUS) and the bus control drivers are **
**   asserted ONLY when `owner` is SLAVE or MASTER, and ONLY for that       **
**   owner's own drive request. There is no code path that enables a drive  **
**   without an owner. In the PIO realisation this becomes a hardware       **
**   interlock: the drive SM stalls on the arbiter SM's IRQ flag, so it     **
**   physically cannot enable the 74LVT245 without the grant (see           **
**   docs/PIO-BUS-ENGINE.md (was PIO-BUS-ARBITER.md)).                                      **
**                                                                        **
** Dependency-free (stdint/stdbool only) so it is host-unit-tested as the   **
** golden model AND compiles into the core-1 bus loop unchanged.           **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef ND_BUS_ARBITER_H
#define ND_BUS_ARBITER_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Who holds the right to drive the bus this step. */
typedef enum
{
    ND_ARB_NONE   = 0,
    ND_ARB_SLAVE  = 1,
    ND_ARB_MASTER = 2
} nd_arb_owner;

/** Ownership state. MASTER is entered "armed" the moment the DMA engine wants
 *  the bus; the actual grant/daisy handshake is nd_bus_master's job - the
 *  arbiter only guarantees the slave side is locked out for the whole time. */
typedef enum
{
    ND_ARB_STATE_IDLE   = 0,
    ND_ARB_STATE_SLAVE  = 1,
    ND_ARB_STATE_MASTER = 2
} nd_arb_state;

/** What the two client FSMs want this step, plus the bus events the arbiter
 *  needs. All booleans are "true = happening now" (already de-inverted by the
 *  layer that samples the pins - this module is pure policy). */
typedef struct nd_arb_in
{
    /* --- SLAVE side (from nd_bus_slave) --- */
    bool slave_active;      /* a CPU cycle addressed at us is in progress        */
    bool slave_drive_bd;    /* slave wants the BD transceiver on (read/ident)    */
    bool slave_drive_ctrl;  /* slave wants to drive a control line (BDRY/BDAP..) */

    /* --- MASTER side (from nd_bus_master / the DMA engine) --- */
    bool master_want_bus;   /* the DMA engine has a word to move                 */
    bool master_active;     /* the master FSM is mid-cycle (post-grant running)  */
    bool master_drive_bd;   /* master wants the BD transceiver on (addr/data-out)*/
    bool master_drive_ctrl; /* master wants to drive a control line (BAPR/BDAP..)*/

    /* --- bus events / orthogonal --- */
    bool bapr_fall_at_us;   /* an incoming address strobe we would claim - used  *
                             * only to FLAG an IOX that arrives while we master  */
    bool int_pending;       /* an interrupt wants asserting (separate wires -    *
                             * NEVER gated by ownership; passed through)         */
} nd_arb_in;

/** The single resolved decision. Exactly one owner; drives gated to it. */
typedef struct nd_arb_out
{
    nd_arb_state state;
    nd_arb_owner owner;             /* who holds the bus this step (or NONE)     */

    bool master_go;                 /* arbiter PERMITS the DMA master to run/req */
    bool bd_oe_enable;              /* /BD_OE_BUS: BD 74LVT245 enabled this step */
    bool ctrl_drive_enable;         /* a bus control line may be driven this step*/

    bool int_drive;                 /* interrupt asserted (ungated passthrough)  */
    bool anomaly_missed_iox;        /* an IOX addressed at us hit while we were   *
                                     * bus master - it could not be answered     */
} nd_arb_out;

typedef struct nd_bus_arbiter
{
    nd_arb_state state;
} nd_bus_arbiter;

/** One-time init to IDLE. */
void nd_bus_arbiter_init(nd_bus_arbiter *a);

/** Advance one step: update ownership, then gate every drive to the owner.
 *  Call once per bus-loop iteration, AFTER sampling the slave/master intents. */
void nd_bus_arbiter_step(nd_bus_arbiter *a, const nd_arb_in *in, nd_arb_out *out);

/** Cheap self-check of the safety property for one output (used in tests and
 *  can be asserted on hardware): a BD enable must have a real owner. */
bool nd_bus_arbiter_invariant_ok(const nd_arb_out *out);

#ifdef __cplusplus
}
#endif

#endif /* ND_BUS_ARBITER_H */
