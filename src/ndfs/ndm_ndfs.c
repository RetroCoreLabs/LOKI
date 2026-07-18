/**************************************************************************
** NDFS GLUE - see ndm_ndfs.h.                                            **
**                                                                        **
** Phase A/B/C: open a FAT image via the block seam, show master-block     **
** info, and list the directory. type/copy (D) and writes (E) land later.  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include "ndm_ndfs.h"

#if NDM_ENABLE_NDFS

#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"        /* getchar_timeout_us */

#include "ff.h"
#include "ndfs/ndfs.h"
#include "ndm_media.h"
#include "ndm_fs.h"

/* --- one open image (single handle; core-0 only, never shared) --------- */
static FIL                g_fil;
static ndfs_filesystem_t *g_fs;
static char               g_path[128];

/* --- block backend: FatFs on our own FIL, write-through ---------------- */

static bool nd_read_block(void *ctx, uint32_t page_id, uint8_t *out)
{
    UINT br;
    (void)ctx;
    if (f_lseek(&g_fil, (FSIZE_t)page_id * NDFS_PAGE_SIZE) != FR_OK)
        return false;
    return f_read(&g_fil, out, NDFS_PAGE_SIZE, &br) == FR_OK && br == NDFS_PAGE_SIZE;
}

static bool nd_write_block(void *ctx, uint32_t page_id, const uint8_t *in)
{
    UINT bw;
    (void)ctx;
    if (f_lseek(&g_fil, (FSIZE_t)page_id * NDFS_PAGE_SIZE) != FR_OK)
        return false;
    if (f_write(&g_fil, in, NDFS_PAGE_SIZE, &bw) != FR_OK || bw != NDFS_PAGE_SIZE)
        return false;
    return f_sync(&g_fil) == FR_OK;   /* WRITE-THROUGH: hit the card now */
}

/* --- interlock: refuse an image attached to a controller --------------- */

/* Resolve an arg (relative to cwd, or absolute) to a full path. */
static void resolve_abspath(const char *arg, char *out, size_t n)
{
    char cwd[96];
    if (arg[0] == '/')
    {
        snprintf(out, n, "%s", arg);
        return;
    }
    if (f_getcwd(cwd, sizeof cwd) != FR_OK || cwd[0] == '\0')
    {
        snprintf(out, n, "/%s", arg);
        return;
    }
    if (strcmp(cwd, "/") == 0)
        snprintf(out, n, "/%s", arg);
    else
        snprintf(out, n, "%s/%s", cwd, arg);
}

/* If `path` is attached to any controller unit, return true and (if `where`)
 * fill it with e.g. "floppy0". This is the "eject first" interlock. */
static bool attached_to_controller(const char *path, char *where, size_t wn)
{
    int c;
    for (c = 0; c < NDM_CTRL_COUNT; c++)
    {
        const char *folder = ndm_media_ctrl_folder((ndm_ctrl)c);
        uint8_t     units  = ndm_media_ctrl_units((ndm_ctrl)c);
        uint8_t     u;
        for (u = 0; u < units; u++)
        {
            const char *name = ndm_media_attached((ndm_ctrl)c, u);
            char        full[128];
            if (name == NULL)
                continue;
            if (name[0] == '/')
                snprintf(full, sizeof full, "%s", name);
            else
                snprintf(full, sizeof full, "%s/%s", folder, name);
            if (strcasecmp(full, path) == 0)
            {
                if (where != NULL)
                    snprintf(where, wn, "%s%u", ndm_media_ctrl_name((ndm_ctrl)c),
                             (unsigned)u);
                return true;
            }
        }
    }
    return false;
}

/* --- tiny line reader for the nested sub-shell ------------------------- */
/* The console task is parked inside handle_ndfs, so we own stdin here (same
 * pattern as the debug dashboard). Blocking, with echo + backspace. */
static void ndfs_readline(char *buf, size_t n)
{
    size_t i = 0;
    for (;;)
    {
        int ch = getchar_timeout_us(1000000);
        if (ch == PICO_ERROR_TIMEOUT)
            continue;
        if (ch == '\r' || ch == '\n')
        {
            printf("\r\n");
            break;
        }
        if (ch == 8 || ch == 127)         /* BS / DEL */
        {
            if (i > 0) { i--; printf("\b \b"); }
            continue;
        }
        if (ch >= 32 && ch < 127 && i < n - 1)
        {
            buf[i++] = (char)ch;
            putchar(ch);
        }
    }
    buf[i] = '\0';
}

/* --- sub-shell commands ------------------------------------------------ */

static void ndfs_show_info(void)
{
    const ndfs_master_block_t *mb = NULL;
    uint32_t freep = 0, usedp = 0;

    if (ndfs_get_master_block(g_fs, &mb) != NDFS_OK || mb == NULL)
    {
        printf(" (no master block)\r\n");
        return;
    }

    (void)ndfs_get_free_pages(g_fs, &freep);
    (void)ndfs_get_used_pages(g_fs, &usedp);

    printf("\r\n image %s\r\n", g_path);
    printf("   master block : %s\r\n", ndfs_mb_is_valid(mb) ? "VALID" : "INVALID");
    printf("   directory    : %.*s\r\n", NDFS_NAME_MAX, mb->directory_name);
    printf("   size         : %lu pages  (%lu KB)\r\n",
           (unsigned long)mb->image_size,
           (unsigned long)((uint64_t)mb->image_size * NDFS_PAGE_SIZE / 1024u));
    printf("   pages        : %lu used, %lu free\r\n",
           (unsigned long)usedp, (unsigned long)freep);
    if (mb->ext_valid)
    {
        bool entered = (mb->ext_flag_word & NDFS_EXT_FLAG_ENTERED) != 0;
        printf("   entered      : %s", entered ? "YES" : "no");
        if (entered)
            printf("  (last system %u)", (unsigned)mb->ext_last_system_number);
        printf("\r\n");
    }
    else
    {
        printf("   entered      : (no extended info)\r\n");
    }
    printf("\r\n");
}

/* `dir` (no arg) lists users; `dir USER` lists that user's files. */
static void ndfs_show_dir(const char *arg)
{
    ndfs_file_entry_t *ents = NULL;
    size_t             n = 0, i;
    const char        *path = (arg != NULL && arg[0] != '\0') ? arg : "";
    ndfs_error_t       e;

    e = ndfs_list_directory(g_fs, path, &ents, &n);
    if (e != NDFS_OK)
    {
        printf(" dir: error %d\r\n", e);
        return;
    }

    printf("\r\n %s '%s': %u entr%s\r\n",
           (path[0] == '\0') ? "users of" : "files in",
           (path[0] == '\0') ? "/" : path,
           (unsigned)n, (n == 1) ? "y" : "ies");
    for (i = 0; i < n; i++)
    {
        const char *nm = ents[i].full_name[0] ? ents[i].full_name : ents[i].name;
        if (ents[i].is_directory)
            printf("   <%s>\r\n", nm);
        else
            printf("   %-24s %6lu pages  %8lu bytes\r\n", nm,
                   (unsigned long)ents[i].pages, (unsigned long)ents[i].size);
    }
    ndfs_free_entries(ents);
    printf("\r\n");
}

/* --- entry: open + nested sub-shell ------------------------------------ */

void handle_ndfs(const char *args)
{
    char          path[128], where[16];
    FRESULT       fr;
    bool          ro = false;
    uint32_t      pages;
    ndfs_block_io io;
    ndfs_error_t  e;

    if (args == NULL || args[0] == '\0')
    {
        printf("usage: ndfs <file>\r\n");
        return;
    }
    if (g_fs != NULL)
    {
        printf("ndfs: already open (one image at a time)\r\n");
        return;
    }

    resolve_abspath(args, path, sizeof path);

    /* Interlock: never open an image a controller is serving. */
    if (attached_to_controller(path, where, sizeof where))
    {
        printf("ndfs: '%s' is attached to %s - eject it from the controller first\r\n",
               path, where);
        return;
    }

    if (ndm_fs_mount() != FR_OK)
    {
        printf("ndfs: no card\r\n");
        return;
    }

    /* Open RW, fall back to read-only. */
    fr = f_open(&g_fil, path, FA_READ | FA_WRITE);
    if (fr != FR_OK)
    {
        fr = f_open(&g_fil, path, FA_READ);
        ro = true;
    }
    if (fr != FR_OK)
    {
        printf("ndfs: cannot open '%s'\r\n", path);
        ndm_fs_unmount();
        return;
    }

    pages = (uint32_t)(f_size(&g_fil) / NDFS_PAGE_SIZE);
    io.read_block  = nd_read_block;
    io.write_block = ro ? NULL : nd_write_block;
    io.destroy     = NULL;                 /* we own the FIL */
    io.ctx         = NULL;

    e = ndfs_open_block(&io, pages, ro, &g_fs);
    if (e != NDFS_OK)
    {
        printf("ndfs: not an NDFS image / open failed (err %d)\r\n", e);
        f_close(&g_fil);
        ndm_fs_unmount();
        return;
    }

    snprintf(g_path, sizeof g_path, "%s", path);
    printf("ndfs: opened %s  (%lu pages%s)\r\n", path, (unsigned long)pages,
           ro ? ", read-only" : "");
    ndfs_show_info();

    /* Nested sub-shell: returns to the DOS prompt on `exit`. */
    for (;;)
    {
        char  line[96];
        char *cmd, *rest;

        printf("ndfs> ");
        ndfs_readline(line, sizeof line);

        cmd = line;
        while (*cmd == ' ' || *cmd == '\t') cmd++;
        rest = strpbrk(cmd, " \t");
        if (rest != NULL) { *rest++ = '\0'; while (*rest == ' ' || *rest == '\t') rest++; }
        else              { rest = cmd + strlen(cmd); }

        if (cmd[0] == '\0')
            continue;
        if (strcasecmp(cmd, "exit") == 0 || strcasecmp(cmd, "quit") == 0)
            break;
        else if (strcasecmp(cmd, "info") == 0)
            ndfs_show_info();
        else if (strcasecmp(cmd, "dir") == 0 || strcasecmp(cmd, "ls") == 0)
            ndfs_show_dir(rest);
        else if (strcasecmp(cmd, "help") == 0)
            printf(" info | dir [user] | exit   (type/copy: coming in phase D)\r\n");
        else
            printf(" ? '%s'  (info / dir [user] / exit)\r\n", cmd);
    }

    ndfs_close(g_fs);          /* final flush */
    g_fs = NULL;
    f_close(&g_fil);
    ndm_fs_unmount();
    printf("ndfs: closed %s\r\n", g_path);
}

#endif /* NDM_ENABLE_NDFS */
