/**************************************************************************
** nd_watchpoint.c - self-hosted DWT WRITE watchpoints (no external probe)  **
**                                                                          **
** Task #4: something writes a corrupt value into a device pointer          **
** (g_devs[i].dev / g_devs[i].dev->vt) or g_dma_engine.hal under DMA bursts, **
** and core 1 hangs when it next dereferences it. With NO SWD probe      **
** wired                                                                 **
** we use the Cortex-M33's own Data Watchpoint & Trace (DWT) unit: a         **
** comparator matches a STORE to a watched word and, via DEMCR.MON_EN (which **
** routes the watchpoint debug event to the DebugMonitor exception when no   **
** halting debugger is attached), raises DebugMonitor. The handler latches   **
** the culprit's PC, the value written and which core did it; `info` prints. **
**                                                                          **
** We drive up to ND_WP_MAX comparators so both candidate targets can be     **
** watched at once (the array slot g_devs[0].dev AND the vtable field        **
** g_devs[0].dev->vt) - the hang is a bad vtable CALL, which faults      **
** whether                                                               **
** the dev pointer or the vt pointer was clobbered.                          **
**                                                                          **
** Register spec VERIFIED against the ARMv8-M ARM (DDI0553A.l):             **
**   D1.2.62 DWT_FUNCTIONn: MATCH[3:0], ACTION[5:4], DATAVSIZE[11:10],       **
**   MATCHED[24] (read-to-clear). WRITE watch on a word =                    **
**     MATCH 0b0101 (data addr, writes) | ACTION 0b01<<4 | DATAVSIZE 0b10<<10**
**     = 0x815. (ARMv8-M is NOT the v7-M 0x5/0x6/0x7 scheme - write=0b0101.) **
**   D1.2.36 DEMCR: TRCENA[24] master-enable, MON_EN[16] route, SDME[20] sec.**
**   B11.4/B12.2.2: watchpoints are ASYNCHRONOUS debug events.               **
**                                                                          **
** ARCHITECTURAL LIMITS (physics, not bugs):                                **
**   * DWT sees PROCESSOR accesses ONLY - a hardware DMA/PIO write is        **
**     invisible, so "corruption but 0 hits" means the writer is not the CPU.**
**   * ASYNCHRONOUS: the captured PC is AT or JUST PAST the store - look one **
**     store back from it.                                                   **
**   * A store under PRIMASK (__disable_irq) is deferred (imprecise). A store **
**     under BASEPRI (FreeRTOS critical) IS precise, since DebugMonitor runs **
**     at the highest priority (0).                                          **
***************************************************************************/
#include "nd_watchpoint.h"

#include <stdio.h>           /* printf */
#include "pico/stdlib.h"     /* get_core_num() */

/* --- raw Cortex-M33 debug registers (CMSIS-free to avoid include churn) --- */
#define REG32(a)      (*(volatile uint32_t *)(uintptr_t)(a))
#define DWT_BASE      0xE0001000UL
#define DWT_COMPn(n)  REG32(DWT_BASE + 0x20UL + 0x10UL * (n))  /* address to match  */
#define DWT_MASKn(n)  REG32(DWT_BASE + 0x24UL + 0x10UL * (n))  /* 0 = exact         */
#define DWT_FUNCn(n)  REG32(DWT_BASE + 0x28UL + 0x10UL * (n))  /* function/control  */
#define DEMCR         REG32(0xE000EDFCUL)
#define DFSR          REG32(0xE000ED30UL)
#define SHPR3         REG32(0xE000ED20UL)   /* PRI_12 (DebugMonitor) in bits [7:0] */

#define DEMCR_TRCENA  (1UL << 24)
#define DEMCR_MON_EN  (1UL << 16)
#define DEMCR_SDME    (1UL << 20)   /* Secure DebugMonitor enable (RO/WI if secure
                                     * debug not authorised - self-test flags that). */
#define DWT_FUNC_WRITE_WORD  ((0x2UL << 10) | (0x1UL << 4) | 0x5UL)  /* 0x815 */
#define DWT_FUNC_MATCHED     (1UL << 24)   /* RO, read-to-clear: this comp matched */
#define DFSR_DWTTRAP         (1UL << 2)    /* write-1-clear */

static void barrier(void)
{
    __asm volatile("dsb 0xf" ::: "memory");
    __asm volatile("isb 0xf" ::: "memory");
}

/* All of this is per core: each core has a DWT and a DEMCR of its own. */
static volatile uint32_t g_watch_addr[2][ND_WP_MAX];   /* [core][comp] armed target */
static nd_wp_capture     g_cap[2][ND_WP_MAX];          /* [core][comp] first hit   */
static volatile int      g_selftest_done[2];
static volatile int      g_selftest_pass[2];
static volatile uint32_t g_selftest_var[2];            /* deliberate trip target   */
/* One for each core. It was one for both: core 0 came first and set it, so core 1
 * never switched its own DWT on, and a write by core 1 was never trapped. */
static volatile int      g_demcr_ready[2];

/* Enable DEMCR routing + DebugMonitor priority once per core. Idempotent. */
static void ensure_demcr(void)
{
    DEMCR |= DEMCR_TRCENA;               /* enable DWT FIRST (no matches without it) */
    barrier();
    /* A comparator can come out of a restart with a MATCHED mark from before it:
     * seen once, comparator 1 reported a hit in the self-test, before it was armed.
     * So: all off, and the marks read away, before a match can trap. */
    for (unsigned n = 0; n < ND_WP_MAX; n++)
    {
        DWT_FUNCn(n) = 0u;
        (void)DWT_FUNCn(n);
    }
    barrier();
    SHPR3  = (SHPR3 & ~0xFFUL);           /* DebugMonitor priority 0 = most precise  */
    DEMCR |= DEMCR_MON_EN | DEMCR_SDME;   /* route watchpoint -> DebugMonitor exc    */
    barrier();
    g_demcr_ready[get_core_num() & 1u] = 1;
}

/* C half of the DebugMonitor handler. `frame` points at the exception stack
 * frame of the interrupted context: [R0,R1,R2,R3,R12,LR,PC,xPSR]; frame[6]=PC.
 * Exception context - latch to plain globals only (no printf/locks). Called
 * (tail branch) from the naked isr_debugmonitor below. */
void nd_wp_debugmon_c(uint32_t *frame, uint32_t exc_return)
{
    unsigned core = get_core_num() & 1u;
    unsigned n;

    for (n = 0; n < ND_WP_MAX; n++)
    {
        uint32_t f = DWT_FUNCn(n);       /* reading also clears MATCHED (read-to-clear) */
        if (f & DWT_FUNC_MATCHED)
        {
            nd_wp_capture *c = &g_cap[core][n];
            if (c->hits == 0u)           /* latch only the FIRST offender per (core,comp) */
            {
                c->pc    = frame[6];
                c->xpsr  = frame[7];
                c->lr    = exc_return;
                c->addr  = g_watch_addr[core][n];
                c->value = c->addr ? REG32(c->addr) : 0u;
            }
            c->hits++;
            DWT_FUNCn(n) = 0u;           /* one-shot: disable this comp on THIS core */
        }
    }

    DFSR = DFSR_DWTTRAP;                 /* clear the DWT trap latch (write-1-clear) */
    barrier();
}

/* Naked: grab the pre-exception SP (MSP or PSP per EXC_RETURN bit 2) before a C
 * frame is built, pass it + EXC_RETURN to the C handler. Overrides pico-sdk's
 * weak vector `isr_debugmonitor` (crt0.S). */
__attribute__((naked)) void isr_debugmonitor(void)
{
    __asm volatile(
        "tst   lr, #4            \n"   /* EXC_RETURN[2]: 0 = MSP, 1 = PSP        */
        "ite   eq                \n"
        "mrseq r0, msp           \n"
        "mrsne r0, psp           \n"
        "mov   r1, lr            \n"   /* r1 = EXC_RETURN                        */
        "b     nd_wp_debugmon_c  \n"   /* r0 = frame pointer                     */
    );
}

void nd_wp_arm_write(unsigned comp, volatile void *addr)
{
    unsigned core = get_core_num() & 1u;

    if (comp >= ND_WP_MAX)
        return;
    if (!g_demcr_ready[core])
        ensure_demcr();

    g_watch_addr[core][comp] = (uint32_t)(uintptr_t)addr;

    DWT_FUNCn(comp) = 0u;                          /* disable while (re)programming  */
    DWT_COMPn(comp) = (uint32_t)(uintptr_t)addr;   /* the word-aligned data address  */
    DWT_MASKn(comp) = 0u;                          /* exact address, no range        */
    DWT_FUNCn(comp) = DWT_FUNC_WRITE_WORD;         /* data-addr write -> debug event */
    barrier();
}

int nd_wp_selftest(void)
{
    unsigned core = get_core_num() & 1u;

    g_cap[core][0].hits = 0u;

    nd_wp_arm_write(0u, &g_selftest_var[core]);
    g_selftest_var[core] = 0xA5A5A5A5u;       /* THIS store must trip comp0 */
    barrier();
    for (volatile int i = 0; i < 4000; i++)   /* let the async event be taken */
        __asm volatile("nop");

    g_selftest_pass[core] = (g_cap[core][0].hits > 0u);
    g_selftest_done[core] = 1;

    DWT_FUNCn(0u)       = 0u;           /* leave comp0 clean for the real arm */
    g_cap[core][0].hits = 0u;          /* reset so a real hit is unambiguous  */
    barrier();
    return g_selftest_pass[core];
}

const nd_wp_capture *nd_wp_get(unsigned core, unsigned comp)
{
    return &g_cap[core & 1u][comp % ND_WP_MAX];
}

void nd_wp_print_status(void)
{
    unsigned n, core;

    for (core = 0; core < 2u; core++)
    {
        printf("WATCHPT   CORE%u dwt self-test %s\r\n", core,
               g_selftest_done[core] ? (g_selftest_pass[core]
                                            ? "PASS"
                                            : "FAIL (no trap - secure-debug gated or PRIMASK)")
                                     : "not run");
        for (n = 0; n < ND_WP_MAX; n++)
            printf("WATCHPT   CORE%u comp%u watching 0x%08lx (write)\r\n",
                   core, n, (unsigned long)g_watch_addr[core][n]);
    }

    for (core = 0; core < 2u; core++)
        for (n = 0; n < ND_WP_MAX; n++)
        {
            const nd_wp_capture *c = &g_cap[core][n];
            if (c->hits)
                printf("WATCHPT   CORE%u comp%u  HIT x%lu  pc=0x%08lx (at/just past "
                       "store)  wrote=0x%08lx  xpsr=0x%08lx  lr=0x%08lx\r\n",
                       core, n, (unsigned long)c->hits, (unsigned long)c->pc,
                       (unsigned long)c->value, (unsigned long)c->xpsr,
                       (unsigned long)c->lr);
        }
}
