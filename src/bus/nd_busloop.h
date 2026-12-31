/**************************************************************************
** ND BUS LOOP - the sample -> dispatch -> drive cycle                    **
**                                                                        **
** Phase A runs this as an ordinary core-0 FreeRTOS task over the VIRTUAL  **
** transport, so injected cycles exercise the real device cores with no    **
** pins. Phase D moves the identical loop body to a core-1-pinned SMP task  **
** (see nd_busloop.c); Phase E swaps the virtual transport for the gpio one.**
** Nothing in the loop                                                      **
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

/** Core-1 loop-iteration counter (diagnostic): read from core 0 to confirm the
 *  core-1 bus task is actually running. A value that never changes means
 *  core 1 did not launch. */
uint32_t nd_busloop_core1_heartbeat(void);

/** Count of cycles core 1 has pulled from the inject queue (diagnostic). */
uint32_t nd_busloop_core1_sampled(void);

/** Bus cycles LOKI has answered or made so far (without real pins: those of the
 *  test commands). Only for asking whether it changes: is anybody using LOKI? */
uint32_t nd_busloop_cycles(void);

/** Coarse stage code of the core-1 loop (hang locator). See nd_busloop.c. */
uint32_t nd_busloop_core1_stage(void);

/** Longest time between two polls of the real bus so far, in microseconds
 *  (0 without a real-pins backend). The PIO backend answers an IOX or IDENT
 *  in two to three passes: a pass has to stay under about 2 us. */
uint32_t nd_busloop_pass_max_us(void);

/** Print how long the passes were since the last call, and start afresh
 *  (console `buspass`; core 0). */
void nd_busloop_pass_print(void);

/** Loop stage at which the corruption guard first tripped (0 = never). */
uint32_t nd_busloop_guard_trip_stage(void);

/* Runtime toggle for the core-1 corruption guard. Off = drop the masking
 * overhead so the task-#4 race reappears for the DWT watchpoint to catch. */
void nd_busloop_guard_enable(int on);
int  nd_busloop_guard_enabled(void);

/** Free (canary-intact) words at the bottom of the core-1 stack. 0 == the stack
 *  overflowed. Compare against the stack size to get high-water usage. */
uint32_t nd_busloop_core1_stack_free_words(void);

#ifdef __cplusplus
}
#endif

#endif /* ND_BUSLOOP_H */
