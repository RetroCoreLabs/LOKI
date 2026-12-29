/**************************************************************************
** SHARED FAT MOUNT - see ndm_fs.h.                                       **
**                                                                        **
** The count and the start of the card are guarded by a mutex: the console, **
** the discs, the file transfer and the log all mount and unmount.         **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include "FreeRTOS.h"
#include "semphr.h"

#include "ff.h"
#include "sd_spi.h"

#include "ndm_fs.h"

static FATFS g_fs;
static int   g_refcount = 0;

static SemaphoreHandle_t g_lock;

void ndm_fs_init(void)
{
    g_lock = xSemaphoreCreateMutex();
    configASSERT(g_lock != NULL);
}

static void lock(void)
{
    (void)xSemaphoreTake(g_lock, portMAX_DELAY);
}

static void unlock(void)
{
    (void)xSemaphoreGive(g_lock);
}

FRESULT ndm_fs_mount(void)
{
    FRESULT fr = FR_OK;

    lock();
    if (g_refcount > 0)
        g_refcount++;      /* already mounted - just add a reference */
    else if (!sd_init())
        fr = FR_NOT_READY;
    else
    {
        fr = f_mount(&g_fs, "", 1);   /* opt=1: mount now, so a bad card fails here */
        if (fr == FR_OK)
            g_refcount = 1;
    }
    unlock();
    return fr;
}

void ndm_fs_unmount(void)
{
    lock();
    if (g_refcount > 0 && --g_refcount == 0)
        f_unmount("");       /* flush FAT + dir + buffers before the card can go */
    unlock();
}

bool ndm_fs_card_present(void)
{
    bool ok;

    lock();
    /* A start in the middle of somebody's block would spoil it. */
    ok = (g_refcount > 0) ? sd_present() : sd_init();
    unlock();
    return ok;
}

FRESULT ndm_fs_format(void *work, UINT len)
{
    static const MKFS_PARM any = { FM_ANY, 0, 0, 0, 0 };   /* FatFs picks type and cluster size */

    FRESULT fr;

    lock();
    if (g_refcount > 0)
        fr = FR_LOCKED;        /* open files would write into the new volume */
    else if (!sd_init())
        fr = FR_NOT_READY;
    else
        fr = f_mkfs("", &any, work, len);
    unlock();
    return fr;
}

bool ndm_fs_mounted(void)
{
    return g_refcount > 0;
}

FATFS *ndm_fs_get(void)
{
    return &g_fs;
}
