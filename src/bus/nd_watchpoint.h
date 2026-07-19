/**************************************************************************
** nd_watchpoint.h - self-hosted Cortex-M33 DWT write-watchpoints           **
**                                                                          **
** Task #4 hunt tool. Traps the CPU store(s) that corrupt watched 4-byte    **
** words WITHOUT any external SWD probe, using the M33's own DWT unit + the  **
** DebugMonitor exception. Supports up to ND_WP_MAX comparators so we can    **
** watch BOTH candidate corruption targets at once (e.g. g_devs[0].dev and   **
** g_devs[0].dev->vt) instead of guessing one and reflashing. See the long   **
** comment block in nd_watchpoint.c for the verified register spec + limits. **
***************************************************************************/
#ifndef ND_WATCHPOINT_H
#define ND_WATCHPOINT_H

#include <stdint.h>

/* How many DWT comparators we drive. RP2350's M33 has at least comp0+comp1
 * (it may be a Reduced 2-comparator DWT); both support data-address match. */
#define ND_WP_MAX 2u

/* Latched record of the FIRST write that tripped a comparator, per (core,comp). */
typedef struct
{
    uint32_t hits;   /* times this comparator fired on this core (0 = never)   */
    uint32_t pc;     /* stacked return PC - AT or JUST PAST the storing insn   */
    uint32_t addr;   /* the address that was being watched                     */
    uint32_t value;  /* word value read back at addr inside the handler        */
    uint32_t lr;     /* EXC_RETURN (bit2 = which stack, bit4 = FP frame)       */
    uint32_t xpsr;   /* stacked xPSR of the interrupted context                */
} nd_wp_capture;

/* Arm comparator `comp` (0..ND_WP_MAX-1) as a one-shot WRITE watchpoint on the
 * CURRENT core for the 4-byte word at `addr` (must be 4-byte aligned). The DWT
 * is banked per core, so call this ON every core whose stores you want to catch
 * (core 0 in nd_devices_init, core 1 at the top of busloop_task). */
void nd_wp_arm_write(unsigned comp, volatile void *addr);

/* Prove the mechanism fires on THIS silicon/state: arm comp0 on an internal
 * dummy, write it, check the trap ran. Returns 1 on PASS. FAIL => the route is
 * blocked (Secure-debug gating or the store was under PRIMASK), so a later
 * "0 hits" cannot be trusted. Leaves comp0 disarmed and its hit count 0. */
int nd_wp_selftest(void);

/* Read the latched capture for a (core, comp). */
const nd_wp_capture *nd_wp_get(unsigned core, unsigned comp);

/* Print self-test result + any captures (called from the `info` command). */
void nd_wp_print_status(void);

#endif /* ND_WATCHPOINT_H */
