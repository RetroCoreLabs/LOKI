/**************************************************************************
** ND DEVICE LOCK - see nd_dev_lock.h.                                     **
**                                                                        **
** A pico-sdk spin lock (on the RP2350 two exclusive-access instructions in  **
** SRAM, no kernel) with two additions:                                    **
**   nesting  a core that has it may take it again                         **
**   order    core 0 does not go for it while core 1 is waiting. The SDK's  **
**            lock has no order: a disc side that takes it again and again  **
**            could win several times in a row, and the ND-100 waits.       **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdbool.h>
#include <stddef.h>

#include "pico/stdlib.h"
#include "hardware/sync.h"
#include "hardware/structs/m33.h"      /* this core's clock counter */

#include "nd_dev_lock.h"

#define NOBODY 0xFFu

static spin_lock_t       *g_spin;
static volatile uint8_t   g_owner = NOBODY;     /* core number; only the owner writes it */
static uint32_t           g_depth;              /* only touched by the owner */
static volatile bool      g_bus_waits;          /* core 1 wants it: core 0 stands back */
static uint32_t           g_count;
static volatile uint32_t  g_wait_max;

void nd_dev_lock_init(void)
{
    if (g_spin == NULL)
        g_spin = spin_lock_init((uint)spin_lock_claim_unused(true));
}

uint32_t nd_dev_lock(void *ctx)
{
    const uint32_t was  = save_and_disable_interrupts();
    const uint8_t  core = (uint8_t)get_core_num();

    (void)ctx;
    /* The other core can never make this true: only this core writes its own
     * number, and with interrupts off nothing else runs here. */
    if (__atomic_load_n(&g_owner, __ATOMIC_RELAXED) == core)
    {
        g_depth++;
        return was;
    }
    if (core == 1u)
    {
        const uint32_t t0 = m33_hw->dwt_cyccnt;
        uint32_t d;

        __atomic_store_n(&g_bus_waits, true, __ATOMIC_RELAXED);
        spin_lock_unsafe_blocking(g_spin);
        __atomic_store_n(&g_bus_waits, false, __ATOMIC_RELAXED);
        d = m33_hw->dwt_cyccnt - t0;
        if (d > g_wait_max)
            g_wait_max = d;
    }
    else
    {
        while (__atomic_load_n(&g_bus_waits, __ATOMIC_RELAXED))
            tight_loop_contents();
        spin_lock_unsafe_blocking(g_spin);
    }
    __atomic_store_n(&g_owner, core, __ATOMIC_RELAXED);
    g_depth = 1u;
    g_count++;
    return was;
}

void nd_dev_unlock(void *ctx, uint32_t was)
{
    (void)ctx;
    if (--g_depth == 0u)
    {
        __atomic_store_n(&g_owner, NOBODY, __ATOMIC_RELAXED);
        spin_unlock_unsafe(g_spin);
    }
    restore_interrupts(was);
}

uint32_t nd_dev_lock_wait_max(void)
{
    const uint32_t m = g_wait_max;

    g_wait_max = 0u;
    return m;
}

uint32_t nd_dev_lock_count(void)
{
    return g_count;
}

uint32_t nd_dev_lock_depth(void)
{
    return g_depth;
}
