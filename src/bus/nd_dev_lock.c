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

typedef struct
{
    spin_lock_t       *spin;
    volatile uint8_t   owner;           /* core number; only the owner writes it */
    volatile bool      bus_waits;       /* core 1 wants it: core 0 stands back */
    uint32_t           depth;           /* only touched by the owner */
    uint32_t           count;
    volatile uint32_t  wait_max;
} two_core_lock;

static two_core_lock g_dev = { .owner = NOBODY };   /* the controllers' data */
static two_core_lock g_ram = { .owner = NOBODY };   /* the words of LOKI's own ND memory */

void nd_dev_lock_init(void)
{
    if (g_dev.spin == NULL)
        g_dev.spin = spin_lock_init((uint)spin_lock_claim_unused(true));
    if (g_ram.spin == NULL)
        g_ram.spin = spin_lock_init((uint)spin_lock_claim_unused(true));
}

static uint32_t take(two_core_lock *l)
{
    const uint32_t was  = save_and_disable_interrupts();
    const uint8_t  core = (uint8_t)get_core_num();

    /* The other core can never make this true: only this core writes its own
     * number, and with interrupts off nothing else runs here. */
    if (__atomic_load_n(&l->owner, __ATOMIC_RELAXED) == core)
    {
        l->depth++;
        return was;
    }
    if (core == 1u)
    {
        const uint32_t t0 = m33_hw->dwt_cyccnt;
        uint32_t d;

        __atomic_store_n(&l->bus_waits, true, __ATOMIC_RELAXED);
        spin_lock_unsafe_blocking(l->spin);
        __atomic_store_n(&l->bus_waits, false, __ATOMIC_RELAXED);
        d = m33_hw->dwt_cyccnt - t0;
        if (d > l->wait_max)
            l->wait_max = d;
    }
    else
    {
        while (__atomic_load_n(&l->bus_waits, __ATOMIC_RELAXED))
            tight_loop_contents();
        spin_lock_unsafe_blocking(l->spin);
    }
    __atomic_store_n(&l->owner, core, __ATOMIC_RELAXED);
    l->depth = 1u;
    l->count++;
    return was;
}

static void give(two_core_lock *l, uint32_t was)
{
    if (--l->depth == 0u)
    {
        __atomic_store_n(&l->owner, NOBODY, __ATOMIC_RELAXED);
        spin_unlock_unsafe(l->spin);
    }
    restore_interrupts(was);
}

uint32_t nd_dev_lock(void *ctx)
{
    (void)ctx;
    return take(&g_dev);
}

void nd_dev_unlock(void *ctx, uint32_t was)
{
    (void)ctx;
    give(&g_dev, was);
}

uint32_t nd_ram_lock(void)
{
    return take(&g_ram);
}

void nd_ram_unlock(uint32_t was)
{
    give(&g_ram, was);
}

uint32_t nd_dev_lock_wait_max(void)
{
    const uint32_t m = g_dev.wait_max;

    g_dev.wait_max = 0u;
    return m;
}

uint32_t nd_dev_lock_count(void)
{
    return g_dev.count;
}

uint32_t nd_dev_lock_depth(void)
{
    return g_dev.depth + g_ram.depth;
}
