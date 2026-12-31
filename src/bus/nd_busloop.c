/**************************************************************************
** ND BUS LOOP - see nd_busloop.h.   PIVOTED: loop is a CORE-1 SMP TASK.  **
**                                                                        **
** CORE 1 OWNS THE ND-100 BUS, CORE 0 DOES THE CONTROLLERS' WORK            **
** (Ronny, 2026-12-29). Core 1 answers register accesses and moves DMA       **
** words, nothing else. The controllers' tick() - commands, disc data,      **
** characters, HDLC frames - runs in the disc task on core 0. Between them:  **
** nd_dev_lock.h and the interrupt below that wakes the disc task.          **
**                                                                        **
** The sample->dispatch->drive loop runs as a FreeRTOS task PINNED          **
** to core 1 (configNUMBER_OF_CORES=2 + xTaskCreateAffinitySet), NOT the    **
** old bare-metal multicore_launch_core1. Why the pivot: PIO owns the      **
** timing-critical bus signalling (50 ns latch, 100 ns IDENT drive) - the   **
** loop only ever works at the ~8 us bus-cycle scale, which a preemptible   **
** task meets easily. Running it as a task gives a FreeRTOS-managed stack    **
** with overflow checking (retiring the bare-metal stack + manual canary    **
** that only ever relocated an unexplained corruptor) and removes the       **
** whole reason the loop had to avoid the kernel.                           **
**                                                                        **
** It STILL keeps the cross-core bridges: the task runs on core 1 but must  **
** not call FatFs/SD or printf directly (FatFs is not SMP-reentrant, USB    **
** stdio locks), so storage + printed chars still marshal to core 0 via     **
** nd_core1_bridge over the lock-free SPSC rings. A core-0 service task      **
** drains them. The task hogs core 1 (high prio, never blocks), so          **
** get_core_num()==1 remains equivalent to "this is the bus task" and the   **
** ndm_dbg core-1 SPSC producer stays single-producer.                      **
**                                                                        **
** The interrupt convention is converted here: nd_device.interrupt_bits is **
** "bit N = level N"; the logger carries a 4-bit sum (levels 10-13 -> 0-3). **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdint.h>

#include "FreeRTOS.h"
#include "task.h"
#include <stdio.h>

#include "pico/stdlib.h"          /* tight_loop_contents() */
#include "hardware/clocks.h"
#include "hardware/irq.h"
#include "hardware/timer.h"
#include "hardware/structs/m33.h" /* this core's clock counter */

#include "nd_bus_transport.h"
#include "nd_bus_virtual.h"
#if NDM_ENABLE_FAT
#include "sd_spi.h"    /* sd_longest */
#include "sd_proto.h"  /* sd_proto_longest_busy */
#endif
#if NDM_BUS_PIO
#include "nd_bus_pio.h"            /* real pins through the PIO bus engine */
#include "nd_bus_pio_hw.h"
#elif NDM_ENABLE_BUSGPIO
#include "nd_bus_gpio.h"           /* Phase E: real-pins backend via nd_bus_slave */
#endif

/* The loop drives the real ND-100 bus, through one of the two backends:
 * the PIO bus engine (NDM_BUS_PIO) or the polled gpio one (NDM_ENABLE_BUSGPIO,
 * for the slow Tang rig). Both take the same calls. */
#define ND_REAL_PINS (NDM_BUS_PIO || NDM_ENABLE_BUSGPIO)
#if NDM_BUS_PIO
#define nd_real_bus_init()            nd_bus_pio_hw_init()
#define nd_real_bus_start(dev)        nd_bus_pio_hw_start(dev)   /* interrupts on */
#define nd_real_bus_stop()            nd_bus_pio_stop()
#define nd_real_bus_poll(dev)         nd_bus_pio_poll(dev)
#define nd_real_bus_set_int(lvl, on)  ((void)(on))   /* it asks the devices itself */
#define nd_real_bus_take_mcl()        nd_bus_pio_take_master_clear()
#define nd_real_bus_mcl_held()        nd_bus_pio_master_clear_held()
#elif NDM_ENABLE_BUSGPIO
#define nd_real_bus_init()            nd_bus_gpio_init()
#define nd_real_bus_start(dev)        ((void)0)      /* no interrupts: it polls */
#define nd_real_bus_stop()            ((void)0)
#define nd_real_bus_poll(dev)         nd_bus_gpio_poll(dev)
#define nd_real_bus_set_int(lvl, on)  nd_bus_gpio_set_int((lvl), (on))
#define nd_real_bus_take_mcl()        nd_bus_gpio_take_master_clear()
#define nd_real_bus_mcl_held()        nd_bus_gpio_master_clear_held()
#endif
#include "nd_devices.h"
#include "nd_dev_lock.h"           /* how long the bus waited for the disc side */
#include "nd_intmap.h"             /* interrupt_bits -> logger sum/level (host-tested) */
#include "nd_core1_bridge.h"
#if NDM_ENABLE_FAT
#include "nd_hdlc_backend.h"       /* HDLC frames for the ESP32 link (core 0) */
#endif
#include "nd_terminal_backend.h"   /* drain terminal TX -> console (core 0) */
#include "nd_watchpoint.h"         /* task #4: arm this core's DWT watchpoint */
#include "nd_master_clear.h"       /* BMCL~: devices reset, event to core 0 */

#if NDM_ENABLE_DEBUG
#include "ndm_dbg.h"
#endif

/* Core affinity masks (SMP): bit N = core N. */
#define CORE0_MASK ((UBaseType_t)(1u << 0))
#define CORE1_MASK ((UBaseType_t)(1u << 1))

/* Bus task (core 1): the sample/dispatch/drive/tick loop. Generous stack - the
 * floppy GO call graph (DMA engine + storage + completion callbacks) plus the
 * ndm_dbg 20-byte struct copies; measured ~208 bytes bare-metal, 4 KB is ample
 * and FreeRTOS overflow-checks it. High priority so it OWNS core 1 (nothing
 * else is pinned there); it never blocks, so it is never descheduled. */
#define ND_BUSTASK_STACK  4096
/* Highest priority, and NO other task may have it: a second task on the same
 * level gets its turn on core 1 at the next clock tick (time slicing), even one
 * that could run on core 0. The timer task was such a one until 2026-12-28. */
#define ND_BUSTASK_PRIO   (configMAX_PRIORITIES - 1)

/* Core-0 service task: drains the bridge (SD I/O + char printf). Stack must
 * hold a FatFs f_read/f_write + printf. Above the console and everything else
 * that uses the SD card, so the ND-100's blocks go first: it gets the card as
 * soon as the FatFs call that is running ends. */
#define ND_BUSSVC_STACK 2048
#define ND_BUSSVC_PRIO  (tskIDLE_PRIORITY + 2)

/* The disc task (core 0): the controllers' work. Above everything else on core 0
 * but the timer task: a piece of it is a few us, and the SD card, the link and
 * the console take milliseconds. It sleeps when there is nothing to do.
 * Stack: as the bus task had for the same calls. */
#define ND_DISCTASK_STACK 4096
#define ND_DISCTASK_PRIO  (tskIDLE_PRIORITY + 3)
/* Rounds per wake-up: a command goes through several pieces (register noted,
 * request queued, request started) that lie before or after each other in the
 * round. */
#define ND_DISC_ROUNDS    3
/* Longest work in one FreeRTOS tick (1 ms), in us; then it waits for the next.
 * The rest of core 0 always gets its share, and the SD card most of all: the disc
 * task may be waiting for it. */
#define ND_DISC_BUSY_US   600u

/* Bus task handle - used to report its stack high-water in `info`. */
static TaskHandle_t g_bustask = NULL;

/* Minimum free stack (words) the bus task has EVER had. 0 while not yet created.
 * Replaces the bare-metal canary; FreeRTOS also traps a real overflow via
 * configCHECK_FOR_STACK_OVERFLOW. Kept behind the same name so `info` and the
 * header do not change. */
uint32_t nd_busloop_core1_stack_free_words(void)
{
    if (g_bustask == NULL)
        return 0;
    return (uint32_t)uxTaskGetStackHighWaterMark(g_bustask);
}

/* Heartbeat: core 1 bumps this every loop iteration. Read from core 0 (info) to
 * PROVE core 1 is actually running - a constant value means it never launched. */
static volatile uint32_t g_core1_hb = 0;
static volatile uint32_t g_core1_sampled = 0;   /* cycles core 1 pulled from inject queue */

/* HANG LOCATOR. Core 1 writes a stage code at each point in its loop; core 0
 * reads it (info) when the heartbeat freezes to see WHERE core 1 died. Coarse
 * stages here; nd_devices_tick() has its own finer sub-stage (dev index). */
static volatile uint32_t g_core1_stage = 0;
#define C1_STAGE(n) (g_core1_stage = (uint32_t)(n))

/* Corruption guard: which loop stage FIRST saw the invariants broken (0 = none).
 * 10 = loop start: written during the pass before (a device's tick or, on the
 * real pins, a bus cycle) or by core 0. 25 = right after an injected cycle: that
 * cycle did it. There is no check after the tick any more (it was 35): a pass
 * now does one small piece, so the next loop start comes right behind it and
 * looks at the same words. */
static volatile uint32_t g_guard_trip_stage = 0;

/* Runtime toggle (default ON). The per-iteration integrity check (since
 * 2026-12-28 the shared parts and the next device; all devices once a round)
 * call below is what historically MASKED the task-#4 race: its slowdown made the
 * corruption not manifest as a hang. With the DWT write-watchpoint now doing
 * the real detection (nd_watchpoint.c), turn this OFF ("guard off") to restore
 * the fast timing so the race reappears and the watchpoint can catch the WRITE.
 *
 * STATUS 2026-07-30: GAP B did NOT reappear even with `guard off` under tens of
 * millions of on-board `stress` iterations - believed resolved by the SMP-task
 * pivot (see the CORRUPTION GUARD note in nd_devices.c). This stays as a cheap
 * regression tripwire; it is not an active hunt.
 * Turning it off also stops core 1 parking on a trip, so core 1 may hang on the
 * corrupt pointer AFTER the watchpoint has already latched the culprit PC - by
 * which point core 0 can still print it via `info`. */
static volatile int g_guard_enabled = 1;

#define GUARD_AT(s) do { \
        if (g_guard_enabled && g_guard_trip_stage == 0 && \
            nd_devices_check_integrity_step() != 0) \
            g_guard_trip_stage = (uint32_t)(s); \
    } while (0)

uint32_t nd_busloop_guard_trip_stage(void)
{
    return g_guard_trip_stage;
}

void nd_busloop_guard_enable(int on)
{
    g_guard_enabled = on ? 1 : 0;
}

int nd_busloop_guard_enabled(void)
{
    return g_guard_enabled;
}

uint32_t nd_busloop_core1_heartbeat(void)
{
    return g_core1_hb;
}

uint32_t nd_busloop_core1_sampled(void)
{
    return g_core1_sampled;
}

uint32_t nd_busloop_cycles(void)
{
#if NDM_BUS_PIO
    nd_bus_pio_stats s;

    nd_bus_pio_get_stats(&s);
    return s.iox_answered + s.ident_answered + s.mem_reads + s.mem_writes + s.dma_words;
#else
    return g_core1_sampled;
#endif
}

uint32_t nd_busloop_core1_stage(void)
{
    return g_core1_stage;
}

/* Longest time between two polls of the real bus, in microseconds. This is
 * what decides whether an IOX or IDENT is answered in time: the PIO backend
 * needs two passes for a read and three for a write or an IDENT, plus about
 * 0.5 us, and the ND-100's bus timer allows 8 us from the address. So a pass
 * has to stay under about 2 us. Measure it on the board before trusting it. */
static volatile uint32_t g_pass_max_us = 0;

uint32_t nd_busloop_pass_max_us(void)
{
    return g_pass_max_us;
}

/* The same in processor clocks, in every build (also without real pins), with
 * how many passes were too long: shows whether work on core 0 (SD card, link,
 * file copying) slows the bus loop through the flash cache or the memories they
 * share. Core 1 writes; core 0 asks for a fresh start with g_pass_restart. */
#define PASS_HIST 5u
static volatile uint32_t g_pass_max_clk;
static volatile uint32_t g_pass_count;
static volatile uint32_t g_pass_in[PASS_HIST + 1u];  /* up to 1, 2, 4, 8, 16 us, longer */
static volatile bool     g_pass_restart = true;

/* The longest single piece of the disc side's work, and where it was (the stage
 * numbers of nd_devices.c). The bus does not wait for it with real pins
 * (nd_bus_pio_event answers in the middle of it). */
static volatile uint32_t g_work_max_clk;
static volatile uint32_t g_work_max_stage;

/* The longest register access of a test command: device lookup and the device's
 * own read(), write() or ident(). With real pins that runs in the interrupt and
 * is part of the ND-100's 8 us. */
static volatile uint32_t g_access_max_clk;
static volatile uint32_t g_access_max_addr;

static volatile uint32_t g_sd_rings;    /* answers from the SD card */
static volatile uint32_t g_disc_wakes;

/* Core 1, once per pass. DWT->CYCCNT is this core's own clock counter. */
static inline void pass_measure(uint32_t *last, uint32_t clk_per_us)
{
    uint32_t now = m33_hw->dwt_cyccnt;
    uint32_t d   = now - *last;
    uint32_t i;

    *last = now;
    if (g_pass_restart)
    {
        g_pass_max_clk = 0u;
        g_work_max_clk = 0u;
        g_access_max_clk = 0u;
        g_pass_count   = 0u;
        for (i = 0u; i <= PASS_HIST; i++)
            g_pass_in[i] = 0u;
        g_pass_restart = false;
        return;                                     /* this pass is half measured */
    }
    g_pass_count++;
    if (d > g_pass_max_clk)
        g_pass_max_clk = d;
    for (i = 0u; i < PASS_HIST && d > (clk_per_us << i); i++)
        ;
    g_pass_in[i]++;                                 /* one count: this is on core 1's time */
}

/* Core 0: one piece of device work, timed. Interrupts of core 0 that come in
 * between count too. @return true at the end of a round. */
static inline bool work_step(void)
{
    const uint32_t t0 = m33_hw->dwt_cyccnt;
    uint32_t d;
    const bool round_done = nd_devices_tick_step();

    d = m33_hw->dwt_cyccnt - t0;
    if (d > g_work_max_clk)
    {
        g_work_max_clk   = d;
        g_work_max_stage = nd_devices_tick_stage();
    }
    return round_done;
}

#if !ND_REAL_PINS
/* Core 1: one register access, timed. */
static inline void access_dispatch(const bus_cycle *c, bus_response *r)
{
    const uint32_t t0 = m33_hw->dwt_cyccnt;
    uint32_t d;

    nd_devices_dispatch(c, r);
    d = m33_hw->dwt_cyccnt - t0;
    if (d > g_access_max_clk)
    {
        g_access_max_clk  = d;
        g_access_max_addr = c->address;
    }
}
#endif

void nd_busloop_pass_print(void)
{
    uint32_t access = g_access_max_clk;
    uint32_t work  = g_work_max_clk;
    uint32_t stage = g_work_max_stage;
    uint32_t mhz = clock_get_hz(clk_sys) / 1000000u;
    uint32_t max = g_pass_max_clk;
    uint32_t over[PASS_HIST], sum = 0u, i;

    for (i = PASS_HIST; i-- > 0u;)
    {
        sum += g_pass_in[i + 1u];
        over[i] = sum;
    }

    printf("BUS PASS  %lu passes, longest %lu.%02lu us   over 1 us: %lu, 2: %lu, 4: %lu, 8: %lu, 16: %lu\r\n",
           (unsigned long)g_pass_count, (unsigned long)(max / mhz), (unsigned long)((max % mhz) * 100u / mhz),
           (unsigned long)over[0], (unsigned long)over[1], (unsigned long)over[2],
           (unsigned long)over[3], (unsigned long)over[4]);
    printf("LONGEST WORK  %lu.%02lu us  ", (unsigned long)(work / mhz),
           (unsigned long)((work % mhz) * 100u / mhz));
    printf("stage %lu\r\n", (unsigned long)stage);
#if !ND_REAL_PINS
    printf("LONGEST REGISTER ACCESS  %lu.%02lu us  register %06lo\r\n", (unsigned long)(access / mhz),
           (unsigned long)((access % mhz) * 100u / mhz), (unsigned long)g_access_max_addr);
#else
    (void)access;
#endif
    {
        const uint32_t w = nd_dev_lock_wait_max();

        printf("LONGEST WAIT OF THE BUS FOR THE CONTROLLERS  %lu.%02lu us\r\n", (unsigned long)(w / mhz),
               (unsigned long)((w % mhz) * 100u / mhz));
    }
    printf("SD ANSWERS  %lu   DISC TASK WAKE-UPS  %lu\r\n", (unsigned long)g_sd_rings,
           (unsigned long)g_disc_wakes);
#if NDM_ENABLE_FAT
    {
        uint32_t r, w;

        sd_longest(&r, &w);
        printf("LONGEST SD CARD ACCESS  read %lu.%lu ms   write %lu.%lu ms   busy %lu ms\r\n",
               (unsigned long)(r / 1000u), (unsigned long)(r / 100u % 10u),
               (unsigned long)(w / 1000u), (unsigned long)(w / 100u % 10u),
               (unsigned long)sd_proto_longest_busy());
    }
#endif
    g_pass_restart = true;
}

/* ---- waking the disc task ------------------------------------------------------ *
 * From core 1: a real interrupt on core 0, so telling it is one register write.
 * The RP2350's doorbells would be made for this, but they share one interrupt
 * number per core and FreeRTOS keeps that for itself (port.c,
 * prvDoorbellInterruptHandler). So an alarm of TIMER1 that never runs: core 1
 * forces its interrupt, and only core 0 has it enabled. Core 1 does not call
 * FreeRTOS for it: that takes the kernel's lock, which core 0 may be holding.
 * From the service task (an SD access is done): same core, a plain FreeRTOS
 * notification. The same the other way (the disc task has a request). */
static TaskHandle_t      g_svctask  = NULL;
static TaskHandle_t      g_disctask = NULL;
static uint              g_wake_alarm;

static void disc_wake_core1(void)       /* core 1, maybe in the bus interrupt */
{
    hw_set_bits(&timer1_hw->intf, 1u << g_wake_alarm);
}

static void disc_wake_isr(void)         /* core 0 */
{
    BaseType_t woken = pdFALSE;

    hw_clear_bits(&timer1_hw->intf, 1u << g_wake_alarm);
    if (g_disctask != NULL)
        vTaskNotifyGiveFromISR(g_disctask, &woken);
    portYIELD_FROM_ISR(woken);
}

static void disc_wake_start(void)       /* core 0: the enable is per core */
{
    const uint irq = timer_hardware_alarm_get_irq_num(timer1_hw, g_wake_alarm);

    irq_set_exclusive_handler(irq, disc_wake_isr);
    irq_set_priority(irq, PICO_LOWEST_IRQ_PRIORITY);
    irq_set_enabled(irq, true);
}

static void sd_answered(void)           /* the service task */
{
    g_sd_rings++;
    nd_devices_storage_ready();
    if (g_disctask != NULL)
        xTaskNotifyGive(g_disctask);
}

static void sd_requested(void)          /* the disc task */
{
    if (g_svctask != NULL)
        xTaskNotifyGive(g_svctask);
}

/* BMCL~: the disc side's half is still to be done (nd_devices_after_clear). Set
 * by core 1, taken by the disc task. While BMCL~ is held it does nothing. */
static volatile bool g_after_clear;
static volatile bool g_clear_held;

/* --- core 0: the controllers' work --------------------------------------- */
static void disc_task(void *pv)
{
    (void)pv;
    m33_hw->demcr    |= M33_DEMCR_TRCENA_BITS;
    m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
    TickType_t ms   = 0;
    uint32_t   busy = 0u;               /* us worked in that ms */

    disc_wake_start();

    for (;;)
    {
        const uint32_t t0     = time_us_32();
        int            rounds = ND_DISC_ROUNDS;

        if (xTaskGetTickCount() != ms)
        {
            ms   = xTaskGetTickCount();
            busy = 0u;
        }

        if (g_after_clear)
        {
            g_after_clear = false;
            nd_devices_after_clear();
        }
        /* Corruption seen (GUARD_AT): touch no device any more, as core 1. */
        while (rounds > 0 && g_guard_trip_stage == 0 && !g_clear_held &&
               busy + (time_us_32() - t0) < ND_DISC_BUSY_US)
        {
            if (work_step() && !nd_devices_work_left())
                rounds--;
        }
        busy += time_us_32() - t0;
        if (busy >= ND_DISC_BUSY_US)
        {
            vTaskDelay(1);
            continue;
        }
        /* Woken for a register write, an ended DMA request or an SD answer.
         * Every 1 ms anyway: characters and frames that came in. */
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1));
        g_disc_wakes++;
    }
}

/* --- core 1: the bus loop, now a FreeRTOS task (never returns) ---------- */
static void busloop_task(void *pv)
{
#if ND_REAL_PINS
    /* Phase E: drive the REAL ND-100 bus. The backend's poll runs the verified
     * nd_bus_slave handshake against the registry, so there is no separate
     * sample/dispatch/drive step (the handshake dispatches internally). */
    const nd_bus_slave_dev *slave_dev = nd_devices_bus_slave_dev();
#else
    const nd_bus_transport *t = nd_bus_virtual_get();
#endif
    uint16_t prev_bits = 0;
    uint32_t pass_last, clk_per_us = clock_get_hz(clk_sys) / 1000000u;
#if ND_REAL_PINS
    uint32_t last_poll_us = time_us_32();
#endif
    (void)pv;

    /* Task #4: arm THIS core's (core 1) DWT write-watchpoints on the same two
     * words core 0 watches (device 0's vtable field + array slot). The DWT is
     * banked per core, so a core-1 store is only caught by a comparator
     * programmed while executing on core 1 - exactly here, the first thing the
     * core-1 task does. The self-test first: without it "0 hits" on this core
     * says nothing. */
    nd_wp_selftest();
    nd_wp_arm_write(0u, nd_devices_watch_vt_addr());
    nd_wp_arm_write(1u, nd_devices_watch_dev_addr());

    m33_hw->demcr   |= M33_DEMCR_TRCENA_BITS;
    m33_hw->dwt_ctrl |= M33_DWT_CTRL_CYCCNTENA_BITS;
    pass_last = m33_hw->dwt_cyccnt;
#if ND_REAL_PINS
    nd_real_bus_start(slave_dev);
#endif

    for (;;)
    {
#if !ND_REAL_PINS
        bus_cycle    c;
        bus_response r;
#endif
        uint16_t     bits;

        /* GUARD: if the device/DMA invariants are already broken at the top of
         * the iteration, do NOT dispatch or tick - dereferencing the corrupt
         * pointer is exactly what locks core 1 up. Idle here so the board stays
         * alive and `info` can report what/when/which-value was clobbered. */
        pass_measure(&pass_last, clk_per_us);
        C1_STAGE(10);
        GUARD_AT(10);
        if (g_guard_trip_stage != 0)
        {
            C1_STAGE(99);            /* corruption detected - parked, not hung */
#if ND_REAL_PINS
            nd_real_bus_stop();          /* and no interrupt touches a device either */
#endif
            g_core1_hb++;
            tight_loop_contents();
            continue;
        }

#if ND_REAL_PINS
        /* One real-bus step: sample pins -> nd_bus_slave handshake (which calls
         * the device layer at the right edges) -> drive pins. With the PIO
         * engine the bus is answered by its interrupts (nd_bus_pio_event), also
         * in the middle of the work below; this call only watches for things
         * that did not happen in time and puts interrupt lines out. */
        C1_STAGE(20);
        {
            const uint32_t now_us = time_us_32();

            if (now_us - last_poll_us > g_pass_max_us)
                g_pass_max_us = now_us - last_poll_us;
            last_poll_us = now_us;
        }
        nd_real_bus_poll(slave_dev);
        g_core1_sampled++;

        /* MASTER CLEAR (BMCL~, nd_master_clear.h). Everything of ours is off the
         * bus already and the DMA word dropped; with the PIO engine its interrupt
         * has put the devices to their power-on state too. The firmware itself
         * keeps running (USB console, ESP32 link); core 0 is told. */
        if (nd_real_bus_take_mcl())
        {
            C1_STAGE(22);
#if NDM_ENABLE_BUSGPIO
            nd_devices_reset_all();      /* the polled backend leaves it to us */
#endif
            g_after_clear = true;
            disc_wake_core1();
            nd_mcl_post();
        }
        /* While BMCL~ is held the cards stay cleared: no device tick, no
         * interrupt line (the backend drives nothing either). */
        g_clear_held = nd_real_bus_mcl_held();
        if (g_clear_held)
        {
            uint16_t level;

            for (level = 10u; level <= 13u; level++)
                nd_real_bus_set_int(level, false);
            prev_bits = 0u;
            C1_STAGE(50);
            g_core1_hb++;
            tight_loop_contents();
            continue;
        }
#else
        /* One injected cycle a pass: dispatch to the device, drive the reply.
         * On the bus the next cycle cannot begin before this one is answered.
         * A test command queues a whole register sequence at once, and taking
         * all of it here made one pass of 60 us that no ND-100 can cause
         * (`buspass`, measured on the rev1 board 2026-12-28). */
        if (t->sample(t->ctx, &c))
        {
            g_core1_sampled++;
            C1_STAGE(20);
            access_dispatch(&c, &r);
            C1_STAGE(21);
            t->drive(t->ctx, &c, &r);
            GUARD_AT(25);            /* corruption during inject drain? */
        }
#endif
        C1_STAGE(25);

        /* DMA words. With the PIO engine they follow from its interrupt and its
         * poll does this. The devices' own work is the disc task's (core 0). */
        C1_STAGE(30);
#if !NDM_BUS_PIO
        nd_devices_bus_step();
#endif

        C1_STAGE(40);
        bits = nd_devices_int_bits();
#if ND_REAL_PINS
        /* Real pins: hand the interrupt state to the backend (bit N of
         * interrupt_bits = ND level N). It blocks the IDENT chain before a line
         * is asserted and opens it again when none is left - without this the
         * gate never sees an interrupt and no IDENT is answered.
         * EVERY pass, not only when `bits` changed: the backend releases a line
         * by itself in the step where an IDENT is answered, and a device may
         * raise the same level again in the tick that follows. `bits` then
         * looks unchanged from here, and an edge-triggered hand-over would
         * leave that interrupt off the bus. */
        {
            uint16_t level;
            for (level = 10u; level <= 13u; level++)
                nd_real_bus_set_int(level, ((bits >> level) & 1u) != 0u);
        }
#endif
        if (bits != prev_bits)
        {
#if NDM_ENABLE_DEBUG
            /* IRQ event drives the header's irq-sum; a PIN event lights the
             * BINT10-13 row (interrupt_bits sit 1:1 on the PIN_BINT10.. bits). */
            ndm_dbg_emit(NDM_MSG_IRQ_CHANGE, NDM_DEV_BUS, 0, 0,
                         (uint32_t)nd_intmap_sum(bits) |
                         ((uint32_t)nd_intmap_lowest_level(bits) << 8));
            ndm_dbg_emit(NDM_MSG_PIN_CHANGE, NDM_DEV_BUS, 0, 0,
                         (uint32_t)bits | ((uint32_t)(bits ^ prev_bits) << 16));
#endif
            prev_bits = bits;
        }

        C1_STAGE(50);
        g_core1_hb++;            /* heartbeat - proves the task is live */
        tight_loop_contents();   /* owns core 1: spin, never vTaskDelay here */
    }
}

/* --- core 0: service the cross-core bridge ------------------------------ */
static void busloop_service_task(void *pv)
{
    (void)pv;

    for (;;)
    {
        nd_core1_bridge_service();      /* SD I/O for core-1 storage + char printf */
        nd_terminal_backend_service();  /* terminal TX -> connected console line */
#if NDM_ENABLE_FAT
        nd_hdlc_backend_service();      /* a frame or room for one: wake the link */
#endif
        nd_mcl_service();               /* BMCL~ seen by core 1: console + listeners */
        /* A disc command wakes it at once; the characters every 1 ms. */
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1));
    }
}

void nd_busloop_start(void)
{
    /* Init the transport + bridges + devices (all core-safe) BEFORE the tasks
     * run. Both tasks are created here; the SMP scheduler starts them when
     * vTaskStartScheduler() runs. */
    nd_bus_virtual_init();
    nd_core1_bridge_init();
    g_wake_alarm = (uint)timer_hardware_alarm_claim_unused(timer1_hw, true);
    nd_core1_bridge_signals(sd_requested, sd_answered);
    nd_devices_init();
    nd_devices_set_wake(disc_wake_core1);
#if ND_REAL_PINS
    nd_real_bus_init();   /* every ND-bus GPIO to its SAFE state before driving */
#endif

    /* The bus loop: PINNED to core 1. High priority + never-blocking means it
     * owns core 1 exclusively, so no other (core-0) task ever runs there - which
     * is what keeps the ndm_dbg core-1 SPSC a single producer. */
    xTaskCreateAffinitySet(busloop_task, "busloop",
                           ND_BUSTASK_STACK / sizeof(StackType_t),
                           NULL, ND_BUSTASK_PRIO, CORE1_MASK, &g_bustask);

    /* The controllers' work: PINNED to core 0. */
    xTaskCreateAffinitySet(disc_task, "discs",
                           ND_DISCTASK_STACK / sizeof(StackType_t),
                           NULL, ND_DISCTASK_PRIO, CORE0_MASK, &g_disctask);

    /* The bridge service: PINNED to core 0 (does FatFs/SD + printf). */
    xTaskCreateAffinitySet(busloop_service_task, "bussvc",
                           ND_BUSSVC_STACK / sizeof(StackType_t),
                           NULL, ND_BUSSVC_PRIO, CORE0_MASK, &g_svctask);
}
