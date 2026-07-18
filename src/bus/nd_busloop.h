/**************************************************************************
** ND BUS LOOP - the sample -> dispatch -> drive cycle                    **
**                                                                        **
** Phase A runs this as an ordinary core-0 FreeRTOS task over the VIRTUAL  **
** transport, so injected cycles exercise the real device cores with no    **
** pins. Phase D moves the identical loop body to bare-metal core 1; Phase  **
** E swaps the virtual transport for the gpio one. Nothing in the loop      **
** changes across those moves - only which transport it is handed.         **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef ND_BUSLOOP_H
#define ND_BUSLOOP_H

#ifdef __cplusplus
extern "C" {
#endif

/** Construct the virtual transport + device registry and start the loop task. */
void nd_busloop_start(void);

#ifdef __cplusplus
}
#endif

#endif /* ND_BUSLOOP_H */
