/**************************************************************************
** BUS DEBUG LOG FILE SINK - /log.txt on the SD card, PSRAM-cached        **
**                                                                        **
** Phase "log sink" of docs/OBSERVABILITY.md (was BUS-DEBUG-LOGGER.md):  **
** an ALWAYS-CAPTURE                                                     **
** sink that is independent of the interactive `dump`/`dash` views. When    **
** on, every rendered event is appended (as a timestamped text line) to     **
** /log.txt so activity survives past the scrollback - useful for headless  **
** bus bring-up where nobody is watching the terminal.                      **
**                                                                        **
** WHY A RING + A FLUSH TASK: the SD write path (SPI, FatFs) can stall for  **
** many milliseconds. If the debug consumer wrote straight to the card it   **
** would stall folding and drop bus events. Instead the consumer copies     **
** each formatted line into a big byte ring (in PSRAM when available - 8 MB **
** of headroom - else a small SRAM fallback), and a separate low-priority   **
** flush task drains the ring to the card in batches. A burst is absorbed   **
** by the ring; only a sustained overrun (ring full) drops, and that is     **
** counted and reported, never silent.                                      **
**                                                                        **
** SPSC: the ring has exactly ONE writer (the debug consumer task) and ONE  **
** reader (the flush task). head is owned by the writer, tail by the reader **
** - 32-bit aligned index loads are atomic on the Cortex-M33, so no lock is **
** needed. Core 0 only (FatFs + SD are core-0).                             **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_DBGLOG_H
#define NDM_DBGLOG_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#if NDM_ENABLE_DEBUG && NDM_ENABLE_FAT

/** Allocate the ring (PSRAM if present, else SRAM) and start the flush task.
 *  Call once from ndm_dbg_init(). Idempotent. */
void ndm_dbglog_init(void);

/** Turn logging ON: open /log.txt for append. @return false if the card/file
 *  is unavailable (logging stays off). */
bool ndm_dbglog_start(void);

/** Turn logging OFF: flush the ring and close the file. */
void ndm_dbglog_stop(void);

/** True while logging is on. */
bool ndm_dbglog_active(void);

/** Push one already-formatted text line (no trailing CR/LF needed) into the
 *  ring. Wait-free for the caller: if the ring is full the line is DROPPED and
 *  counted (never blocks the consumer). No-op when logging is off. */
void ndm_dbglog_write(const char *line);

/** Snapshot the sink's counters for the `log` status line. Any pointer may be
 *  NULL. ring_used/ring_size are bytes; in_psram tells which arena is in use. */
void ndm_dbglog_stats(uint32_t *bytes_written, uint32_t *dropped,
                      uint32_t *ring_used, uint32_t *ring_size,
                      bool *in_psram);

#else  /* feature needs BOTH the debug logger AND the FAT card */

/* Stubs so the debug consumer can call unconditionally in a FAT-less build. */
#define ndm_dbglog_init()        ((void)0)
#define ndm_dbglog_write(line)   ((void)(line))
static inline bool ndm_dbglog_active(void) { return false; }

#endif /* NDM_ENABLE_DEBUG && NDM_ENABLE_FAT */

#ifdef __cplusplus
}
#endif

#endif /* NDM_DBGLOG_H */
