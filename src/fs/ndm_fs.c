/**************************************************************************
** SHARED FAT MOUNT - see ndm_fs.h.                                       **
**                                                                        **
** Not thread-safe against itself: all callers are core-0 tasks and the    **
** console serialises them in practice. If two tasks ever mount/unmount    **
** concurrently, guard the count with a FreeRTOS mutex.                    **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include "ff.h"
#include "sd_spi.h"

#include "ndm_fs.h"

static FATFS g_fs;
static int   g_refcount = 0;

FRESULT ndm_fs_mount(void)
{
    FRESULT fr;

    if (g_refcount > 0)
    {
        g_refcount++;      /* already mounted - just add a reference */
        return FR_OK;
    }

    if (!sd_init())
        return FR_NOT_READY;

    fr = f_mount(&g_fs, "", 1);   /* opt=1: mount now, so a bad card fails here */
    if (fr == FR_OK)
        g_refcount = 1;
    return fr;
}

void ndm_fs_unmount(void)
{
    if (g_refcount <= 0)
        return;
    if (--g_refcount == 0)
        f_unmount("");       /* flush FAT + dir + buffers before the card can go */
}

bool ndm_fs_mounted(void)
{
    return g_refcount > 0;
}

FATFS *ndm_fs_get(void)
{
    return &g_fs;
}
