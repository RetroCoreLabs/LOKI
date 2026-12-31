/**************************************************************************
** COPY A FILE ON THE CARD - see ndm_copy.h.                              **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>

#include "ndm_copy.h"

ndm_copy_end ndm_copy_run(FIL *in, FIL *out, void *buf, UINT size, ndm_copy_step step, void *ctx,
                          uint64_t *done, FRESULT *fr)
{
    const uint64_t total = f_size(in);
    UINT rd, wr;

    *done = 0u;
    for (;;)
    {
        *fr = f_read(in, buf, size, &rd);
        if (*fr != FR_OK)
            return NDM_COPY_READ_ERROR;
        if (rd == 0u)
            break;
        *fr = f_write(out, buf, rd, &wr);
        *done += (*fr == FR_OK) ? wr : 0u;
        if (*fr != FR_OK)
            return NDM_COPY_WRITE_ERROR;
        /* A full card is not an error to FatFs: it writes less and says OK. */
        if (wr != rd)
            return NDM_COPY_FULL;
        if (!step(ctx, *done, total))
            return NDM_COPY_STOPPED;
    }
    /* The end of the file, its length and the card's map are written here. */
    *fr = f_sync(out);
    return (*fr == FR_OK) ? NDM_COPY_DONE : NDM_COPY_WRITE_ERROR;
}

/** Bytes as tenths of a MB. */
static unsigned long tenths(uint64_t bytes)
{
    return (unsigned long)((bytes * 10u) >> 20);
}

void ndm_copy_line(char *out, size_t size, uint64_t done, uint64_t total, uint32_t ms)
{
    const unsigned long d = tenths(done), t = tenths(total);
    const unsigned long left =
        (done > 0u && done < total) ? (unsigned long)(((total - done) * ms / done + 999u) / 1000u) : 0u;
    const unsigned long percent = (total > 0u) ? (unsigned long)(done * 100u / total) : 100u;
    int n = snprintf(out, size, "%lu.%lu of %lu.%lu MB, %lu%%, ", d / 10u, d % 10u, t / 10u, t % 10u, percent);

    if (n < 0 || (size_t)n >= size)
        return;
    if (left >= 60u)
        (void)snprintf(out + n, size - (size_t)n, "%lu min %lu s left", left / 60u, left % 60u);
    else
        (void)snprintf(out + n, size - (size_t)n, "%lu s left", left);
}
