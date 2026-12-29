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

/* Low priority on purpose: the console must yield to anything real. Below the
 * task that fetches the emulated discs' blocks (ND_BUSSVC_PRIO): the SD driver
 * never sleeps, so a long `copy` on the same level or above it kept the ND-100
 * waiting for its disc until the copy was done. */
#define CONSOLE_TASK_PRIORITY   (tskIDLE_PRIORITY + 1)
/* 8 KB. The ndfs boot inspector `ndfs_detect_boot_format` (and load_boot_code)
 * allocate a 2076-byte frame - `uint8_t page0[NDFS_PAGE_SIZE]` + locals - in one
 * function. At the old 2 KB that single frame overflowed the console stack the
 * instant its prologue ran `sub sp,sp,#2076`, tripping the RP2350's ARMv8-M
 * hardware stack-limit (PSPLIM -> STKOF UsageFault -> HardFault). Confirmed by
 * the crash post-mortem: fault PC in ndfs_detect_boot_format's prologue,
 * CFSR=0x00100000 (UFSR.STKOF). 8 KB gives ~2x margin over the deepest chain
 * (one 2 KB page buffer + the dos/ndfs/get_page0/ndfs_to_buffer frames). */
#define CONSOLE_TASK_STACK      8192

/** Create the console task. Call before vTaskStartScheduler(). */
void initialize_console_task(void);

#ifdef __cplusplus
}
#endif

#endif /* NDM_CONSOLE_H */
