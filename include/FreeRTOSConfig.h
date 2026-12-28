/**************************************************************************
** FreeRTOSConfig.h - NDModulE (RP2350B, Armv8-M / Cortex-M33)           **
**                                                                       **
** Adapted from the working RC422Dev config (RP2040 / Cortex-M0+). The   **
** Armv8-M block near the bottom is NEW and REQUIRED - RC422Dev has none  **
** of it because M0+ does not need it.                                    **
**                                                                       **
** THE LOAD-BEARING SETTING IS configNUMBER_OF_CORES = 2 (SMP).          **
** The ND bus loop is a FreeRTOS task PINNED to core 1 at top priority   **
** (xTaskCreateAffinitySet in nd_busloop.c); everything else runs on     **
** core 0. See the SMP block below for why this is safe.                 **
**                                                                       **
** History: until the 2026-07-19 pivot this was configNUMBER_OF_CORES =  **
** 1 with core 1 launched bare-metal via multicore_launch_core1(). That  **
** was chosen because the 100 ns IDENT window and the ~7 ns PIO trigger  **
** read looked like CPU deadlines. They are not: PIO owns those windows, **
** the CPU only meets the ~8 us bus cycle, and a pinned task does that.  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef FREERTOS_CONFIG_H
#define FREERTOS_CONFIG_H

/* --- configASSERT --------------------------------------------------------
 * REQUIRED: the RP2350_ARM_NTZ port's portmacro.h calls configASSERT()
 * directly (vPortRecursiveLock: "configASSERT( ulLockNum <
 * portRTOS_SPINLOCK_COUNT )"). Omitting it fails the build with
 * "implicit declaration of function 'configASSERT'".
 *
 * RC422Dev defines it EMPTY - `#define configASSERT( x )` - which builds, but
 * silently deletes every internal FreeRTOS check including that spinlock
 * bounds test. Not copied here: on this card a silently corrupted lock would
 * surface as an intermittent bus fault, which is a horrible thing to chase.
 *
 * assert() compiles out under NDEBUG, so Release builds pay nothing.
 * The __ASSEMBLER__ guard is needed because some ports include this header
 * from .S files, where #include <assert.h> is meaningless.
 */
#ifndef __ASSEMBLER__
    #include <assert.h>
    #define configASSERT(x) assert(x)
#endif

/* Scheduler */
#define configUSE_PREEMPTION                    1
#define configUSE_TIME_SLICING                  1
#define configUSE_PORT_OPTIMISED_TASK_SELECTION 0
#define configTICK_RATE_HZ                      1000    /* 1 ms tick - core 0 only */
#define configMAX_PRIORITIES                    8       /* 0..7 */
#define configMINIMAL_STACK_SIZE                256
#define configMAX_TASK_NAME_LEN                 16
#define configUSE_16_BIT_TICKS                  0
#define configIDLE_SHOULD_YIELD                 1

/* Memory. heap_4 coalesces adjacent free blocks (avoids fragmentation);
 * see the FreeRTOS memory-management docs for the heap_1..heap_5 trade-offs. */
#define configSUPPORT_DYNAMIC_ALLOCATION        1
#define configSUPPORT_STATIC_ALLOCATION         0
#define configTOTAL_HEAP_SIZE                   (64 * 1024)

/* Hooks + debug. Keep the stack check on: this board has a core-1 bus task
 * and a console task, and a silent stack overflow here looks like a bus bug. */
#define configUSE_IDLE_HOOK                     0
/* SMP (cores>1) REQUIRES this: the passive idle hook runs on the idle task of
 * every core beyond core 0. We have no use for it - core 1 is the bus task. */
#define configUSE_PASSIVE_IDLE_HOOK             0
#define configUSE_TICK_HOOK                     0
#define configCHECK_FOR_STACK_OVERFLOW          2
#define configUSE_MALLOC_FAILED_HOOK            1
#define configUSE_TRACE_FACILITY                1
#define configUSE_STATS_FORMATTING_FUNCTIONS    1

/* Synchronisation. NOTE: none of this is reachable from core 1 - the bus loop
 * must never call a FreeRTOS API. Core 0 <-> core 1 uses a lock-free SPSC ring
 * buffer, NOT a FreeRTOS queue. */
#define configUSE_MUTEXES                       1
#define configUSE_RECURSIVE_MUTEXES             1
#define configUSE_COUNTING_SEMAPHORES           1
#define configUSE_QUEUE_SETS                    0
#define configQUEUE_REGISTRY_SIZE               8

/* Timers */
#define configUSE_TIMERS                        1
/* One below the top: the bus task is alone at the top. With both on the same
 * level the clock tick makes them take turns, and core 1 left the ND-100 bus for
 * 9..17 us each time the timer task had something to do (measured 2026-12-28). */
#define configTIMER_TASK_PRIORITY               (configMAX_PRIORITIES - 2)
#define configTIMER_QUEUE_LENGTH                16
#define configTIMER_TASK_STACK_DEPTH            1024

/* Tickless idle is documented as untested / likely non-functional on the
 * RP2350_ARM_NTZ port (see its README "Known limitations"). Leave it off. */
#define configUSE_TICKLESS_IDLE                 0

/* --- SMP port ------------------------------------------------------------
 * The RP2350_ARM_NTZ port is an SMP port, but we deliberately run it on ONE
 * core. Its own README: "Running the FreeRTOS-Kernel and tasks on either core
 * 0 or core 1, or both... whilst this SMP version can be run on just a single
 * (either) core, it is probably more efficient to use the non SMP version in
 * the main FreeRTOS-Kernel branch in that case."
 *
 * We use the SMP port anyway because the Pico fork's import cmake wires it
 * automatically from PICO_PLATFORM, and upstream has no RP2350 port at all.
 */
#if FREE_RTOS_KERNEL_SMP
    /* TWO cores (2026-07-19 pivot). The bus servicing loop is now a FreeRTOS
     * task PINNED to core 1 (xTaskCreateAffinitySet), not a bare-metal
     * multicore_launch_core1 loop. This is safe because PIO owns the
     * timing-critical bus signalling (50 ns address latch, 100 ns IDENT drive) -
     * the task only ever works at the ~8 us bus-cycle scale, which tolerates
     * FreeRTOS preemption fine. The OLD comment here warned "cores=2 -> the bus
     * loop misses the 100 ns window": that window was never the CPU's to meet
     * (see the skill's FreeRTOS pivot block), so the warning is obsolete. */
    #define configNUMBER_OF_CORES               2   /* core 0 = system, core 1 = bus task */
    #define configRUN_MULTIPLE_PRIORITIES       1
    #define configUSE_CORE_AFFINITY             1   /* pin the bus task to core 1 */
#endif

/* --- Armv8-M / Cortex-M33 (RP2350) --------------------------------------
 * REQUIRED by the RP2350_ARM_NTZ port. RC422Dev (Cortex-M0+) has none of
 * these; omitting them on RP2350 does not build / does not run.
 * Values per that port's README.
 */
#define configENABLE_MPU                        0
#define configENABLE_TRUSTZONE                  0
#define configRUN_FREERTOS_SECURE_ONLY          1
#define configENABLE_FPU                        1
/* README: "configMAX_SYSCALL_INTERRUPT_PRIORITY 16 (the only value tested)". */
#define configMAX_SYSCALL_INTERRUPT_PRIORITY    16

/* API inclusion */
#define INCLUDE_vTaskPrioritySet                1
#define INCLUDE_uxTaskPriorityGet               1
#define INCLUDE_vTaskDelete                     1
#define INCLUDE_vTaskSuspend                    1
#define INCLUDE_vTaskDelayUntil                 1
#define INCLUDE_vTaskDelay                      1
#define INCLUDE_xTaskGetSchedulerState          1
#define INCLUDE_xTaskGetCurrentTaskHandle       1
#define INCLUDE_uxTaskGetStackHighWaterMark     1
#define INCLUDE_xTaskGetIdleTaskHandle          1
#define INCLUDE_eTaskGetState                   1
#define INCLUDE_xTimerPendFunctionCall          1
#define INCLUDE_xTaskAbortDelay                 1
#define INCLUDE_xTaskGetHandle                  1
#define INCLUDE_xSemaphoreGetMutexHolder        1

#endif /* FREERTOS_CONFIG_H */
