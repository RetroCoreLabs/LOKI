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
** only) and docs/TESTING.md (was HOST-TESTABILITY.md).                            **
***************************************************************************/
#ifndef NDM_HOST_SHIM_HARDWARE_SYNC_H
#define NDM_HOST_SHIM_HARDWARE_SYNC_H

/* Compiler barrier: forbid the compiler reordering loads/stores across it.
 * Sufficient on a single-threaded host - no hardware fence is needed because
 * there is no second core observing the ring. */
#if defined(__GNUC__) || defined(__clang__)
#define __dmb() __asm__ __volatile__("" ::: "memory")
#else
#define __dmb() ((void)0)
#endif

#endif /* NDM_HOST_SHIM_HARDWARE_SYNC_H */
