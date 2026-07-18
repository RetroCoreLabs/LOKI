/**************************************************************************
** ND MEMORY (virtual) + DMA HAL - the "other side" of a DMA transfer     **
**                                                                        **
** A DMA device is a bus master: it moves words between its own buffer and **
** ND-100 MEMORY. On real hardware that memory is the ND-100's RAM reached **
** over the bus; in the virtual harness it is a small RAM window here, and  **
** the nd_bus_hal dma_start/dma_poll callbacks (which nd_dma_engine drives   **
** one word per tick) read/write it. This lets a full floppy DMA read run  **
** end to end - command block in "ND memory", data DMAed back into it -     **
** with NO pins. The gpio backend will later point the same engine at the   **
** real bus instead.                                                       **
**                                                                        **
** WORD-addressed (ND memory is 16-bit words). Out-of-range accesses are    **
** ignored (reads return 0) and flagged as a DMA error, mirroring "no       **
** memory contact".                                                        **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef ND_NDMEM_H
#define ND_NDMEM_H

#include <stdint.h>
#include <stdbool.h>

#include "nd_bus_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Size of the virtual ND-memory window, in 16-bit words. Big enough for a
 * command block + a few data blocks; kept modest to stay in SRAM. */
#define ND_NDMEM_WORDS 8192u

/** Zero the window. Call once at boot. */
void nd_ndmem_init(void);

/** Word read/write (bounds-checked: out-of-range read = 0, write ignored). */
uint16_t nd_ndmem_read(uint32_t word_addr);
void     nd_ndmem_write(uint32_t word_addr, uint16_t value);

/** The DMA HAL (dma_start/dma_poll/dma_busy + ticks) over this memory, to
 *  hand to nd_dma_engine_init. */
const nd_bus_hal *nd_ndmem_dma_hal(void);

#ifdef __cplusplus
}
#endif

#endif /* ND_NDMEM_H */
