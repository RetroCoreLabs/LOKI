/**************************************************************************
** CONSOLE TASK (core 0, FreeRTOS)                                       **
**                                                                       **
** USB CDC serial console. Runs as an ordinary FreeRTOS task on core 0 - **
** it has all the slack in the world and must never be on the bus path.  **
**                                                                       **
** Structure reused from RC422Dev/src/console.h.                         **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#ifndef NDM_CONSOLE_H
#define NDM_CONSOLE_H

#ifdef __cplusplus
extern "C" {
#endif

/* Low priority on purpose: the console must yield to anything real. */
#define CONSOLE_TASK_PRIORITY   (tskIDLE_PRIORITY + 2)
#define CONSOLE_TASK_STACK      2048

/** Create the console task. Call before vTaskStartScheduler(). */
void initialize_console_task(void);

#ifdef __cplusplus
}
#endif

#endif /* NDM_CONSOLE_H */
