/**************************************************************************
** ND BUS LOOP - see nd_busloop.h.   PHASE D: loop runs on CORE 1.        **
**                                                                        **
** The sample->dispatch->drive->tick loop now runs BARE-METAL on core 1    **
** (multicore_launch_core1), the eventual home of the real bus loop. Core 1 **
** touches ONLY core-safe things: pico-sdk queue_t (the virtual transport,  **
** the ndm_dbg event pipe, the storage/char bridge - all hardware-spinlock, **
** non-blocking), SRAM (nd_ndmem), and the pure-C device cores. It NEVER    **
** calls a FreeRTOS API, FatFs/SD, or printf - those cross to core 0:       **
**   - storage (ndm_media_read/write) via the nd_core1_bridge storage dev   **
**   - printed characters via nd_core1_bridge_char_out                      **
** A small core-0 FreeRTOS task drains the bridge (does the SD I/O + printf).**
**                                                                        **
** The interrupt convention is converted here: nd_device.interrupt_bits is **
** "bit N = level N"; the logger carries a 4-bit sum (levels 10-13 -> 0-3). **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdint.h>

#include "FreeRTOS.h"
#include "task.h"
#include "pico/multicore.h"

#include "nd_bus_transport.h"
#include "nd_bus_virtual.h"
#include "nd_devices.h"
#include "nd_core1_bridge.h"
#include "nd_terminal_backend.h"   /* drain terminal TX -> console (core 0) */

#if NDM_ENABLE_DEBUG
#include "ndm_dbg.h"
#endif

/* Core-0 service task: drains the bridge (SD I/O + char printf). Stack must
 * hold a FatFs f_read/f_write + printf. */
#define ND_BUSSVC_STACK 2048
#define ND_BUSSVC_PRIO  (tskIDLE_PRIORITY + 1)

/* Core-1 bare-metal stack (its own, separate from any FreeRTOS task). The core
 * device call graph (dispatch -> floppy GO -> DMA engine + storage + completion
 * callbacks, plus ndm_dbg_emit's 20-byte struct copies) is DEEPER than the 4 KB
 * we first guessed - an overflow here silently corrupts the adjacent .bss (the
 * device table / vtables), which then faults the next trivial vtable call and
 * locks core 1 up. 16 KB + a canary. 8-byte aligned per AAPCS. */
#define C1_STACK_WORDS 4096u                 /* 16 KB */
#define C1_STACK_CANARY 0xC1C1C1C1u
static uint32_t __attribute__((aligned(8))) g_core1_stack[C1_STACK_WORDS];

/* Words at the BOTTOM (lowest address) still holding the canary = free stack
 * headroom. The stack grows DOWN from the top, so the bottom is the last region
 * touched; if word [0] is no longer the canary, core 1 overflowed its stack. */
uint32_t nd_busloop_core1_stack_free_words(void)
{
    uint32_t i;
    for (i = 0; i < C1_STACK_WORDS; i++)
        if (g_core1_stack[i] != C1_STACK_CANARY)
            break;
    return i;   /* 0 == overflowed (bottom word clobbered) */
}

/* Heartbeat: core 1 bumps this every loop iteration. Read from core 0 (info) to
 * PROVE core 1 is actually running - a constant value means it never launched. */
static volatile uint32_t g_core1_hb = 0;
static volatile uint32_t g_core1_sampled = 0;   /* cycles core 1 pulled from inject queue */

/* WEDGE LOCATOR. Core 1 writes a stage code at each point in its loop; core 0
 * reads it (info) when the heartbeat freezes to see WHERE core 1 died. Coarse
 * stages here; nd_devices_tick() has its own finer sub-stage (dev index). */
static volatile uint32_t g_core1_stage = 0;
#define C1_STAGE(n) (g_core1_stage = (uint32_t)(n))

uint32_t nd_busloop_core1_heartbeat(void)
{
    return g_core1_hb;
}

uint32_t nd_busloop_core1_sampled(void)
{
    return g_core1_sampled;
}

uint32_t nd_busloop_core1_stage(void)
{
    return g_core1_stage;
}

/* Map interrupt_bits (bits 10-13) to the logger's 4-bit sum (bits 0-3). */
static uint8_t int_sum(uint16_t bits)
{
    uint8_t sum = 0;
    int lvl;
    for (lvl = 10; lvl <= 13; lvl++)
        if (bits & (uint16_t)(1u << lvl))
            sum |= (uint8_t)(1u << (lvl - 10));
    return sum;
}

/* Lowest asserted level (10-13), or 0 if none - for the IRQ event's level. */
static uint8_t int_level(uint16_t bits)
{
    int lvl;
    for (lvl = 10; lvl <= 13; lvl++)
        if (bits & (uint16_t)(1u << lvl))
            return (uint8_t)lvl;
    return 0;
}

/* --- core 1: the bare-metal bus loop (never returns) ------------------- */
static void busloop_core1_main(void)
{
    const nd_bus_transport *t = nd_bus_virtual_get();
    uint16_t prev_bits = 0;

    for (;;)
    {
        bus_cycle    c;
        bus_response r;
        uint16_t     bits;

        /* Drain all injected cycles: dispatch to the device, drive the reply. */
        C1_STAGE(10);
        while (t->sample(t->ctx, &c))
        {
            g_core1_sampled++;
            C1_STAGE(20);
            nd_devices_dispatch(&c, &r);
            C1_STAGE(21);
            t->drive(t->ctx, &c, &r);
        }

        /* Advance devices + backends (DMA drained, storage stepped async). */
        C1_STAGE(30);
        nd_devices_tick();

        C1_STAGE(40);
        bits = nd_devices_int_bits();
        if (bits != prev_bits)
        {
#if NDM_ENABLE_DEBUG
            /* IRQ event drives the header's irq-sum; a PIN event lights the
             * BINT10-13 row (interrupt_bits sit 1:1 on the PIN_BINT10.. bits). */
            ndm_dbg_emit(NDM_MSG_IRQ_CHANGE, NDM_DEV_BUS, 0, 0,
                         (uint32_t)int_sum(bits) |
                         ((uint32_t)int_level(bits) << 8));
            ndm_dbg_emit(NDM_MSG_PIN_CHANGE, NDM_DEV_BUS, 0, 0,
                         (uint32_t)bits | ((uint32_t)(bits ^ prev_bits) << 16));
#endif
            prev_bits = bits;
        }

        C1_STAGE(50);
        g_core1_hb++;            /* heartbeat - proves core 1 is live */
        tight_loop_contents();   /* bare-metal: NO vTaskDelay on core 1 */
    }
}

/* --- core 0: launch core 1, then service the cross-core bridge ---------- */
static void busloop_service_task(void *pv)
{
    (void)pv;

    /* Paint the whole core-1 stack with the canary BEFORE launch so
     * nd_busloop_core1_stack_free_words() can measure high-water / detect an
     * overflow. multicore_launch_core1_with_stack sets SP to the top and grows
     * down, leaving the canary intact only where the stack has never reached. */
    {
        uint32_t i;
        for (i = 0; i < C1_STACK_WORDS; i++)
            g_core1_stack[i] = C1_STACK_CANARY;
    }

    /* Launch core 1 from HERE - after vTaskStartScheduler is running. Launching
     * it in nd_busloop_start (before the scheduler) races the FreeRTOS SMP
     * port's core bring-up, which parks/resets core 1 so the bus loop never
     * runs (observed: injected cycles produced zero events). */
    multicore_launch_core1_with_stack(busloop_core1_main,
                                      g_core1_stack, sizeof g_core1_stack);

    for (;;)
    {
        nd_core1_bridge_service();      /* SD I/O for core-1 storage + char printf */
        nd_terminal_backend_service();  /* terminal TX -> connected console line */
        vTaskDelay(pdMS_TO_TICKS(1));
    }
}

void nd_busloop_start(void)
{
    /* All init runs on core 0 BEFORE core 1 launches (queues + devices ready).
     * The actual multicore_launch_core1 happens inside the service task once the
     * scheduler is up. */
    nd_bus_virtual_init();
    nd_core1_bridge_init();
    nd_devices_init();

    xTaskCreate(busloop_service_task, "bussvc",
                ND_BUSSVC_STACK / sizeof(StackType_t),
                NULL, ND_BUSSVC_PRIO, NULL);
}
