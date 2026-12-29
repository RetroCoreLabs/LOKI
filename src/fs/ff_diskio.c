/**************************************************************************
** FatFs <-> SD glue (the diskio layer FatFs calls out to)               **
**                                                                       **
** FatFs ships source/diskio.c as a SAMPLE only - it is not compiled in;  **
** this file is the real implementation for our one volume (the BB48R's   **
** on-board microSD over SPI1). Signatures must match diskio.h exactly.   **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include "ff.h"
#include "diskio.h"
#include "sd_spi.h"

/* We have exactly one volume (FF_VOLUMES 1). */
#define DEV_SD  0

DSTATUS disk_status(BYTE pdrv)
{
    if (pdrv != DEV_SD)
        return STA_NOINIT;
    return sd_present() ? 0 : STA_NOINIT;
}

DSTATUS disk_initialize(BYTE pdrv)
{
    if (pdrv != DEV_SD)
        return STA_NOINIT;

    /* Only from f_mount() and f_mkfs() in ndm_fs.c, when nobody uses the card.
     * It starts the card again, so a mount after a card swap finds the new one. */
    if (!sd_init())
        return STA_NOINIT;

    return 0;
}

DRESULT disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != DEV_SD)
        return RES_PARERR;
    if (!sd_present())
        return RES_NOTRDY;

    return sd_read_blocks(buff, (uint32_t)sector, (uint32_t)count)
               ? RES_OK : RES_ERROR;
}

#if FF_FS_READONLY == 0

DRESULT disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    if (pdrv != DEV_SD)
        return RES_PARERR;
    if (!sd_present())
        return RES_NOTRDY;

    return sd_write_blocks(buff, (uint32_t)sector, (uint32_t)count)
               ? RES_OK : RES_ERROR;
}

#endif

DRESULT disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    if (pdrv != DEV_SD)
        return RES_PARERR;

    switch (cmd)
    {
    case CTRL_SYNC:
        return sd_sync() ? RES_OK : RES_ERROR;

    case GET_SECTOR_COUNT:
        if (sd_sector_count() == 0)
            return RES_ERROR;
        *(LBA_t *)buff = (LBA_t)sd_sector_count();
        return RES_OK;

    case GET_SECTOR_SIZE:
        *(WORD *)buff = 512;
        return RES_OK;

    case GET_BLOCK_SIZE:
        /* Erase-block size in sectors. We do not read it out of the CSD, so
         * report 1 - the honest "unknown". It only affects f_mkfs alignment
         * (the console's `format`, only on the user's explicit order). */
        *(DWORD *)buff = 1;
        return RES_OK;

    default:
        return RES_PARERR;
    }
}

#if FF_FS_NORTC == 0
#error "FF_FS_NORTC must be 1 - this board has no RTC (see get_fattime below)"
#endif

/*
 * With FF_FS_NORTC 1, FatFs uses the FF_NORTC_* constants from ffconf.h for
 * timestamps and never calls get_fattime(). Deliberate: the BB48R has no RTC
 * and no battery, so any timestamp we invented would be a lie that then gets
 * written into the user's directory entries. A fixed, obviously-constant date
 * is more honest than a plausible wrong one.
 *
 * If an RTC is ever added (or time is fetched over the console), set
 * FF_FS_NORTC 0 and implement get_fattime() here.
 */
