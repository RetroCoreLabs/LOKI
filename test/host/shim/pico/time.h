/**************************************************************************
** HOST SHIM - pico/time.h                                               **
**                                                                       **
** The firmware uses time_us_64() from <pico/time.h> as the free-running  **
** HAL tick counter (nd_ndmem.c, nd_devices.c). The device cores only ever **
** compare DIFFERENCES of this counter (never assume a rate - see          **
** nd_bus_hal.h), so on the host a strictly-monotonic dummy counter that   **
** advances one unit per call is a faithful stand-in. Deterministic, which **
** is exactly what a unit test wants.                                     **
**                                                                       **
** Host-only include path; the real pico-sdk header wins in firmware       **
** builds. See test/host/CMakeLists.txt.                                  **
***************************************************************************/
#ifndef NDM_HOST_SHIM_PICO_TIME_H
#define NDM_HOST_SHIM_PICO_TIME_H

#include <stdint.h>

/* Monotonic, deterministic, one tick per call. Enough for elapsed-time
 * comparisons in the cores; no wall-clock meaning (mirrors the real HAL). */
static inline uint64_t time_us_64(void)
{
    static uint64_t t = 0;
    return __atomic_add_fetch(&t, 1u, __ATOMIC_RELAXED);    /* test_two_cores.c has threads */
}

#endif /* NDM_HOST_SHIM_PICO_TIME_H */
