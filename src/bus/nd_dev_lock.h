/**************************************************************************
** ND DEVICE LOCK - between the bus side (core 1) and the disc side (core 0) **
**                                                                        **
** Core 1 owns the ND-100 bus: it answers every register access itself, on **
** the controllers' own data in SRAM. Core 0 does the controllers' work     **
** (nd_devices_tick_step). Both use the same data, so both take this lock:  **
**   bus side   for one register access, one DMA word                       **
**   disc side  for a fixed handful of stores (nd_bus_hal.h, lock)          **
** The bus never waits longer than one such handful: whoever holds the lock **
** has its interrupts off, and core 0 lets core 1 go first when both want   **
** it (nd_dev_lock.c).                                                      **
**                                                                        **
** What is done with the lock held must run from SRAM and touch no PSRAM:   **
** the other core would wait for the flash or the PSRAM too.                **
**                                                                        **
** The arguments are those of nd_bus_hal.lock/unlock. May be nested.        **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef ND_DEV_LOCK_H
#define ND_DEV_LOCK_H

#include <stdint.h>

/** Before the first use, on one core. May be called again. */
void nd_dev_lock_init(void);

uint32_t nd_dev_lock(void *ctx);
void     nd_dev_unlock(void *ctx, uint32_t was);

/** Longest wait of core 1 for the lock, in processor clocks, since the last
 *  call of this function. */
uint32_t nd_dev_lock_wait_max(void);

/** Times taken, and how deep it is held now: for the tests. */
uint32_t nd_dev_lock_count(void);
uint32_t nd_dev_lock_depth(void);

#endif /* ND_DEV_LOCK_H */
