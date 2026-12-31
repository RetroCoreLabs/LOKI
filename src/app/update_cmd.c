/**************************************************************************
** `update` console command. See update_cmd.h.                            **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>
#include <string.h>
#include <strings.h>

#include "FreeRTOS.h"
#include "task.h"

#include "update_cmd.h"
#include "buildinfo.h"
#include "ff.h"
#include "ndm_fs.h"
#include "ndm_fw_list.h"
#include "ndm_slot_fw.h"
#include "s3update.h"
#include "wifi_cmd.h"
#include "libxmsg/auth/auth_hash.h"
#if NDM_ENABLE_BUSSIM
#include "nd_busloop.h"
#endif

#define FROM    "https://github.com/RetroCoreLabs/LOKI/releases/latest/download/"
#define FOLDER  "/update"
#define LIST    "firmware.txt"
#define LOKI    "loki.bin"
#define S3      "loki-esp.bin"

#define QUIET_MS 2000u      /* nobody on the ND bus for this long: go          */

/* Static: too large for the console's stack. One command at a time. */
static char    s_text[NDM_FL_TEXT_MAX + 1u];
static FIL     s_fil;
static uint8_t s_buf[4096];

typedef struct
{
    char        version[NDM_FL_VERSION_MAX + 1u];
    ndm_fl_file loki, s3;
} release;

static uint32_t bus_cycles(void)
{
#if NDM_ENABLE_BUSSIM
    return nd_busloop_cycles();
#else
    return 0u;
#endif
}

/* ---- files on the card (mounted by the caller) ------------------------------ */

static bool read_list(release *r)
{
    UINT got = 0u;
    bool ok;

    if (f_open(&s_fil, FOLDER "/" LIST, FA_READ) != FR_OK)
        return false;
    ok = f_size(&s_fil) <= NDM_FL_TEXT_MAX && f_read(&s_fil, s_text, NDM_FL_TEXT_MAX, &got) == FR_OK;
    f_close(&s_fil);
    s_text[got] = '\0';
    return ok && ndm_fl_version(s_text, r->version) && ndm_fl_find(s_text, LOKI, &r->loki)
           && ndm_fl_find(s_text, S3, &r->s3);
}

/* Is the file there, and is it the one in the list? */
static bool file_right(const char *path, const ndm_fl_file *f)
{
    AuthSha256 sum;
    uint8_t    d[AUTH_SHA256_SIZE];
    UINT       got = 0u;
    FRESULT    fr;

    if (f_open(&s_fil, path, FA_READ) != FR_OK)
        return false;
    if (f_size(&s_fil) != f->size)
    {
        f_close(&s_fil);
        return false;
    }
    auth_sha256_init(&sum);
    while ((fr = f_read(&s_fil, s_buf, sizeof(s_buf), &got)) == FR_OK && got > 0u)
        auth_sha256_update(&sum, s_buf, got);
    f_close(&s_fil);
    auth_sha256_final(&sum, d);
    return fr == FR_OK && memcmp(d, f->sha, sizeof(d)) == 0;
}

/* ---- what is new ------------------------------------------------------------- */

static bool loki_new(const release *r) { return strcmp(ndm_build_rev(), r->loki.build) != 0; }
static bool s3_new(const release *r) { return !s3_runs(r->s3.build); }

static void show_release(const release *r)
{
    printf("RELEASE   %s\r\n", r->version);
    printf("  LOKI    build %-20s %s\r\n", r->loki.build, loki_new(r) ? "NOT the one that runs" : "runs already");
    printf("  S3      build %-20s %s\r\n", r->s3.build, s3_new(r) ? "NOT the one that runs" : "runs already");
}

static void show_slots(const ndm_slot_info *s)
{
    if (!s->table)
        printf("PLACE     this board has no second place for LOKI's program: only the S3 can be\r\n"
               "          updated from here, LOKI itself over USB (see: update help)\r\n");
    else
        printf("PLACE     runs from %c%s; %c: %s\r\n", s->running ? 'B' : 'A', s->on_trial ? ", on trial" : "",
               s->running ? 'A' : 'B',
               !s->other_program ? "empty"
               : s->other_refused ? "a program that was tried and did not last, or was not started"
                                  : "the program before this one");
}

static void show(void)
{
    ndm_slot_info s;
    release       r;

    ndm_slot_get_info(&s);
    printf("\r\nRUNS      LOKI %s\r\n", ndm_build_text());
    show_slots(&s);
    if (ndm_fs_mount() != FR_OK)
    {
        printf("SD CARD   none\r\n");
        return;
    }
    if (read_list(&r))
        show_release(&r);
    else
        printf("SD CARD   no release in " FOLDER ". Next: update check\r\n");
    ndm_fs_unmount();
}

/* ---- fetching ---------------------------------------------------------------- */

static bool get_list(release *r)
{
    FRESULT fr = f_mkdir(FOLDER);

    if (fr != FR_OK && fr != FR_EXIST)
    {
        printf("update: the folder " FOLDER " cannot be made on the SD card\r\n");
        return false;
    }
    printf("update: asking GitHub...\r\n");
    if (!wifi_fetch(FROM LIST, FOLDER "/" LIST))
        return false;
    if (!read_list(r))
    {
        printf("update: that is not a list of LOKI firmware\r\n");
        return false;
    }
    return true;
}

/* @return true if the right file is on the card. */
static bool get_file(const char *name, const ndm_fl_file *f)
{
    char url[sizeof(FROM) + 16u], path[sizeof(FOLDER) + 16u];

    snprintf(path, sizeof(path), FOLDER "/%s", name);
    if (file_right(path, f))
        return true;                            /* from an earlier try */
    snprintf(url, sizeof(url), FROM "%s", name);
    printf("update: fetching %s, %lu KB (ESC stops)\r\n", name, (unsigned long)(f->size / 1024u));
    if (!wifi_fetch(url, path))
        return false;
    if (file_right(path, f))
        return true;
    printf("update: %s is not what the list says; nothing installed\r\n", name);
    return false;
}

/* ---- installing -------------------------------------------------------------- */

static bool slot_source(void *ctx, uint32_t off, uint8_t *to, uint32_t n)
{
    UINT got = 0u;

    (void)ctx;
    return f_lseek(&s_fil, off) == FR_OK && f_read(&s_fil, to, n, &got) == FR_OK && got == n;
}

/* Before every sector. Each one stops LOKI's answers on the ND bus for a moment,
 * so an ND-100 that begins to use LOKI ends the update. */
static bool slot_go_on(void *ctx, uint32_t done, uint32_t size)
{
    static unsigned shown;
    unsigned        tenth = (unsigned)((uint64_t)done * 10u / size);

    if (tenth < shown)
        shown = 0u;
    if (tenth > shown)
    {
        shown = tenth;
        printf("  %u%%\r\n", tenth * 10u);
    }
    return done == size || bus_cycles() == *(const uint32_t *)ctx;
}

static const char *slot_text(ndm_slot_status st)
{
    switch (st)
    {
    case NDM_SLOT_TOO_BIG:  return "the program is too large";
    case NDM_SLOT_NOT_LOKI: return "that is not a program for this chip";
    case NDM_SLOT_READ:     return "the SD card could not be read";
    case NDM_SLOT_FLASH:    return "the flash could not be written";
    case NDM_SLOT_SUM:      return "the file is not what the list says";
    case NDM_SLOT_STOPPED:  return "the ND-100 began to use LOKI";
    default:                return "unknown reason";
    }
}

static void install_loki(const release *r)
{
    ndm_slot_info   s;
    ndm_slot_status st;
    uint32_t        before = bus_cycles();

    ndm_slot_get_info(&s);
    if (!s.table || s.on_trial)
    {
        printf("update: LOKI itself: %s\r\n",
               s.table ? "the program that runs is still on trial; try again in a minute"
                       : "this board needs one step over USB first, see: update help");
        return;
    }
    vTaskDelay(pdMS_TO_TICKS(QUIET_MS));
    if (bus_cycles() != before)
    {
        printf("update: the ND-100 is using LOKI. Stop SINTRAN first: LOKI cannot answer while its\r\n"
               "  flash is written, and it restarts at the end. Then: update sd\r\n");
        return;
    }
    if (f_open(&s_fil, FOLDER "/" LOKI, FA_READ) != FR_OK)
    {
        printf("update: " FOLDER "/" LOKI " cannot be opened\r\n");
        return;
    }
    printf("update: writing LOKI build %s. The program that runs stays as it is.\r\n", r->loki.build);
    st = ndm_slot_install(&s, r->loki.size, r->loki.sha, slot_source, slot_go_on, &before);
    f_close(&s_fil);
    if (st != NDM_SLOT_OK)
    {
        printf("update: FAILED: %s. LOKI keeps its old program.\r\n", slot_text(st));
        return;
    }
    printf("update: done. LOKI restarts into the new program, tries it for some seconds and\r\n"
           "  restarts once more. If it does not run, the old one comes back by itself.\r\n");
    ndm_slot_try(&s);
}

/* The files are on the card and right, or `fetch` them. */
static void install(bool fetch)
{
    release r;
    bool    loki, s3;

    if (fetch ? !get_list(&r) : !read_list(&r))
    {
        if (!fetch)
            printf("update: no release in " FOLDER " on the SD card\r\n");
        return;
    }
    show_release(&r);
    loki = loki_new(&r);
    s3   = s3_new(&r);
    if (!loki && !s3)
    {
        printf("update: nothing to do\r\n");
        return;
    }
    /* Both files first: no half an update because the network went away. */
    if (fetch && ((s3 && !get_file(S3, &r.s3)) || (loki && !get_file(LOKI, &r.loki))))
        return;
    if (!fetch && ((s3 && !file_right(FOLDER "/" S3, &r.s3)) || (loki && !file_right(FOLDER "/" LOKI, &r.loki))))
    {
        printf("update: a file in " FOLDER " is missing or not what the list says.\r\n"
               "  Fetch it with: update install\r\n");
        return;
    }
    if (s3 && !s3_update_file(FOLDER "/" S3))
    {
        printf("update: stopped; LOKI itself was not changed\r\n");
        return;
    }
    if (loki)
        install_loki(&r);
}

static void check(void)
{
    release r;

    if (!get_list(&r))
        return;
    show_release(&r);
    printf("%s\r\n", (loki_new(&r) || s3_new(&r)) ? "Install it with: update install" : "Nothing to do.");
}

static void help(void)
{
    printf("\r\nupdate              what runs now, and which release is on the SD card\r\n"
           "update check        ask GitHub which release is the newest; changes nothing\r\n"
           "update install      fetch the newest release and install it\r\n"
           "update sd           install the release that is in " FOLDER " on the SD card\r\n"
           "update get <https address> <file>   fetch any file onto the SD card\r\n"
           "\r\n"
           "LOKI asks GitHub only when you type one of these. It needs an SD card and the Wi-Fi\r\n"
           "(see: wifi). A release has a program for LOKI and one for its ESP32-S3; only what\r\n"
           "is not running already is installed. Stop SINTRAN first: LOKI restarts at the end.\r\n"
           "\r\n"
           "No network: put firmware.txt, loki.bin and loki-esp.bin of a release into " FOLDER "\r\n"
           "on the SD card (in a PC, or over FTP) and type: update sd\r\n"
           "\r\n"
           "The new LOKI program goes beside the old one and is kept only after it has run for\r\n"
           "some seconds. If it does not, or the power goes, the old one starts again.\r\n"
           "That needs a flash divided in two, set up once over USB: load loki-slots.uf2 and\r\n"
           "then loki.uf2 of a release with picotool. LOKI's settings and the SD card stay.\r\n");
}

static void get(const char *args)
{
    char        url[201];
    const char *sp = strchr(args, ' ');
    size_t      n  = (sp != NULL) ? (size_t)(sp - args) : 0u;

    if (n == 0u || n >= sizeof(url))
    {
        printf("usage: update get <https address> <file>\r\n");
        return;
    }
    memcpy(url, args, n);
    url[n] = '\0';
    while (*sp == ' ')
        sp++;
    if (sp[0] != '/')
    {
        printf("update: the file's name must start with /, as in /update/x.bin\r\n");
        return;
    }
    (void)wifi_fetch(url, sp);
}

void handle_update(const char *args)
{
    bool fetch = strcasecmp(args, "install") == 0;

    if (args[0] == '\0')
        show();
    else if (strcasecmp(args, "help") == 0)
        help();
    else if (strncasecmp(args, "get ", 4) == 0)
        get(args + 4);
    else if (fetch || strcasecmp(args, "check") == 0 || strcasecmp(args, "sd") == 0)
    {
        if (ndm_fs_mount() != FR_OK)
        {
            printf("update: no SD card\r\n");
            return;
        }
        if (strcasecmp(args, "check") == 0)
            check();
        else
            install(fetch);
        ndm_fs_unmount();
    }
    else
        printf("usage: update | update check | update install | update sd | update help\r\n");
}
