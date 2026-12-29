/**************************************************************************
** HOST TEST - ndm_fs.c: the SD card is started (reset) only while nobody **
** uses it. Entering `dos` or typing `info` once reset it under a file    **
** transfer, and the file was lost.                                       **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include "td_test.h"

#include "ndm_fs.h"
#include "sd_spi.h"
#include "FreeRTOS.h"

TickType_t  g_shim_ticks;

static int  g_inits, g_mounts, g_unmounts, g_mkfs;
static bool g_card = true, g_present;

bool sd_init(void)    { g_inits++; g_present = g_card; return g_card; }
bool sd_present(void) { return g_present; }

FRESULT f_mount(FATFS *fs, const TCHAR *path, BYTE opt)
{
    (void)path;
    (void)opt;
    if (fs == NULL)                 /* f_unmount() is f_mount(0, ...) */
        g_unmounts++;
    else
        g_mounts++;
    return FR_OK;
}
FRESULT f_mkfs(const TCHAR *path, const MKFS_PARM *opt, void *work, UINT len)
{
    (void)path; (void)opt; (void)work; (void)len;
    g_mkfs++;
    return FR_OK;
}

int main(void)
{
    unsigned char work[16];

    ndm_fs_init();
    /* nobody uses it: every look finds a card that was put in or taken out */
    CHECK_EQ(ndm_fs_card_present(), 1, "a card");
    CHECK_EQ(g_inits, 1, "looked for");
    g_card = false;
    CHECK_EQ(ndm_fs_card_present(), 0, "taken out");
    CHECK_EQ(ndm_fs_mount(), FR_NOT_READY, "no mount without one");
    CHECK_EQ(ndm_fs_mounted(), 0, "not mounted");
    g_card = true;

    /* a disc has it, then the console comes */
    CHECK_EQ(ndm_fs_mount(), FR_OK, "a disc's image");
    g_inits = 0;
    CHECK_EQ(ndm_fs_card_present(), 1, "the console looks");
    CHECK_EQ(ndm_fs_mount(), FR_OK, "and mounts");
    CHECK_EQ(ndm_fs_format(work, sizeof work), FR_LOCKED, "a format is refused");
    CHECK_EQ(g_inits, 0, "the card was not started again");
    CHECK_EQ(g_mounts, 1, "mounted once");
    CHECK_EQ(g_mkfs, 0, "nothing formatted");
    ndm_fs_unmount();
    CHECK_EQ(g_unmounts, 0, "the disc still has it");
    ndm_fs_unmount();
    CHECK_EQ(g_unmounts, 1, "the last one unmounts");
    ndm_fs_unmount();
    CHECK_EQ(g_unmounts, 1, "one too many does nothing");

    CHECK_EQ(ndm_fs_format(work, sizeof work), FR_OK, "now it may be formatted");
    CHECK_EQ(g_mkfs, 1, "and was");
    CHECK_EQ(g_inits, 1, "after a fresh start");
    TD_DONE();
}
