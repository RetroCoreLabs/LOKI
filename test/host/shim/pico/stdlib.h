/**************************************************************************
** HOST SHIM - pico/stdlib.h                                             **
**                                                                       **
** nd_bus_gpio.c includes <pico/stdlib.h> for busy_wait_us() - the short  **
** settle waits between latch chunk ops. On the host there is no wall      **
** clock and the model is untimed (sequencing, not timing, is what the     **
** host tier proves - see docs/TANG-RIG.md (was TANG-LATCH-EMULATION.md) **
** sec 7.5                                                               **
** gotcha 4), so busy_wait_us is a no-op. In a future Verilator "simPico"  **
** binding this same call becomes the sim/RTL clock-advance point.         **
**                                                                       **
** Also pulls the platform shim (__not_in_flash_func) and the fixed-width  **
** integer / bool types the firmware headers expect from the sdk umbrella. **
**                                                                       **
** Host-only include path; the real pico-sdk header wins in firmware.      **
***************************************************************************/
#ifndef NDM_HOST_SHIM_PICO_STDLIB_H
#define NDM_HOST_SHIM_PICO_STDLIB_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "pico/platform.h"    /* __not_in_flash_func identity */

/* Untimed on the host: sequencing is validated, not nanosecond timing. */
void busy_wait_us(uint64_t delay_us);

#endif /* NDM_HOST_SHIM_PICO_STDLIB_H */
