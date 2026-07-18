/**************************************************************************
** PSRAM HEAP for the ndfs module (decision 6)                            **
**                                                                        **
** A small, self-contained first-fit heap over a dedicated PSRAM region,   **
** used ONLY by the ndfs library + glue (their malloc/free/realloc/calloc  **
** are redirected here at compile time - see the CMake COMPILE_DEFINITIONS).**
** ndfs mount metadata (allocation bitmap + object table) can reach ~MB on  **
** a full Winchester; keeping it off the SRAM heap protects the rest of the **
** firmware. No locking: ndfs is core-0 single-task (concurrency rule §3c). **
**                                                                        **
** If PSRAM is unavailable (or the board declares none), every call falls   **
** back to the system heap, so the module still runs - just from SRAM.      **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_PSRAM_HEAP_H
#define NDM_PSRAM_HEAP_H

#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Signatures MUST match stdlib exactly - the ndfs TUs get -Dmalloc=... etc. so
 * their <stdlib.h> declarations become declarations of these. */
void *ndm_psheap_malloc(size_t size);
void  ndm_psheap_free(void *ptr);
void *ndm_psheap_realloc(void *ptr, size_t size);
void *ndm_psheap_calloc(size_t nmemb, size_t size);

/** Snapshot for diagnostics. `in_psram` is false when running the SRAM
 *  fallback. Any pointer may be NULL. */
void  ndm_psheap_stats(size_t *used_bytes, size_t *total_bytes, bool *in_psram);

#ifdef __cplusplus
}
#endif

#endif /* NDM_PSRAM_HEAP_H */
