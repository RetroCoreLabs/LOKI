/**************************************************************************
** HOST TEST - ndm_media.c, images in drives, on the real FatFs with a    **
** card in memory: one file can be in one drive only, whatever name it is **
** asked for by, because two drives writing one file would destroy it.    **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdlib.h>
#include <string.h>

#include "FreeRTOS.h"
#include "td_test.h"

#include "ff.h"
#include "diskio.h"
#include "ndm_blockcache.h"
#include "ndm_media.h"

/* ---- the card, and what the rest of LOKI answers -------------------------- */
#define SECTORS 32768u                          /* 16 MB */
static uint8_t *g_card;
static FATFS    g_fs;
static int      g_mounts, g_changes;
TickType_t      g_shim_ticks;

DSTATUS disk_status(BYTE d)     { (void)d; return 0; }
DSTATUS disk_initialize(BYTE d) { (void)d; return 0; }
DRESULT disk_read(BYTE d, BYTE *b, LBA_t s, UINT n)
{
    (void)d;
    memcpy(b, &g_card[(size_t)s * 512u], (size_t)n * 512u);
    return RES_OK;
}
DRESULT disk_write(BYTE d, const BYTE *b, LBA_t s, UINT n)
{
    (void)d;
    memcpy(&g_card[(size_t)s * 512u], b, (size_t)n * 512u);
    return RES_OK;
}
DRESULT disk_ioctl(BYTE d, BYTE cmd, void *b)
{
    (void)d;
    if (cmd == GET_SECTOR_COUNT) *(LBA_t *)b = SECTORS;
    if (cmd == GET_BLOCK_SIZE)   *(DWORD *)b = 1u;
    return RES_OK;
}
void *ff_memalloc(UINT n)   { return malloc(n); }
void  ff_memfree(void *p)   { free(p); }
int   ff_mutex_create(int v) { (void)v; return 1; }
void  ff_mutex_delete(int v) { (void)v; }
int   ff_mutex_take(int v)   { (void)v; return 1; }
void  ff_mutex_give(int v)   { (void)v; }

FRESULT ndm_fs_mount(void)   { return (g_mounts++ == 0) ? f_mount(&g_fs, "", 1) : FR_OK; }
void    ndm_fs_unmount(void) { if (--g_mounts == 0) (void)f_mount(NULL, "", 0); }
void    ndm_bcache_init(const ndm_bcache_backing *b) { (void)b; }
void    ndm_bcache_invalidate(uint8_t c, uint8_t u)  { (void)c; (void)u; }
bool    ndm_dbglog_active(void) { return false; }

static void on_change(ndm_ctrl c, uint8_t u, const char *n) { (void)c; (void)u; (void)n; g_changes++; }

static void make(const char *path, const char *text)
{
    FIL  f;
    UINT n;

    CHECK_EQ(f_open(&f, path, FA_CREATE_ALWAYS | FA_WRITE), FR_OK, path);
    if (text[0] != '\0')
        CHECK_EQ(f_write(&f, text, (UINT)strlen(text), &n), FR_OK, path);
    CHECK_EQ(f_close(&f), FR_OK, path);
}

static void test_card(BYTE type)
{
    static uint8_t work[4096];
    MKFS_PARM      fmt = { 0 };
    const bool     fat = type != FM_EXFAT;
    static const char *const same[] = { "ALONGNAME.IMG", "alongname.img", "/floppy/ALONGNAME.IMG",
                                        "/FLOPPY/ALONGNAME.IMG.", "ALONGN~1.IMG" };
    char     where[48];
    uint8_t  b[4];
    unsigned k;

    printf("%s\n", fat ? "FAT" : "exFAT");
    memset(g_card, 0, (size_t)SECTORS * 512u);
    fmt.fmt = (BYTE)(type | FM_SFD);
    CHECK_EQ(f_mkfs("", &fmt, work, sizeof(work)), FR_OK, "formatted");
    CHECK_EQ(ndm_fs_mount(), FR_OK, "mounted");
    CHECK(f_mkdir("/floppy") == FR_OK && f_mkdir("/smd") == FR_OK && f_mkdir("/scsi") == FR_OK &&
          f_mkdir("/wd") == FR_OK, "folders");
    make("/floppy/ALONGNAME.IMG", "one!");
    make("/floppy/TWO.IMG", "two!");
    make("/smd/ALONGNAME.IMG", "smd!");
    make("/floppy/EMPTY.IMG", "");
    make("/floppy/EMPTY2.IMG", "");
    ndm_fs_unmount();

    ndm_media_init();
    ndm_media_set_change_hook(on_change);
    CHECK(ndm_media_attach(NDM_CTRL_FLOPPY, 1u, "ALONGNAME.IMG"), "in drive 1");
    CHECK(ndm_media_attach(NDM_CTRL_FLOPPY, 0u, "TWO.IMG"), "another one in drive 0");
    g_changes = 0;
    for (k = 0u; k < sizeof same / sizeof same[0]; k++)
    {
        const bool there = fat || k < 4u;       /* exFAT has no short names */

        where[0] = '\0';
        CHECK_EQ(ndm_media_elsewhere(NDM_CTRL_FLOPPY, 0u, same[k], where, sizeof where), there, same[k]);
        if (there)
            CHECK(strcmp(where, "floppy controller 0, drive 1") == 0, "says where");
        CHECK(!ndm_media_attach(NDM_CTRL_FLOPPY, 0u, same[k]), same[k]);
        CHECK(!ndm_media_attach_quiet(NDM_CTRL_FLOPPY, 0u, same[k]), "nor at the start of LOKI");
        CHECK(strcmp(ndm_media_attached(NDM_CTRL_FLOPPY, 0u), "TWO.IMG") == 0 &&
              ndm_media_read(NDM_CTRL_FLOPPY, 0u, 0u, b, 4u) && memcmp(b, "two!", 4u) == 0,
              "the drive keeps what it had");
    }
    CHECK(!ndm_media_attach(NDM_CTRL_SCSI, 3u, "/floppy/ALONGNAME.IMG"), "nor in another controller");
    CHECK_EQ(g_changes, 0, "the configuration is not told of any of them");
    CHECK(ndm_media_read(NDM_CTRL_FLOPPY, 1u, 0u, b, 4u) && memcmp(b, "one!", 4u) == 0, "drive 1 still works");
    CHECK(ndm_media_write(NDM_CTRL_FLOPPY, 1u, 0u, (const uint8_t *)"ONE!", 4u), "and may be written");

    CHECK(!ndm_media_elsewhere(NDM_CTRL_SMD, 0u, "ALONGNAME.IMG", where, sizeof where) &&
          ndm_media_attach(NDM_CTRL_SMD, 0u, "ALONGNAME.IMG"), "the same name in another folder is another file");
    CHECK(!ndm_media_elsewhere(NDM_CTRL_FLOPPY, 1u, "ALONGNAME.IMG", where, sizeof where) &&
          ndm_media_attach(NDM_CTRL_FLOPPY, 1u, "ALONGNAME.IMG"), "again in its own drive");
    CHECK(ndm_media_attach(NDM_CTRL_FLOPPY, 2u, "EMPTY.IMG"), "an empty file");
    CHECK(!ndm_media_attach(NDM_CTRL_FLOPPY, 3u, "/floppy/empty.img"), "only once too");
    CHECK(ndm_media_attach(NDM_CTRL_FLOPPY, 3u, "EMPTY2.IMG"), "two empty files are two files");
    CHECK(!ndm_media_elsewhere(NDM_CTRL_SMD, 1u, "nothing", where, sizeof where), "not there");

    /* more refusals than there are file objects: each must be given back */
    for (k = 0u; k < 3u * NDM_MEDIA_OPEN_MAX; k++)
        CHECK(!ndm_media_attach(NDM_CTRL_SCSI, 0u, "/floppy/TWO.IMG"), "refused every time");
    CHECK(ndm_media_eject(NDM_CTRL_FLOPPY, 0u), "taken out");
    CHECK(ndm_media_attach(NDM_CTRL_SCSI, 0u, "/floppy/TWO.IMG"), "now it may move");
    CHECK(ndm_media_elsewhere(NDM_CTRL_WD, 0u, "/floppy/TWO.IMG", where, sizeof where) &&
          strcmp(where, "scsi controller 0, SCSI ID 0") == 0, "a SCSI drive by its ID");

    CHECK_EQ(g_mounts, 5, "one hold on the card for each open image");
    CHECK(ndm_media_eject(NDM_CTRL_FLOPPY, 1u) && ndm_media_eject(NDM_CTRL_FLOPPY, 2u) &&
          ndm_media_eject(NDM_CTRL_FLOPPY, 3u) && ndm_media_eject(NDM_CTRL_SMD, 0u) &&
          ndm_media_eject(NDM_CTRL_SCSI, 0u), "all out");
    CHECK_EQ(g_mounts, 0, "the card is let go");
}

int main(void)
{
    g_card = malloc((size_t)SECTORS * 512u);
    if (g_card == NULL)
        return 1;
    test_card(FM_FAT);
    test_card(FM_EXFAT);
    free(g_card);
    TD_DONE();
}
