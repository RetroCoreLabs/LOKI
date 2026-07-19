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
#include <stdlib.h>            /* malloc/free for copyin */

#include "pico/stdlib.h"        /* getchar_timeout_us */

#include "ff.h"
#include "ndfs/ndfs.h"
#include "ndm_media.h"
#include "ndm_fs.h"
#include "ndm_psram_heap.h"   /* ndfs allocations land here (decision 6) */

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
    {
        size_t used = 0, total = 0;
        bool   ps = false;
        ndm_psheap_stats(&used, &total, &ps);
        printf("   ndfs heap    : %lu KB used / %lu KB  (%s)\r\n",
               (unsigned long)(used / 1024u), (unsigned long)(total / 1024u),
               ps ? "PSRAM" : "SRAM-fallback");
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

/* Split "a b" into two tokens in place (a copy). Returns false if b absent. */
static bool split2(const char *args, char *a, size_t alen, char *b, size_t blen)
{
    const char *sp;
    size_t n;
    if (args == NULL || *args == '\0')
        return false;
    sp = strpbrk(args, " \t");
    if (sp == NULL)
        return false;
    n = (size_t)(sp - args);
    if (n == 0 || n >= alen)
        return false;
    memcpy(a, args, n);
    a[n] = '\0';
    while (*sp == ' ' || *sp == '\t') sp++;
    if (*sp == '\0')
        return false;
    n = strlen(sp);
    if (n >= blen)
        return false;
    memcpy(b, sp, n + 1);
    return true;
}

/* `type <path>` - print an NDFS file as text (parity stripped to ASCII). */
static void ndfs_show_type(const char *arg)
{
    uint8_t *data = NULL;
    size_t   sz = 0, i;
    ndfs_error_t e;

    if (arg == NULL || arg[0] == '\0')
    {
        printf(" usage: type <user/name:type>\r\n");
        return;
    }
    e = ndfs_read_file_parity(g_fs, arg, NDFS_PARITY_STRIP, &data, &sz);
    if (e != NDFS_OK)
    {
        printf(" type: error %d\r\n", e);
        return;
    }
    printf("\r\n---- %s (%lu bytes) ----\r\n", arg, (unsigned long)sz);
    for (i = 0; i < sz; i++)
    {
        char ch = (char)data[i];
        if (ch == '\n' || ch == '\r' || ch == '\t' || (ch >= 32 && ch < 127))
            putchar(ch);
        else
            putchar('.');
    }
    printf("\r\n---- end ----\r\n\r\n");
    ndfs_free_data(data);
}

/* `copyout <ndfs-path> <fatpath>` - NDFS file -> FAT card (raw bytes). */
static void ndfs_copyout(const char *arg)
{
    char     src[80], dst[96];
    uint8_t *data = NULL;
    size_t   sz = 0;
    UINT     bw;
    FIL      out;
    FRESULT  fr;
    ndfs_error_t e;

    if (!split2(arg, src, sizeof src, dst, sizeof dst))
    {
        printf(" usage: copyout <ndfs-path> <fatpath>\r\n");
        return;
    }
    e = ndfs_read_file(g_fs, src, &data, &sz);
    if (e != NDFS_OK)
    {
        printf(" copyout: read error %d\r\n", e);
        return;
    }
    /* CREATE_NEW: never silently clobber a FAT file. */
    fr = f_open(&out, dst, FA_WRITE | FA_CREATE_NEW);
    if (fr != FR_OK)
    {
        printf(" copyout: cannot create '%s'%s\r\n", dst,
               (fr == FR_EXIST) ? " (exists - delete it first)" : "");
        ndfs_free_data(data);
        return;
    }
    fr = f_write(&out, data, (UINT)sz, &bw);
    f_close(&out);
    ndfs_free_data(data);
    if (fr == FR_OK && bw == sz)
        printf(" copied %lu bytes -> %s\r\n", (unsigned long)sz, dst);
    else
        printf(" copyout: write failed\r\n");
}

/* `copyin <fatpath> <ndfs-path>` - FAT card -> NDFS file (raw bytes). */
static void ndfs_copyin(const char *arg)
{
    char     src[96], dst[80];
    FIL      in;
    FRESULT  fr;
    UINT     br;
    uint8_t *buf;
    FSIZE_t  sz;
    ndfs_error_t e;

    if (!split2(arg, src, sizeof src, dst, sizeof dst))
    {
        printf(" usage: copyin <fatpath> <ndfs-path>\r\n");
        return;
    }
    fr = f_open(&in, src, FA_READ);
    if (fr != FR_OK)
    {
        printf(" copyin: cannot open '%s'\r\n", src);
        return;
    }
    sz  = f_size(&in);
    buf = (uint8_t *)malloc((size_t)sz);
    if (buf == NULL)
    {
        printf(" copyin: out of memory for %lu bytes\r\n", (unsigned long)sz);
        f_close(&in);
        return;
    }
    fr = f_read(&in, buf, (UINT)sz, &br);
    f_close(&in);
    if (fr != FR_OK || br != sz)
    {
        printf(" copyin: read failed\r\n");
        free(buf);
        return;
    }
    e = ndfs_write_file(g_fs, dst, buf, (size_t)sz);   /* write-through */
    free(buf);
    if (e == NDFS_OK)
        printf(" copied %lu bytes -> %s (NDFS)\r\n", (unsigned long)sz, dst);
    else
        printf(" copyin: write error %d%s\r\n", e,
               (e == NDFS_ERR_READ_ONLY) ? " (image is read-only)" : "");
}

/* `delete <ndfs-path>` - remove a file from the NDFS image (write-through). */
static void ndfs_delete_cmd(const char *arg)
{
    ndfs_error_t e;
    if (arg == NULL || arg[0] == '\0')
    {
        printf(" usage: delete <user/name:type>\r\n");
        return;
    }
    e = ndfs_delete_file(g_fs, arg);
    if (e == NDFS_OK)
        printf(" deleted %s\r\n", arg);
    else
        printf(" delete: error %d%s\r\n", e,
               (e == NDFS_ERR_READ_ONLY) ? " (image is read-only)" : "");
}

/* `rename <old-path> <new-path>` - rename a file within the NDFS image. */
static void ndfs_rename_cmd(const char *arg)
{
    char a[80], b[80];
    ndfs_error_t e;
    if (!split2(arg, a, sizeof a, b, sizeof b))
    {
        printf(" usage: rename <old-path> <new-path>\r\n");
        return;
    }
    e = ndfs_rename(g_fs, a, b);
    if (e == NDFS_OK)
        printf(" renamed %s -> %s\r\n", a, b);
    else
        printf(" rename: error %d%s\r\n", e,
               (e == NDFS_ERR_READ_ONLY) ? " (image is read-only)" : "");
}

/* --- user management --------------------------------------------------- */

/* `users` - list all users with quota/usage. */
static void ndfs_users_cmd(void)
{
    ndfs_user_entry_t *u = NULL;
    size_t             n = 0, i;
    ndfs_error_t       e = ndfs_get_users(g_fs, &u, &n);
    if (e != NDFS_OK)
    {
        printf(" users: error %d\r\n", e);
        return;
    }
    printf("\r\n users: %u\r\n", (unsigned)n);
    for (i = 0; i < n; i++)
        printf("   [%3u] %-16s  %lu/%lu pages%s\r\n",
               (unsigned)u[i].user_index, u[i].user_name,
               (unsigned long)u[i].pages_used, (unsigned long)u[i].pages_reserved,
               u[i].password ? "  (pw)" : "");
    ndfs_free_users(u);
    printf("\r\n");
}

/* `useradd <name> [reserved-pages]` */
static void ndfs_useradd_cmd(const char *arg)
{
    char          name[40];
    unsigned long pages = 0;
    ndfs_error_t  e;
    if (arg == NULL || sscanf(arg, "%39s %lu", name, &pages) < 1)
    {
        printf(" usage: useradd <name> [reserved-pages]\r\n");
        return;
    }
    e = ndfs_add_user(g_fs, name, (uint32_t)pages);
    if (e == NDFS_OK)
        printf(" added user %s (%lu pages)\r\n", name, pages);
    else
        printf(" useradd: error %d%s\r\n", e,
               (e == NDFS_ERR_READ_ONLY) ? " (image is read-only)" : "");
}

/* `userdel <index>` */
static void ndfs_userdel_cmd(const char *arg)
{
    int          idx;
    ndfs_error_t e;
    if (arg == NULL || arg[0] == '\0')
    {
        printf(" usage: userdel <index>\r\n");
        return;
    }
    idx = atoi(arg);
    if (idx < 0 || idx > 255)
    {
        printf(" userdel: index must be 0-255\r\n");
        return;
    }
    e = ndfs_remove_user(g_fs, (uint8_t)idx);
    if (e == NDFS_OK)
        printf(" removed user %d\r\n", idx);
    else
        printf(" userdel: error %d%s\r\n", e,
               (e == NDFS_ERR_HAS_FILES) ? " (user still has files)" : "");
}

/* `quota <user-index> <pages>` */
static void ndfs_quota_cmd(const char *arg)
{
    unsigned long ix = 0, pages = 0;
    ndfs_error_t  e;
    if (arg == NULL || sscanf(arg, "%lu %lu", &ix, &pages) < 2 || ix > 255)
    {
        printf(" usage: quota <user-index> <pages>\r\n");
        return;
    }
    e = ndfs_update_user_quota(g_fs, (uint8_t)ix, (uint32_t)pages);
    if (e == NDFS_OK)
        printf(" user %lu quota -> %lu pages\r\n", ix, pages);
    else
        printf(" quota: error %d\r\n", e);
}

/* --- friends ----------------------------------------------------------- */

/* `friends <user>` - list a user's friends. */
static void ndfs_friends_cmd(const char *arg)
{
    ndfs_friend_info_t *f = NULL;
    size_t              n = 0, i;
    ndfs_error_t        e;
    if (arg == NULL || arg[0] == '\0')
    {
        printf(" usage: friends <user>\r\n");
        return;
    }
    e = ndfs_list_friends(g_fs, arg, &f, &n);
    if (e != NDFS_OK)
    {
        printf(" friends: error %d\r\n", e);
        return;
    }
    printf("\r\n %s has %u friend(s)\r\n", arg, (unsigned)n);
    for (i = 0; i < n; i++)
        printf("   [%3u] %-16s  %s\r\n", (unsigned)f[i].index,
               f[i].name[0] ? f[i].name : "?", f[i].perms);
    ndfs_free_friends(f);
    printf("\r\n");
}

/* `friendadd <user> <friend> [perms]` */
static void ndfs_friendadd_cmd(const char *arg)
{
    char         user[40], frnd[40], perms[8];
    ndfs_error_t e;
    perms[0] = '\0';
    if (arg == NULL || sscanf(arg, "%39s %39s %7s", user, frnd, perms) < 2)
    {
        printf(" usage: friendadd <user> <friend> [RWACD]\r\n");
        return;
    }
    e = ndfs_add_friend(g_fs, user, frnd, perms[0] ? perms : NULL);
    if (e == NDFS_OK)
        printf(" %s <- friend %s (%s)\r\n", user, frnd, perms[0] ? perms : "RWA");
    else
        printf(" friendadd: error %d\r\n", e);
}

/* `frienddel <user> <friend>` */
static void ndfs_frienddel_cmd(const char *arg)
{
    char         user[40], frnd[40];
    ndfs_error_t e;
    if (!split2(arg, user, sizeof user, frnd, sizeof frnd))
    {
        printf(" usage: frienddel <user> <friend>\r\n");
        return;
    }
    e = ndfs_remove_friend(g_fs, user, frnd);
    if (e == NDFS_OK)
        printf(" %s -/- friend %s\r\n", user, frnd);
    else
        printf(" frienddel: error %d\r\n", e);
}

/* --- boot / sintran / xat / chmod -------------------------------------- */

/* `boot` - boot format, bootability, controller family, boot-code header. */
static void ndfs_boot_cmd(void)
{
    static const char *FMT[] = { "none", "binary", "BPUN", "FLOMON" };
    static const char *CTL[] = { "unknown", "SMD/ECC", "Winchester", "SCSI", "floppy" };
    ndfs_boot_format_t          fmt  = NDFS_BOOT_NONE;
    ndfs_boot_controller_type_t ct   = NDFS_CONTROLLER_UNKNOWN;
    bool                        boot = false;
    ndfs_boot_code_t            code;

    ndfs_detect_boot_format(g_fs, &fmt);
    ndfs_is_bootable(g_fs, &boot);
    ndfs_detect_boot_controller_type(g_fs, &ct);

    printf("\r\n boot: %s   format %s   controller %s\r\n",
           boot ? "BOOTABLE" : "not bootable",
           (fmt <= NDFS_BOOT_FLOMON) ? FMT[fmt] : "?",
           (ct <= NDFS_CONTROLLER_FLOPPY) ? CTL[ct] : "?");

    memset(&code, 0, sizeof code);
    if (ndfs_load_boot_code(g_fs, &code) == NDFS_OK)
    {
        printf("   start %06o  load %06o  words %u  checksum %s\r\n",
               (unsigned)code.start_address, (unsigned)code.load_address,
               (unsigned)code.word_count, code.checksum_valid ? "ok" : "bad");
        ndfs_boot_code_destroy(&code);
    }
    printf("\r\n");
}

/* `sintran` - the SINTRAN initial-command buffer (system disks only). */
static void ndfs_sintran_cmd(void)
{
    ndfs_initial_commands_t ic;
    size_t                  i;
    ndfs_error_t            e;

    memset(&ic, 0, sizeof ic);
    e = ndfs_read_initial_commands(g_fs, &ic);
    if (e != NDFS_OK)
    {
        if (e == NDFS_ERR_NOT_FOUND)
            printf(" sintran: not a SINTRAN system disk (no SEGFIL0)\r\n");
        else
            printf(" sintran: could not read initial commands (err %d)\r\n", e);
        return;
    }
    printf("\r\n SINTRAN %c  segment %d  %u initial command(s):\r\n",
           ic.version ? ic.version : '?', ic.segment_number,
           (unsigned)ic.command_count);
    for (i = 0; i < ic.command_count; i++)
        printf("   %s\r\n", ic.commands[i]);
    ndfs_initial_commands_free(&ic);
    printf("\r\n");
}

/* `xat <path>` - extended attributes / full file properties. */
static void ndfs_xat_cmd(const char *arg)
{
    ndfs_xat_properties_t x;
    ndfs_error_t          e;

    if (arg == NULL || arg[0] == '\0')
    {
        printf(" usage: xat <path>\r\n");
        return;
    }
    e = ndfs_get_file_properties(g_fs, arg, &x);
    if (e != NDFS_OK)
    {
        printf(" xat: error %d\r\n", e);
        return;
    }
    printf("\r\n %s:%s   (user %s, index %u)\r\n",
           x.object_name, x.type, x.user_name, (unsigned)x.user_index);
    printf("   access %06o   file-type %u   %lu pages / %lu bytes\r\n",
           (unsigned)x.access_bits, (unsigned)x.file_type,
           (unsigned long)x.pages_in_file, (unsigned long)x.bytes_in_file);
    printf("   device %u   created %lu   last-read %lu   last-write %lu\r\n",
           (unsigned)x.device_number, (unsigned long)x.date_created,
           (unsigned long)x.last_read_date, (unsigned long)x.last_write_date);
    printf("\r\n");
}

/* `chmod <path> <access-octal>` - set the 15-bit file access word. */
static void ndfs_chmod_cmd(const char *arg)
{
    char          path[80];
    unsigned long acc = 0;
    ndfs_error_t  e;

    if (arg == NULL || sscanf(arg, "%79s %lo", path, &acc) < 2)
    {
        printf(" usage: chmod <path> <access-octal>\r\n");
        return;
    }
    e = ndfs_set_file_access(g_fs, path, (uint16_t)acc);
    if (e == NDFS_OK)
        printf(" %s access -> %06lo\r\n", path, acc);
    else
        printf(" chmod: error %d%s\r\n", e,
               (e == NDFS_ERR_READ_ONLY) ? " (image is read-only)" : "");
}

/* --- mkfs (DOS command: create a blank NDFS image on the card) ---------- */

void handle_mkfs(const char *args)
{
    char                 path[96], tmpl[16], name[24];
    ndfs_image_options_t opts;
    ndfs_filesystem_t   *fs = NULL;
    uint8_t             *data = NULL;
    size_t               sz = 0;
    ndfs_error_t         e;
    FIL                  out;
    FRESULT              fr;
    UINT                 bw = 0;

    name[0] = '\0';
    if (args == NULL || sscanf(args, "%95s %15s %23s", path, tmpl, name) < 2)
    {
        printf("usage: mkfs <fatpath> <floppy360|floppy12> [dirname]\r\n");
        return;
    }

    ndfs_image_options_init(&opts);
    if (strcasecmp(tmpl, "floppy360") == 0)
        opts.template_type = NDFS_TMPL_FLOPPY_360KB;
    else if (strcasecmp(tmpl, "floppy12") == 0)
        opts.template_type = NDFS_TMPL_FLOPPY_12MB;
    else
    {
        printf("mkfs: template must be floppy360 or floppy12 "
               "(SMD/Winchester exceed the in-RAM creator)\r\n");
        return;
    }
    snprintf(opts.directory_name, sizeof opts.directory_name, "%s",
             name[0] ? name : "NEW-DISK");

    e = ndfs_create_image(&fs, &opts);
    if (e != NDFS_OK)
    {
        printf("mkfs: create failed (err %d)\r\n", e);
        return;
    }
    e = ndfs_to_buffer(fs, &data, &sz);     /* serialize the fresh image */
    ndfs_close(fs);
    if (e != NDFS_OK)
    {
        printf("mkfs: serialize failed (err %d)\r\n", e);
        return;
    }

    if (ndm_fs_mount() != FR_OK)
    {
        ndfs_free_data(data);
        printf("mkfs: no card\r\n");
        return;
    }
    fr = f_open(&out, path, FA_WRITE | FA_CREATE_NEW);   /* never clobber */
    if (fr != FR_OK)
    {
        printf("mkfs: cannot create '%s'%s\r\n", path,
               (fr == FR_EXIST) ? " (exists - delete it first)" : "");
        ndfs_free_data(data);
        ndm_fs_unmount();
        return;
    }
    fr = f_write(&out, data, (UINT)sz, &bw);
    f_close(&out);
    ndfs_free_data(data);
    ndm_fs_unmount();

    if (fr == FR_OK && bw == sz)
        printf("mkfs: created %s  (%lu bytes, directory '%s')\r\n",
               path, (unsigned long)sz, opts.directory_name);
    else
        printf("mkfs: write failed\r\n");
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
        else if (strcasecmp(cmd, "type") == 0)
            ndfs_show_type(rest);
        else if (strcasecmp(cmd, "copyout") == 0)
            ndfs_copyout(rest);
        else if (strcasecmp(cmd, "copyin") == 0)
            ndfs_copyin(rest);
        else if (strcasecmp(cmd, "delete") == 0 || strcasecmp(cmd, "del") == 0)
            ndfs_delete_cmd(rest);
        else if (strcasecmp(cmd, "rename") == 0 || strcasecmp(cmd, "ren") == 0)
            ndfs_rename_cmd(rest);
        else if (strcasecmp(cmd, "users") == 0)
            ndfs_users_cmd();
        else if (strcasecmp(cmd, "useradd") == 0)
            ndfs_useradd_cmd(rest);
        else if (strcasecmp(cmd, "userdel") == 0)
            ndfs_userdel_cmd(rest);
        else if (strcasecmp(cmd, "quota") == 0)
            ndfs_quota_cmd(rest);
        else if (strcasecmp(cmd, "friends") == 0)
            ndfs_friends_cmd(rest);
        else if (strcasecmp(cmd, "friendadd") == 0)
            ndfs_friendadd_cmd(rest);
        else if (strcasecmp(cmd, "frienddel") == 0)
            ndfs_frienddel_cmd(rest);
        else if (strcasecmp(cmd, "boot") == 0)
            ndfs_boot_cmd();
        else if (strcasecmp(cmd, "sintran") == 0)
            ndfs_sintran_cmd();
        else if (strcasecmp(cmd, "xat") == 0)
            ndfs_xat_cmd(rest);
        else if (strcasecmp(cmd, "chmod") == 0)
            ndfs_chmod_cmd(rest);
        else if (strcasecmp(cmd, "help") == 0)
        {
            printf(" files : info | dir [user] | type <path> |"
                   " copyout <ndfs> <fat> | copyin <fat> <ndfs> |"
                   " delete <path> | rename <old> <new>\r\n");
            printf(" users : users | useradd <name> [pages] | userdel <index> |"
                   " quota <index> <pages>\r\n");
            printf(" perms : friends <user> | friendadd <user> <friend> [RWACD] |"
                   " frienddel <user> <friend> | chmod <path> <access-oct>\r\n");
            printf(" disk  : boot | sintran | xat <path>\r\n");
            printf(" exit\r\n");
        }
        else
            printf(" ? '%s'  ('help' lists commands)\r\n", cmd);
    }

    ndfs_close(g_fs);          /* final flush */
    g_fs = NULL;
    f_close(&g_fil);
    ndm_fs_unmount();
    printf("ndfs: closed %s\r\n", g_path);
}

#endif /* NDM_ENABLE_NDFS */
