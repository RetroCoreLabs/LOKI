/**************************************************************************
** COPY A FILE ON THE CARD - the loop behind `copy` in the `dos` shell,   **
** with somebody told how far it is, who can also stop it.                **
**                                                                        **
** A 75 MB disc takes four minutes: without a sign of life LOKI looks     **
** hung. No console and no RTOS in here, so the host tests run it on the  **
** real FatFs with a card in memory (test_file_fat.c).                    **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_COPY_H
#define NDM_COPY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "ff.h"

typedef enum ndm_copy_end
{
    NDM_COPY_DONE,
    NDM_COPY_STOPPED,       /**< `step` said so */
    NDM_COPY_FULL,          /**< no more room on the card */
    NDM_COPY_READ_ERROR,
    NDM_COPY_WRITE_ERROR
} ndm_copy_end;

/** Called after every buffer. @return false to stop the copy. */
typedef bool (*ndm_copy_step)(void *ctx, uint64_t done, uint64_t total);

/**
 * Copies all of `in` to `out`, both open and at their beginning. Closes neither.
 * @param done gets the bytes written
 * @param fr   gets FatFs's own answer, for the two errors
 */
ndm_copy_end ndm_copy_run(FIL *in, FIL *out, void *buf, UINT size, ndm_copy_step step, void *ctx,
                          uint64_t *done, FRESULT *fr);

/** "12.5 of 75.0 MB, 16%, 3 min 10 s left". The time is from the speed so far. */
void ndm_copy_line(char *out, size_t size, uint64_t done, uint64_t total, uint32_t ms);

#endif /* NDM_COPY_H */
