/**************************************************************************
** HOST TEST - ndm_file_fat.c, the SD card end of the file messages, on   **
** the real FatFs with a card in memory (FAT and exFAT): what may not be  **
** touched stays untouched under every name it has, a folder ends, half   **
** an upload leaves the old file, and the emulated discs go first.        **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdlib.h>
#include <string.h>

#include "td_test.h"

#include "../../src/link/ndm_file_fat.c"        /* its operations are static */
#include "diskio.h"

/* ---- the card, and what the rest of LOKI answers -------------------------- */
#define SECTORS 32768u                          /* 16 MB */
static uint8_t *g_card;
static FATFS    g_fs;
static int      g_mounts, g_lock;
static bool     g_log, g_waiting;
static uint32_t g_io;
static char     g_attached[2][NDM_NAME_MAX];
static bool     g_ro[2];
TickType_t      g_shim_ticks = 1000u;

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
void    ndm_media_lock(void)   { g_lock++; }
void    ndm_media_unlock(void) { g_lock--; }
uint8_t ndm_media_ctrl_units(ndm_ctrl c) { return (c == NDM_CTRL_FLOPPY) ? 2u : 0u; }
const char *ndm_media_ctrl_folder(ndm_ctrl c) { (void)c; return "/floppy"; }
const char *ndm_media_attached(ndm_ctrl c, uint8_t u) { (void)c; return g_attached[u][0] ? g_attached[u] : NULL; }
const char *ndm_media_ctrl_name(ndm_ctrl c) { (void)c; return "floppy"; }
bool ndm_media_readonly(ndm_ctrl c, uint8_t u) { (void)c; return g_ro[u]; }
bool ndm_dbglog_active(void) { return g_log; }
uint32_t nd_core1_bridge_io_count(void) { return g_io; }
bool nd_core1_bridge_storage_waiting(void) { return g_waiting; }

static int g_disc_quiet_after;                  /* waits until the discs have rest */
void vTaskDelay(TickType_t n)
{
    g_shim_ticks += n;
    if (g_disc_quiet_after > 0 && --g_disc_quiet_after == 0)
        g_waiting = false;
    else if (g_disc_quiet_after > 0)
        g_io++;
}

/* ---- small helpers ----------------------------------------------------------- */
static uint8_t put(const char *path, const char *text, bool keep)
{
    ndm_file_info i;
    uint8_t rc = OPS.open(NULL, NDM_FILE_WRITE, 0u, path, &i);

    if (rc != 0u)
        return rc;
    CHECK_EQ(OPS.write(NULL, (const uint8_t *)text, (uint32_t)strlen(text)), 0, "written");
    return OPS.close(NULL, keep);
}
static bool holds(const char *path, const char *text)
{
    ndm_file_info i;
    uint8_t  b[64];
    uint32_t n = 0u;

    if (OPS.open(NULL, NDM_FILE_READ, 0u, path, &i) != 0u)
        return false;
    (void)OPS.read(NULL, b, sizeof(b), &n);
    (void)OPS.close(NULL, false);
    return n == strlen(text) && memcmp(b, text, n) == 0 && i.size == n;
}
static int count(const char *path, const char *want)
{
    static uint8_t room[sizeof(ndm_file_info) + 256u];
    ndm_file_info *e = (ndm_file_info *)room;
    ndm_file_info  i;
    int n = 0;

    if (OPS.open(NULL, NDM_FILE_LIST, 0u, path, &i) != 0u)
        return -1;
    for (;;)
    {
        e->name[0] = '\0';
        CHECK_EQ(OPS.next(NULL, e), 0, "next");
        if (e->name[0] == '\0')
            break;
        if (want == NULL || strcmp(e->name, want) == 0)
            n++;
        if (n > 1000)
            break;
    }
    (void)OPS.close(NULL, false);
    return n;
}

/* As the console asks: from the current folder, and by every way to write it. */
static void test_into_itself(bool fat)
{
    CHECK_EQ(ndm_fs_mount(), FR_OK, "mounted");
    CHECK(f_mkdir("/longfolder") == FR_OK && f_mkdir("/longfolder/b") == FR_OK && f_mkdir("/other") == FR_OK,
          "folders");
    CHECK(ndm_into_itself("/longfolder", "/longfolder/x"), "straight into itself");
    CHECK(ndm_into_itself("/longfolder", "/LONGFOLDER/b/x"), "deeper, other capitals");
    CHECK(ndm_into_itself("longfolder", "longfolder/b/x"), "from the top folder");
    CHECK(ndm_into_itself("/longfolder", "0:/longfolder/x"), "with the card's name");
    CHECK(ndm_into_itself("/longfolder", "\\longfolder\\x"), "the other slash");
    CHECK(!ndm_into_itself("/longfolder", "/LongFolder"), "only other capitals");
    CHECK(!ndm_into_itself("/longfolder", "/longfolder2"), "a name that starts the same");
    CHECK(!ndm_into_itself("/longfolder", "/other/longfolder"), "into another one");
    CHECK(!ndm_into_itself("/longfolder/b", "/longfolder/c"), "beside itself");
    CHECK(!ndm_into_itself("/README", "/other/README"), "a file");
    if (fat)                                    /* exFAT has no ".." and no short names */
    {
        CHECK(ndm_into_itself("/longfolder", "/LONGFO~1/x"), "by its short name");
        CHECK(ndm_into_itself("/longfolder", "/other/../longfolder/b/x"), "the long way round");
        CHECK(!ndm_into_itself("/longfolder", "/longfolder/../new"), "in and out again is not in");
        CHECK_EQ(f_chdir("/longfolder/b"), FR_OK, "stand in it");
        CHECK(ndm_into_itself("/longfolder", "x"), "to where we stand");
        CHECK(ndm_into_itself("..", "./x"), "both short");
        CHECK(!ndm_into_itself("/longfolder", "../../new"), "out of it");
        CHECK_EQ(f_chdir("/"), FR_OK, "back");
    }
    CHECK(f_unlink("/longfolder/b") == FR_OK && f_unlink("/longfolder") == FR_OK && f_unlink("/other") == FR_OK,
          "gone again");
    ndm_fs_unmount();
}

static void test_card(BYTE type)
{
    static uint8_t work[4096];
    MKFS_PARM      fmt = { 0 };
    ndm_file_info  i;
    bool           fat = type != FM_EXFAT;
    static const char *const same[] = { "/floppy/ALONGNAME.IMG", "/FLOPPY/alongname.img",
                                        "/floppy/ALONGNAME.IMG.", "/floppy/ALONGNAME.IMG " };
    unsigned k;

    printf("%s\n", fat ? "FAT" : "exFAT");
    memset(g_attached, 0, sizeof(g_attached));
    g_log = false;
    memset(g_card, 0, (size_t)SECTORS * 512u);
    fmt.fmt = (BYTE)(type | FM_SFD);
    CHECK_EQ(f_mkfs("", &fmt, work, sizeof(work)), FR_OK, "formatted");

    CHECK_EQ(OPS.mkdir(NULL, "/floppy"), 0, "folder");
    CHECK_EQ(OPS.mkdir(NULL, "/floppy"), NDM_LINK_ERR_EXISTS, "not twice");
    CHECK_EQ(put("/floppy/ALONGNAME.IMG", "disc", true), 0, "a file with a long name");
    CHECK_EQ(put("/README", "one", true), 0, "a short one");
    CHECK_EQ(put("/README", "two!", true), 0, "again");
    CHECK(holds("/README", "two!"), "the new one");
    CHECK_EQ(put("/README", "half", false), 0, "stopped halfway");
    CHECK(holds("/README", "two!"), "the old one is still there");
    CHECK_EQ(count("/", NULL), 2, "a list ends, and nothing is left behind");
    CHECK(count("/", "README") == 1 && count("/floppy", "ALONGNAME.IMG") == 1, "the names");
    CHECK_EQ(count("/README", NULL), -1, "a file is no folder");
    CHECK_EQ(OPS.stat(NULL, "/", &i), 0, "the top");
    CHECK(i.flags & NDM_FILE_IS_FOLDER, "is a folder");
    CHECK_EQ(OPS.stat(NULL, "/nothing", &i), NDM_LINK_ERR_NOT_FOUND, "not there");
    CHECK_EQ(put("/nofolder/x", "x", true), NDM_LINK_ERR_NOT_FOUND, "no such folder");
    CHECK_EQ(OPS.remove(NULL, "/floppy"), NDM_LINK_ERR_EXISTS, "a folder with something in it");

    /* the attached image, by every name it has */
    strcpy(g_attached[1], "ALONGNAME.IMG");
    for (k = 0u; k < sizeof(same) / sizeof(same[0]); k++)
    {
        CHECK_EQ(put(same[k], "bad", true), NDM_LINK_ERR_IN_USE, same[k]);
        CHECK_EQ(OPS.remove(NULL, same[k]), NDM_LINK_ERR_IN_USE, same[k]);
        CHECK_EQ(OPS.rename(NULL, same[k], "/x"), NDM_LINK_ERR_IN_USE, same[k]);
        CHECK_EQ(OPS.open(NULL, NDM_FILE_READ, 0u, same[k], &i), NDM_LINK_ERR_IN_USE, "it can change halfway");
    }
    CHECK_EQ(OPS.rename(NULL, "/README", "/floppy/ALONGNAME.IMG"), NDM_LINK_ERR_IN_USE, "onto it");
    CHECK_EQ(OPS.rename(NULL, "/FLOPPY", "/f2"), NDM_LINK_ERR_IN_USE, "its folder");
    /* as the console asks: names from the current folder, and which drive */
    {
        char where[16] = "";

        CHECK_EQ(ndm_fs_mount(), FR_OK, "mounted");
        CHECK_EQ(f_chdir("/floppy"), FR_OK, "in the folder");
        CHECK(ndm_image_in_use("alongname.img", true, NULL, where, sizeof(where)), "by its bare name");
        CHECK(strcmp(where, "floppy1") == 0, "says which drive");
        /* FatFs knows no ".." on exFAT: what cannot be reached cannot be harmed */
        CHECK(ndm_image_in_use("../floppy/ALONGNAME.IMG", true, NULL, NULL, 0u) ||
              (!fat && f_stat("../floppy/ALONGNAME.IMG", &s_fi) != FR_OK), "the long way round");
        CHECK(ndm_image_in_use(".", true, NULL, NULL, 0u), "the folder it is in");
        if (fat)
            CHECK(ndm_image_in_use("ALONGN~1.IMG", true, NULL, NULL, 0u), "by its short name");
        CHECK(!ndm_image_in_use("../README", true, NULL, NULL, 0u), "another file");
        CHECK(!ndm_image_in_use("nothing", true, NULL, NULL, 0u), "not there");
        CHECK_EQ(f_chdir("/"), FR_OK, "back");
        ndm_fs_unmount();
    }
    test_into_itself(fat);
    if (fat)
    {
        CHECK_EQ(put("/floppy/ALONGN~1.IMG", "bad", true), NDM_LINK_ERR_IN_USE, "by its short name");
        CHECK_EQ(OPS.remove(NULL, "/floppy/ALONGN~1.IMG"), NDM_LINK_ERR_IN_USE, "by its short name");
        strcpy(g_attached[1], "/floppy/ALONGN~1.IMG");
        CHECK_EQ(put("/floppy/ALONGNAME.IMG", "bad", true), NDM_LINK_ERR_IN_USE, "attached by its short name");
        CHECK_EQ(OPS.rename(NULL, "/floppy", "/f2"), NDM_LINK_ERR_IN_USE, "its folder");
    }
    g_ro[1] = true;
    CHECK(holds("/floppy/ALONGNAME.IMG", "disc"), "read only: may be read, and is as it was");
    CHECK_EQ(put("/floppy/ALONGNAME.IMG", "bad", true), NDM_LINK_ERR_IN_USE, "but not written");
    g_ro[1] = false;
    CHECK_EQ(put("/floppy/other", "x", true), 0, "another file beside it");
    g_attached[1][0] = '\0';
    CHECK_EQ(put("/floppy/ALONGNAME.IMG", "new", true), 0, "ejected: now it may");

    /* attached while the upload was on its way */
    CHECK_EQ(OPS.open(NULL, NDM_FILE_WRITE, 0u, "/floppy/ALONGNAME.IMG", &i), 0, "open");
    strcpy(g_attached[0], "ALONGNAME.IMG");
    CHECK_EQ(OPS.close(NULL, true), NDM_LINK_ERR_IN_USE, "too late");
    CHECK(count("/floppy", NULL) == 2, "and nothing left behind");
    g_attached[0][0] = '\0';
    CHECK(holds("/floppy/ALONGNAME.IMG", "new"), "as it was");

    /* the log */
    CHECK_EQ(put("/log.txt", "log", true), 0, "log");
    g_log = true;
    CHECK_EQ(OPS.remove(NULL, "/LOG.TXT"), NDM_LINK_ERR_IN_USE, "the log is running");
    CHECK_EQ(OPS.remove(NULL, "/log.txt."), NDM_LINK_ERR_IN_USE, "the log is running");
    g_log = false;
    CHECK_EQ(OPS.remove(NULL, "/log.txt"), 0, "not now");

    /* rename */
    CHECK(OPS.mkdir(NULL, "/a folder") == 0 && OPS.mkdir(NULL, "/a folder/b") == 0, "folders");
    CHECK_EQ(OPS.rename(NULL, "/a folder", "/a folder/b/c"), NDM_LINK_ERR_BAD_DATA, "a folder into itself");
    if (fat)
        CHECK_EQ(OPS.rename(NULL, "/a folder", "/AFOLDE~1/b/c"), NDM_LINK_ERR_BAD_DATA, "by its other name");
    CHECK_EQ(OPS.rename(NULL, "/a folder", "/A Folder"), 0, "only other capitals");
    CHECK_EQ(count("/", "A Folder"), 1, "that is its name now");
    CHECK_EQ(OPS.rename(NULL, "/README", "/A Folder"), NDM_LINK_ERR_EXISTS, "not over something");
    CHECK_EQ(OPS.rename(NULL, "/README", "/A Folder/b/readme"), 0, "to another folder");
    CHECK(holds("/A Folder/b/readme", "two!"), "moved");
    CHECK_EQ(OPS.remove(NULL, "/"), NDM_LINK_ERR_BAD_DATA, "not the card itself");
    CHECK_EQ(g_mounts, 0, "the card is let go after everything");
    CHECK_EQ(g_lock, 0, "and the discs' lock");
}

static void test_turn(void)
{
    TickType_t t;

    printf("the discs first\n");
    g_shim_ticks += 1000u;
    OPS.wait_turn(NULL);                        /* sees where the counter is */
    g_shim_ticks += 1000u;
    t = g_shim_ticks;
    OPS.wait_turn(NULL);
    CHECK_EQ(g_shim_ticks, t, "quiet discs: no wait at all");
    g_io++;
    OPS.wait_turn(NULL);
    CHECK_EQ(g_shim_ticks - t, QUIET_MS, "a disc was just used");
    g_waiting = true;
    g_disc_quiet_after = 100;
    t = g_shim_ticks;
    OPS.wait_turn(NULL);
    CHECK(g_shim_ticks - t >= 100u, "waits while a disc waits");
    g_waiting = false;
    g_disc_quiet_after = 1000000;               /* busy all the time */
    g_io++;
    t = g_shim_ticks;
    OPS.wait_turn(NULL);
    CHECK_EQ(g_shim_ticks - t, TURN_MAX_MS, "never quiet: now and then one piece");
}

int main(void)
{
    g_card = malloc((size_t)SECTORS * 512u);
    test_card(FM_FAT);
    test_card(FM_EXFAT);
    test_turn();
    free(g_card);
    TD_DONE();
}
