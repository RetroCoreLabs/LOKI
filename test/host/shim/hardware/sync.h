/**************************************************************************
** HOST SHIM - hardware/sync.h                                           **
**                                                                       **
** The RP2350 firmware includes <hardware/sync.h> only for __dmb(), the  **
** cross-core data-memory barrier used by nd_spsc.h. On the host the unit **
** tests are single-threaded, so there is no other core to order against  **
** and the barrier can collapse to a plain compiler barrier (or nothing). **
**                                                                       **
** This header exists ONLY so the identical firmware .c/.h compiles on    **
** the host with no #ifdef in the source. It is NEVER on the firmware     **
** include path - the real pico-sdk header wins there. See                **
** test/host/CMakeLists.txt (the shim/ dir is prepended for host builds   **
** only) and docs/TESTING.md (was HOST-TESTABILITY.md).                  **
***************************************************************************/
#ifndef NDM_HOST_SHIM_HARDWARE_SYNC_H
#define NDM_HOST_SHIM_HARDWARE_SYNC_H

/* Compiler barrier: forbid the compiler reordering loads/stores across it.
 * Sufficient on a single-threaded host - no hardware fence is needed because
 * there is no second core observing the ring. */
#if defined(NDM_HOST_THREADS)
#define __dmb() __atomic_thread_fence(__ATOMIC_SEQ_CST)
#elif defined(__GNUC__) || defined(__clang__)
#define __dmb() __asm__ __volatile__("" ::: "memory")
#else
#define __dmb() ((void)0)
#endif

/* The two-core lock (nd_dev_lock.c): one thread here, so it is always free. A
 * second taking without a release would hang on the board: say so and stop. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
typedef unsigned int uint;
typedef volatile uint8_t spin_lock_t;
static inline int spin_lock_claim_unused(int required) 
{
    static int next;                            /* each caller its own, as on the chip */

    (void)required;
    return next++;
}
static inline spin_lock_t *spin_lock_init(uint n) { static spin_lock_t l[32]; return &l[n]; }
#ifdef NDM_HOST_THREADS
#include <sched.h>
static inline void spin_lock_unsafe_blocking(spin_lock_t *l)
{
    while (__atomic_exchange_n(l, 1u, __ATOMIC_ACQUIRE) != 0u)
        (void)sched_yield();
}
static inline void spin_unlock_unsafe(spin_lock_t *l) { __atomic_store_n(l, 0u, __ATOMIC_RELEASE); }
#else
static inline void spin_lock_unsafe_blocking(spin_lock_t *l)
{
    if (*l) { printf("TB_RESULT: FAIL (device lock taken twice)\n"); exit(1); }
    *l = 1u;
}
static inline void spin_unlock_unsafe(spin_lock_t *l) { *l = 0u; }
#endif
static inline uint32_t save_and_disable_interrupts(void) { return 0u; }
static inline void restore_interrupts(uint32_t was) { (void)was; }

#endif /* NDM_HOST_SHIM_HARDWARE_SYNC_H */
