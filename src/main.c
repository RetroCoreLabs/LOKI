/**************************************************************************
** NDModulE firmware - main entry (core 0)                               **
**                                                                       **
** ONE firmware, built from this single base with compile-time features  **
** (NDM_ENABLE_FAT / DOS / DEBUG / ...). There is no ladder of separate   **
** t0x programs; the former bring-up rungs are compile-time STAGES, and   **
** the bus stage defaults OFF so a default build touches NO bus pin -     **
** docs/ARCHITECTURE.md rates bus contention *Critical*, and this keeps  **
** the "prove capture before driving" safety as a flag.                  **
**                                                                       **
** The default build boots FreeRTOS on core 0, brings up USB CDC + the    **
** console, and prints the RP2350 stepping (so the RP2350-E9 question is  **
** settled by measurement, not assumed). Core 1 stays parked until a bus  **
** stage is enabled.                                                     **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#include <stdio.h>

#include "pico/stdlib.h"
#include "hardware/watchdog.h"          /* watchdog_reboot, watchdog_caused_reboot */
#include "hardware/structs/watchdog.h"  /* watchdog_hw->scratch[] - survives reboot */
#include "FreeRTOS.h"
#include "task.h"

#include "ndm_led.h"                    /* on-board LED: keepalive + I/O-activity */
#include "ndm_config_fw.h"               /* devices, thumbwheels, memory, images */

/* --- crash post-mortem ---------------------------------------------------
 * A fatal fault (stack overflow, hard fault, malloc-fail) records a reason code
 * in a watchdog SCRATCH register - which survives a watchdog reboot - then
 * reboots instead of halting with interrupts off (a halt kills USB and bricks
 * the board until a physical power cycle). On the next boot, main() reads the
 * code and the console prints it, so a crash SELF-REPORTS what it was instead of
 * being guessed at. */
#define NDM_PANIC_MAGIC     0x4E440000u          /* 'N''D' in the high half */
#define NDM_PANIC_STACKOVF  (NDM_PANIC_MAGIC | 1u)
#define NDM_PANIC_HARDFAULT (NDM_PANIC_MAGIC | 2u)
#define NDM_PANIC_MALLOC    (NDM_PANIC_MAGIC | 3u)

static uint32_t s_boot_panic;   /* reason captured from the previous boot, or 0 */
static uint32_t s_fault_pc;     /* HARD FAULT: faulting instruction address    */
static uint32_t s_fault_cfsr;   /* Configurable Fault Status Register          */
static uint32_t s_fault_bfar;   /* faulting data address (if BFARVALID)        */

/* Human-readable reason for a watchdog-recovered crash, or NULL if the last
 * boot was clean. The console prints this once at startup. */
const char *ndm_boot_panic_str(void)
{
    switch (s_boot_panic)
    {
    case NDM_PANIC_STACKOVF:  return "STACK OVERFLOW";
    case NDM_PANIC_HARDFAULT: return "HARD FAULT";
    case NDM_PANIC_MALLOC:    return "MALLOC FAILED";
    default:                  return NULL;
    }
}

/* Fault detail for the console to print after a HARD FAULT: PC = faulting
 * instruction (addr2line it), CFSR = fault type bits, BFAR = bad data address. */
void ndm_boot_fault_detail(uint32_t *pc, uint32_t *cfsr, uint32_t *bfar)
{
    if (pc)   *pc   = s_fault_pc;
    if (cfsr) *cfsr = s_fault_cfsr;
    if (bfar) *bfar = s_fault_bfar;
}

/* LIVE watchdog scratch (task #4). The hardfault handler writes PC/CFSR/BFAR
 * here and calls watchdog_reboot(); but a fault taken on CORE 1 can hang inside
 * watchdog_reboot so the board never resets - leaving the fault data sitting in
 * scratch while core 1's heartbeat is frozen. Reading it live (from core 0, via
 * `info`) tells us whether a frozen core 1 actually FAULTED (scratch0 carries
 * the NDM_PANIC_HARDFAULT magic -> scratch1=PC, scratch3=BFAR) or is a true
 * software HANG (scratch0 == 0). out[] = scratch[0..3]. */
void ndm_live_fault_scratch(uint32_t out[4])
{
    out[0] = watchdog_hw->scratch[0];
    out[1] = watchdog_hw->scratch[1];
    out[2] = watchdog_hw->scratch[2];
    out[3] = watchdog_hw->scratch[3];
}

#include "console.h"
#if NDM_ENABLE_DEBUG
#include "ndm_dbg.h"
#endif
#if NDM_ENABLE_FAT
#include "ndm_fs.h"
#include "ndm_media.h"
#endif
#if NDM_ENABLE_BUSSIM
#include "nd_busloop.h"
#endif
#if NDM_ENABLE_LINK
#include "ndm_link_spi.h"
#if NDM_ENABLE_FAT
#include "ndm_slot_fw.h"                 /* a new program on trial */
#endif
#endif

/*
 * The on-board LED (GPIO25, "User_Led" per the BB48R user manual -
 * PICO_DEFAULT_LED_PIN in our board header) is now driven by the ndm_led state
 * machine (keepalive heartbeat that switches to disk-I/O-activity indication;
 * see ndm_led.c). It is the whole of rung 1's hardware surface: one output pin
 * that is NOT on the ND bus.
 */

int main(void)
{
    stdio_init_all();

    /* Capture a crash reason left by the previous boot (before anything can
     * clobber the scratch register), then clear it for this run. */
    if (watchdog_caused_reboot())
    {
        uint32_t r = watchdog_hw->scratch[0];
        if ((r & 0xFFFF0000u) == NDM_PANIC_MAGIC)
        {
            s_boot_panic = r;
            s_fault_pc   = watchdog_hw->scratch[1];   /* set by the hardfault handler */
            s_fault_cfsr = watchdog_hw->scratch[2];
            s_fault_bfar = watchdog_hw->scratch[3];
        }
    }
    watchdog_hw->scratch[0] = 0;

    /* Core 1 is deliberately NOT started here. It belongs to the core-1 bus
     * task (nd_busloop_start, called later), started only when a bus stage is
     * built in; until then it stays parked so there is no chance of a half-initialised HAL touching a bus
     * pin. */

    initialize_console_task();

#if NDM_ENABLE_FAT
    ndm_fs_init();
    ndm_media_init();
#endif
    /* Configuration: devices, thumbwheels, memory card, images. From flash;
     * an empty flash takes /loki.cfg from the SD card, or on a first boot the
     * factory set plus the old /ndm.cfg images, and writes it to flash. Core 1
     * is not started yet, so that one flash write is safe here. */
    ndm_config_boot();
#if NDM_ENABLE_FAT
    /* Open the configured images on their units. Safe with no card. */
    ndm_config_attach_images();
    ndm_media_cache_arm();   /* PSRAM write-through block cache in front of media */
#endif

#if NDM_ENABLE_DEBUG
    /* Bring up the debug event pipe (queue + consumer task) on core 0. The
     * producer stays gated off until `debug on`/`debug test`, so this is inert
     * until asked for. */
    ndm_dbg_init();
#endif

#if NDM_ENABLE_BUSSIM
    /* Virtual bus harness: device registry + core-0 bus loop over the virtual
     * transport. Injected IOX/IDENT cycles drive the REAL device cores with NO
     * pins (docs/TESTING.md (was VIRTUAL-BUS-HARNESS.md)). Pin-free, so safe by default. */
    nd_busloop_start();
#endif

#if NDM_ENABLE_LINK
    /* Companion link to the ESP32-S3 (SPI0 + REQ/RDY, GPIO0-7; core 0). STUB:
     * see docs/COMPANION-LINK.md. Touches no ND bus pin. After the bus loop so
     * its master-clear listener registration finds the table ready. */
    ndm_link_start();
#endif

    /* On-board LED: keepalive heartbeat that switches to disk-I/O activity on the
     * first block op and falls back after 30 s idle (see ndm_led.c). */
    ndm_led_start();

#if NDM_ENABLE_LINK && NDM_ENABLE_FAT
    /* If this program was just installed by `update`: keep it once it has run
     * for some seconds. Does nothing on any other start. */
    ndm_slot_trial_start();
#endif

    vTaskStartScheduler();

    /* Only reached if the scheduler could not start (heap too small). */
    panic("scheduler returned");
    return 0;
}

/* --- FreeRTOS hooks ------------------------------------------------------ */

/* Record the reason + reboot. We do NOT printf here: during a stack overflow the
 * stack is already corrupt, so printf can itself fault. The reason is reported
 * on the next boot (main() -> ndm_boot_panic_str() -> console). */
void vApplicationStackOverflowHook(TaskHandle_t xTask, char *pcTaskName)
{
    (void)xTask; (void)pcTaskName;
    watchdog_hw->scratch[0] = NDM_PANIC_STACKOVF;
    watchdog_reboot(0, 0, 10);
    for (;;) { }
}

void vApplicationMallocFailedHook(void)
{
    watchdog_hw->scratch[0] = NDM_PANIC_MALLOC;
    watchdog_reboot(0, 0, 10);
    for (;;) { }
}

/* Cortex-M33 hard fault (overrides the pico-sdk weak isr_hardfault). Records the
 * faulting PC + fault-status registers into scratch, then reboots - so the board
 * recovers AND we get the exact fault location (addr2line the PC). `frame` is the
 * exception-stacked register frame: [r0,r1,r2,r3,r12,lr,PC,xPSR]. */
void hardfault_report(uint32_t *frame)
{
    watchdog_hw->scratch[0] = NDM_PANIC_HARDFAULT;
    watchdog_hw->scratch[1] = frame[6];                           /* stacked PC  */
    watchdog_hw->scratch[2] = *(volatile uint32_t *)0xE000ED28u;  /* SCB->CFSR   */
    watchdog_hw->scratch[3] = *(volatile uint32_t *)0xE000ED38u;  /* SCB->BFAR   */
    watchdog_reboot(0, 0, 10);
    for (;;) { }
}

/* Naked trampoline: pick the stack the fault frame is on (MSP/PSP via EXC_RETURN
 * bit 2 in LR), pass it to hardfault_report. */
__attribute__((naked)) void isr_hardfault(void)
{
    __asm volatile (
        "movs r0, #4            \n"
        "mov  r1, lr            \n"
        "tst  r1, r0            \n"
        "beq  1f                \n"
        "mrs  r0, psp           \n"
        "b    2f                \n"
        "1:                     \n"
        "mrs  r0, msp           \n"
        "2:                     \n"
        "ldr  r1, =hardfault_report \n"
        "bx   r1                \n"
    );
}
