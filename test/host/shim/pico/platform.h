/**************************************************************************
** HOST SHIM - pico/platform.h                                           **
**                                                                       **
** The firmware wraps its hot bus-loop functions in __not_in_flash_func / **
** __time_critical_func so the linker copies them into SRAM (no flash-XIP  **
** stall on the 8 us bus cycle - see docs/ARCHITECTURE.md (SRAM          **
** placement)                                                            **
** sec 6a). Off-target that placement is meaningless, so the macros        **
** collapse to identity: the function keeps its name and body, nothing is  **
** relocated. This lets nd_bus_gpio.c's __not_in_flash_func(bd_read24) etc. **
** compile unchanged on the host.                                          **
**                                                                       **
** Host-only include path; the real pico-sdk header wins in firmware       **
** builds. See test/host/CMakeLists.txt.                                   **
***************************************************************************/
#ifndef NDM_HOST_SHIM_PICO_PLATFORM_H
#define NDM_HOST_SHIM_PICO_PLATFORM_H

/* Identity: no SRAM relocation off-target. */
#ifndef __not_in_flash_func
#define __not_in_flash_func(func_name)   func_name
#endif
#ifndef __time_critical_func
#define __time_critical_func(func_name)  func_name
#endif

#ifdef NDM_HOST_THREADS
/* test_two_cores.c: each core is a thread. */
#include <sched.h>
extern _Thread_local unsigned g_shim_core;
#define get_core_num()          g_shim_core
#define tight_loop_contents()   ((void)sched_yield())
#else
/* The other tests are one thread: the bus core. */
#define get_core_num()          1u
#define tight_loop_contents()   ((void)0)
#endif

#endif /* NDM_HOST_SHIM_PICO_PLATFORM_H */
