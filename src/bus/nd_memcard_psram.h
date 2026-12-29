/**************************************************************************
** ND MEMORY CARD ON LOKI - PSRAM storage + board self-test              **
**                                                                        **
** Gives the NDDeviceCore memory-card core (nd_memcard) its words in the  **
** BB48R module's 8 MB PSRAM: 1M words = 2 MB of ND memory, each word     **
** kept as 16 data bits + 6 check bits in 3 bytes (3 MB of PSRAM).        **
**                                                                        **
** Built only with NDM_ENABLE_MEMCARD. The device registry (nd_devices.c) **
** owns the nd_memcard instance and registers it for the ECCR IOX write;  **
** this file only provides the storage and the console self-test.         **
**                                                                        **
** The ND-100's memory cycles reach it through the PIO backend            **
** (nd_bus_pio.c, simulated only); the polled gpio backend ignores them.  **
** LOKI's own controllers reach it without the bus: the DMA engine moves  **
** their words straight to and from it.                                   **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef ND_MEMCARD_PSRAM_H
#define ND_MEMCARD_PSRAM_H

#include "nd_memcard.h"

/** Words of ND memory held in PSRAM: 1M words (64 units of 16K = 2 MB). */
#define NDM_MEMCARD_WORDS  (1u << 20)

/**
 * The storage callbacks for nd_memcard_init(). The first call clears all
 * words to zero (a never-written word must read as all-zero, see nd_memcard.h).
 */
const nd_memcard_store *nd_memcard_psram_store(void);

/** Console handler: `memcard [test]` - status, or the destructive self-test. */
void handle_memcard(const char *args);

#endif /* ND_MEMCARD_PSRAM_H */
