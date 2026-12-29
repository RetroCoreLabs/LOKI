/**************************************************************************
** ND BUS VIRTUAL BACKEND - inject bus cycles from the console            **
**                                                                        **
** Implements nd_bus_transport with NO pins: sample() hands the bus loop   **
** cycles that the console injected (the reverse channel), and drive()      **
** folds each device response into the debug logger so /log.txt + dash     **
** show the full round-trip. This is what lets a UART command validate the  **
** whole decode -> device -> response path before physical pins exist.     **
**                                                                        **
** Supersedes the cosmetic dbg_bus_sim_exec: instead of faking events, the **
** injected cycle drives the REAL device core and we log what it actually  **
** did.                                                                    **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef ND_BUS_VIRTUAL_H
#define ND_BUS_VIRTUAL_H

#include "nd_bus_transport.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Create the inject queue. Call once before the bus loop starts. */
void nd_bus_virtual_init(void);

/** Push one cycle for the bus loop to sample. @return false if the queue is
 *  full (the caller should report the drop). Safe from the console task. */
bool nd_bus_virtual_inject(const bus_cycle *c);

/** Keep the virtual bus to the calling task (true), or give it back (false).
 *  Meanwhile nd_bus_virtual_inject() from any other task answers false.
 *  @return false when another task has it. */
bool nd_bus_virtual_claim(bool take);

/** One cycle and its answer, as a program on the ND-100 sees it: waits until the
 *  bus loop has done this cycle and every one before it. Only by the task that
 *  has claimed the bus. @return false after 100 ms without an
 *  answer, *r is then empty. */
bool nd_bus_virtual_cycle(const bus_cycle *c, bus_response *r);

/** The transport vtable (sample/drive) for the bus loop to run. */
const nd_bus_transport *nd_bus_virtual_get(void);

/** Diagnostic: number of injected cycles still pending in the queue. */
unsigned nd_bus_virtual_level(void);

#ifdef __cplusplus
}
#endif

#endif /* ND_BUS_VIRTUAL_H */
