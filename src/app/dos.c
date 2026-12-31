/**************************************************************************
** DOS MODE - FAT filesystem shell on the SD card                        **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "pico/stdlib.h"

#include "pico/time.h"    /* time_us_64 - bench/soak timing */
#include "FreeRTOS.h"     /* vTaskDelay - yield during the long soak loop */
#include "task.h"

#include "ff.h"
#include "sd_spi.h"
#include "sd_proto.h"     /* sd_proto_crc_errors() */
#include "ndm_copy.h"
#include "ndm_fs.h"       /* shared, ref-counted FAT mount */
#include "ndm_in_use.h"   /* images attached to a drive stay as they are */
#include "ndm_media.h"    /* bench: read through a mounted image */
#include "ndm_blockcache.h" /* bench: invalidate / bypass the block cache */
#include "commands.h"
#include "dos.h"
#if NDM_ENABLE_NDFS
#include "ndm_ndfs.h"     /* `ndfs <file>` - open an ND filesystem image */
#endif

/* One shared 512-byte staging buffer for copy/type. Static, not on the stack:
 * the console task has 2 KB and a 512-byte frame would eat a quarter of it. */
static BYTE g_buf[512];

/* Larger staging buffer for the speed test. A big f_read/f_write lets FatFs
 * take its multi-block CMD18/CMD25 fast path - a 512-byte-per-call loop would
 * measure per-call overhead, not the card. Static for the same stack reason. */
#define SPEED_BUF   8192
static BYTE g_speedbuf[SPEED_BUF] __attribute__((aligned(4)));

/* Runaway guard for `dir`. A corrupt cluster chain makes FatFs list forever;
 * cap it and say so rather than scroll until reset. No real FAT dir is this big. */
#define DIR_MAX_ENTRIES  4096

/* --- helpers ------------------------------------------------------------ */

/** FatFs result -> text. Printing "FR_NO_FILE" beats printing "error 4". */
static const char *fr_str(FRESULT fr)
{
    switch (fr)
    {
    case FR_OK:                  return "ok";
    case FR_DISK_ERR:            return "disk error";
    case FR_INT_ERR:             return "internal error";
    case FR_NOT_READY:           return "not ready (no card?)";
    case FR_NO_FILE:             return "no such file";
    case FR_NO_PATH:             return "no such path";
    case FR_INVALID_NAME:        return "invalid name";
    case FR_DENIED:              return "denied (dir not empty / read-only?)";
    case FR_EXIST:               return "already exists";
    case FR_INVALID_OBJECT:      return "invalid object";
    case FR_WRITE_PROTECTED:     return "write protected";
    case FR_INVALID_DRIVE:       return "invalid drive";
    case FR_NOT_ENABLED:         return "no work area";
    case FR_NO_FILESYSTEM:       return "no FAT filesystem";
    case FR_TIMEOUT:             return "timeout";
    case FR_LOCKED:              return "locked";
    case FR_NOT_ENOUGH_CORE:     return "out of memory (LFN buffer?)";
    case FR_TOO_MANY_OPEN_FILES: return "too many open files";
    case FR_INVALID_PARAMETER:   return "invalid parameter";
    default:                     return "unknown error";
    }
}

static void print_err(const char *what, FRESULT fr)
{
    printf("%s: %s (FRESULT %d)\r\n", what, fr_str(fr), (int)fr);
}

/** FAT type -> text, for the mount report. */
static const char *fs_type_str(BYTE type)
{
    switch (type)
    {
    case FS_FAT12: return "FAT12";
    case FS_FAT16: return "FAT16";
    case FS_FAT32: return "FAT32";
    case FS_EXFAT: return "exFAT";
    default:       return "unknown";
    }
}

/** Print a byte count in whatever unit keeps it readable. */
static void print_size(uint64_t bytes)
{
    if (bytes >= (1ull << 30))
        printf("%lu.%02lu GB", (unsigned long)(bytes >> 30),
               (unsigned long)(((bytes >> 20) & 1023) * 100 / 1024));
    else if (bytes >= (1ull << 20))
        printf("%lu.%02lu MB", (unsigned long)(bytes >> 20),
               (unsigned long)(((bytes >> 10) & 1023) * 100 / 1024));
    else if (bytes >= 1024)
        printf("%lu.%02lu KB", (unsigned long)(bytes >> 10),
               (unsigned long)((bytes & 1023) * 100 / 1024));
    else
        printf("%lu B", (unsigned long)bytes);
}

/* Human-readable size into buf, e.g. "60 B", "2.6 KiB", "45.9 KiB", "75.0 MiB".
 * Binary units (1024-based, hence the "i" - KiB/MiB/GiB), one decimal from KiB
 * up, whole bytes below 1 KiB. Integer-only: the tenths digit is (remainder *
 * 10 / 1024), so no soft-float is pulled in. Used by `dir` for the Size column;
 * print_size() (KB/MB, two decimals) is kept separate for the card report. */
static void human_size(char *buf, size_t bufsz, uint64_t bytes)
{
    if (bytes >= (1ull << 30))
        snprintf(buf, bufsz, "%lu.%1lu GiB", (unsigned long)(bytes >> 30),
                 (unsigned long)(((bytes >> 20) & 1023) * 10 / 1024));
    else if (bytes >= (1ull << 20))
        snprintf(buf, bufsz, "%lu.%1lu MiB", (unsigned long)(bytes >> 20),
                 (unsigned long)(((bytes >> 10) & 1023) * 10 / 1024));
    else if (bytes >= 1024)
        snprintf(buf, bufsz, "%lu.%1lu KiB", (unsigned long)(bytes >> 10),
                 (unsigned long)((bytes & 1023) * 10 / 1024));
    else
        snprintf(buf, bufsz, "%lu B", (unsigned long)bytes);
}

/** The card + filesystem facts, printed on entry to dos mode. */
static void report_card(void)
{
    FATFS *fs;
    DWORD free_clusters;
    FRESULT fr;
    uint64_t total_b, free_b;
    char label[24];
    DWORD vsn;

    printf("\r\n");
    printf("CARD      %s\r\n", sd_type_name());
    printf("BUS       SPI 1-bit @ %lu kHz\r\n",
           (unsigned long)(sd_get_clk_hz() / 1000));
    printf("CHECKSUM  %s, %lu damaged on the way since start\r\n",
           sd_proto_card_checks() ? "both ways" : "reading only: this card does not check writes",
           (unsigned long)sd_proto_crc_errors());

    if (sd_sector_count() != 0)
    {
        printf("CAPACITY  ");
        print_size((uint64_t)sd_sector_count() * 512ull);
        printf("  (%lu sectors)\r\n", (unsigned long)sd_sector_count());
    }

    fr = f_getfree("", &free_clusters, &fs);
    if (fr != FR_OK)
    {
        print_err("f_getfree", fr);
        return;
    }

    /* (total clusters - 2) reserved entries, per the FAT spec. */
    total_b = (uint64_t)(fs->n_fatent - 2) * fs->csize * 512ull;
    free_b  = (uint64_t)free_clusters * fs->csize * 512ull;

    printf("FS        %s", fs_type_str(fs->fs_type));
#if FF_USE_LABEL
    if (f_getlabel("", label, &vsn) == FR_OK)
    {
        if (label[0] != '\0')
            printf("  label \"%s\"", label);
        printf("  serial %04lX-%04lX",
               (unsigned long)(vsn >> 16), (unsigned long)(vsn & 0xFFFF));
    }
#else
    (void)label; (void)vsn;
#endif
    printf("\r\n");

    printf("CLUSTER   %lu bytes (%u sectors)\r\n",
           (unsigned long)fs->csize * 512ul, (unsigned)fs->csize);

    printf("TOTAL     ");
    print_size(total_b);
    printf("\r\nFREE      ");
    print_size(free_b);
    if (total_b != 0)
        printf("  (%lu%% used)",
               (unsigned long)(100ull - (free_b * 100ull / total_b)));
    printf("\r\n\r\n");
}

/* --- commands ----------------------------------------------------------- */

static void dos_dir(const char *args)
{
    /*
     * STATIC, not on the stack. FILINFO with LFN is ~280 bytes and DIR is not
     * tiny; together with cwd[] and printf's own appetite they overflowed the
     * console task's 2 KB stack and corrupted the adjacent DIR mid-traversal.
     * The tell: 8.3-only entries showed the PREVIOUS long name (corrupted
     * DIR.blk_ofs) and the last entry repeated forever (corrupted DIR.dptr).
     * configCHECK_FOR_STACK_OVERFLOW=2 missed it - the corruption never
     * reached the end-of-stack canary. Static is safe: the console is
     * single-task, so dir is never re-entered.
     */
    static DIR     dir;
    static FILINFO fno;
    static char    cwd[256];

    FRESULT fr;
    const char *path = (args != NULL && *args != '\0') ? args : ".";
    unsigned long files = 0, dirs = 0;

    if (path != args)       /* no folder given: the one we are in */
        path = (f_getcwd(cwd, sizeof(cwd)) == FR_OK) ? cwd : ".";
    printf("\r\nDirectory of %s\r\n\r\n", path);

    /* Column header + rule. The field widths here (Modified 16, Type 5, Size 9,
     * two spaces between columns) MUST stay in lock-step with the row printfs
     * below, or the header stops lining up over the data. Name has no width -
     * it runs to end-of-line, so long filenames are never truncated. */
    printf("%-16s  %-5s  %-9s  %s\r\n", "Modified", "Type", "Size", "Name");
    printf("----------------  -----  ---------  ----------------------------\r\n");

    fr = f_opendir(&dir, path);
    if (fr != FR_OK)
    {
        print_err("f_opendir", fr);
        return;
    }

    for (;;)
    {
        /*
         * Clear fname before EVERY f_readdir. FatFs's get_fileinfo uses
         * fno.fname[0]==0 as its "no LFN present, copy the 8.3 name" sentinel
         * (ff.c:2742) and returns early at end-of-directory (ff.c:2655) - but
         * it never clears fname[0] itself on those paths. So a reused FILINFO
         * carries the PREVIOUS entry's name into any 8.3-only entry, and never
         * goes empty at end-of-dir -> the classic infinite dir loop. The
         * contract is that the caller presents a cleared fname each read.
         */
        fno.fname[0] = '\0';

        fr = f_readdir(&dir, &fno);
        if (fr != FR_OK)
        {
            print_err("f_readdir", fr);
            break;
        }
        if (fno.fname[0] == '\0')
            break;                      /* end of directory */

        if (files + dirs >= DIR_MAX_ENTRIES)
        {
            printf("  ... stopped at %u entries (runaway guard - corrupt "
                   "directory chain?)\r\n", DIR_MAX_ENTRIES);
            break;
        }

        if (fno.fattrib & AM_DIR)
        {
            /* Directory row: Type = "<DIR>", Size column left blank (a byte
             * count for a directory is meaningless). Date/time is a fixed
             * 16-char "YYYY-MM-DD HH:MM"; the %-5s / %-9s fields and the two
             * spaces between them match the header and the file branch exactly
             * so the Name column starts at the same place on every row. */
            printf("%04u-%02u-%02u %02u:%02u  %-5s  %-9s  %s\r\n",
                   (unsigned)((fno.fdate >> 9) + 1980),
                   (unsigned)((fno.fdate >> 5) & 15),
                   (unsigned)(fno.fdate & 31),
                   (unsigned)(fno.ftime >> 11),
                   (unsigned)((fno.ftime >> 5) & 63),
                   "<DIR>",
                   "",              /* no size for directories */
                   fno.fname);
            dirs++;
        }
        else
        {
            /* File row: Type = "FILE", human-readable size right-justified in
             * the 9-wide Size column (e.g. " 45.9 KiB"). szbuf is on the stack
             * but tiny (<=16 B) and short-lived - the dir buffers that forced
             * static allocation (see top of function) are the FILINFO/DIR. */
            char szbuf[16];
            human_size(szbuf, sizeof(szbuf), (uint64_t)fno.fsize);
            printf("%04u-%02u-%02u %02u:%02u  %-5s  %9s  %s\r\n",
                   (unsigned)((fno.fdate >> 9) + 1980),
                   (unsigned)((fno.fdate >> 5) & 15),
                   (unsigned)(fno.fdate & 31),
                   (unsigned)(fno.ftime >> 11),
                   (unsigned)((fno.ftime >> 5) & 63),
                   "FILE",
                   szbuf,
                   fno.fname);
            files++;
        }
    }
    f_closedir(&dir);

    /* Footer, DOS-style but pluralised: "1 file, 1 directory" /
     * "2 files, 2 directories". No grand total - the per-file human sizes
     * already carry that scale, and a summed byte count added clutter. */
    printf("\r\n%lu file%s, %lu director%s\r\n\r\n",
           files, (files == 1) ? "" : "s",
           dirs,  (dirs == 1) ? "y" : "ies");
}

static void dos_cd(const char *args)
{
    FRESULT fr;
    char cwd[256];

    if (args == NULL || *args == '\0')
    {
        /* Bare `cd` prints where you are, like DOS. */
        if (f_getcwd(cwd, sizeof(cwd)) == FR_OK)
            printf("%s\r\n", cwd);
        return;
    }

    fr = f_chdir(args);
    if (fr != FR_OK)
    {
        print_err("cd", fr);
        return;
    }

    if (f_getcwd(cwd, sizeof(cwd)) == FR_OK)
        printf("%s\r\n", cwd);
}

/* Make a directory. FatFs f_mkdir needs FF_FS_READONLY==0 (it is), and takes a
 * relative or absolute path - so `mkdir /floppy` or `mkdir sub` both work. */
static void dos_mkdir(const char *args)
{
    FRESULT fr;

    if (args == NULL || *args == '\0')
    {
        printf("usage: mkdir <path>\r\n");
        return;
    }

    fr = f_mkdir(args);
    if (fr != FR_OK)
    {
        print_err("mkdir", fr);
        if (fr == FR_EXIST)
            printf("(already exists)\r\n");
    }
    else
    {
        printf("created %s\r\n", args);
    }
}

/** Split "a b" into two tokens in place. Returns false if the second is absent. */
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

    while (*sp == ' ' || *sp == '\t')
        sp++;
    if (*sp == '\0')
        return false;

    n = strlen(sp);
    if (n >= blen)
        return false;
    memcpy(b, sp, n + 1);
    return true;
}

/* An empty tape for the SCSI tape drive. The drive reads a tape up to the end
 * mark (four bytes FF) and writes that mark behind whatever it writes, so only
 * the first piece of the file is filled: a cartridge of 150 MB is made at once.
 * Behind the mark the file holds whatever the SD card had there. */
static void dos_mktape(const char *args)
{
    char path[128], size[8];
    unsigned long mb;
    FIL f;
    FRESULT fr;
    UINT wr = 0;
    FSIZE_t bytes;

    if (!split2(args, path, sizeof(path), size, sizeof(size)) ||
        (mb = strtoul(size, NULL, 10)) == 0u || mb > 500u)
    {
        printf("usage: mktape <file.tap> <MB, 1-500>\r\n");
        return;
    }
    fr = f_open(&f, path, FA_WRITE | FA_CREATE_NEW);
    if (fr != FR_OK)
    {
        print_err(path, fr);
        return;
    }
    bytes = (FSIZE_t)mb * 1024u * 1024u;
    memset(g_speedbuf, 0xFF, 1024u);
    fr = f_write(&f, g_speedbuf, 1024u, &wr);
    if (fr == FR_OK)
        fr = f_lseek(&f, bytes);
    /* On a full card f_lseek stops early and says nothing. */
    if (fr == FR_OK && (wr != 1024u || f_tell(&f) != bytes))
        fr = FR_DENIED;
    if (fr == FR_OK)
        fr = f_close(&f);
    else
        (void)f_close(&f);
    if (fr != FR_OK)
    {
        print_err("mktape", fr);
        (void)f_unlink(path);
        return;
    }
    printf("created %s, an empty tape of %lu MB\r\n", path, mb);
}

/* An image in an emulated drive, or the log while it runs, must stay as it is:
 * whoever has it open would go on writing into space given to other files.
 * Says so and answers true. Call it with the media lock held, and keep the lock
 * until the file is changed. */
static bool refuse_in_use(const char *what, const char *path)
{
    char where[16];

    if (ndm_image_in_use(path, true, NULL, where, sizeof(where)))
        printf("%s: '%s' is in use by drive %s - eject it from the drive first\r\n", what, path, where);
    else if (ndm_log_in_use(path))
        printf("%s: '%s' is in use by the log - stop the log first\r\n", what, path);
    else
        return false;
    return true;
}

/* Ctrl-C and nothing else: a terminal program may send a line feed after the
 * carriage return, and a copy of minutes must not end on that. */
#define COPY_STOP_KEY 0x03

typedef struct copy_view
{
    absolute_time_t start;
    uint32_t        next_ms;    /* when to write the line again */
    bool            shown;
} copy_view;

/** After every buffer: the progress line once a second, and the stop key. */
static bool copy_step(void *ctx, uint64_t done, uint64_t total)
{
    copy_view *v = ctx;
    const uint32_t ms = (uint32_t)(absolute_time_diff_us(v->start, get_absolute_time()) / 1000);
    char line[64];
    int  c;

    if (ms >= v->next_ms)
    {
        ndm_copy_line(line, sizeof(line), done, total, ms);
        printf("\r%-46s (Ctrl-C stops)", line);
        fflush(stdout);
        v->shown   = true;
        v->next_ms = ms + 1000u;
    }
    while ((c = getchar_timeout_us(0)) != PICO_ERROR_TIMEOUT)
        if (c == COPY_STOP_KEY)
            return false;
    vTaskDelay(1);      /* the file transfer (lowest priority) wants a turn too */
    return true;
}

static void dos_copy(const char *args)
{
    char src[128], dst[128];
    FIL fs_in, fs_out;
    FRESULT fr, fc;
    uint64_t total = 0;
    copy_view view = { 0 };
    ndm_copy_end end;
    uint32_t ms;

    if (!split2(args, src, sizeof(src), dst, sizeof(dst)))
    {
        printf("usage: copy <source> <dest>\r\n");
        return;
    }

    fr = f_open(&fs_in, src, FA_READ);
    if (fr != FR_OK) { print_err(src, fr); return; }

    /* CREATE_NEW, not CREATE_ALWAYS: refuse to silently destroy an existing
     * file. The user can `delete` first if they mean it. */
    fr = f_open(&fs_out, dst, FA_WRITE | FA_CREATE_NEW);
    if (fr != FR_OK)
    {
        print_err(dst, fr);
        if (fr == FR_EXIST)
            printf("(refusing to overwrite - 'delete %s' first)\r\n", dst);
        f_close(&fs_in);
        return;
    }

    view.start   = get_absolute_time();
    view.next_ms = 1000u;       /* nothing for a file that is done at once */
    end = ndm_copy_run(&fs_in, &fs_out, g_speedbuf, sizeof(g_speedbuf), copy_step, &view, &total, &fr);
    ms = (uint32_t)(absolute_time_diff_us(view.start, get_absolute_time()) / 1000);

    f_close(&fs_in);
    fc = f_close(&fs_out);
    if (end == NDM_COPY_DONE && fc != FR_OK)
    {
        end = NDM_COPY_WRITE_ERROR;
        fr  = fc;
    }
    if (view.shown)
        printf("\r%-62s\r", "");

    switch (end)
    {
    case NDM_COPY_DONE:
        printf("copied ");
        print_size(total);
        if (ms > 0)
        {
            printf(" in %lu ms (", (unsigned long)ms);
            print_size(total * 1000ull / ms);
            printf("/s)");
        }
        printf("\r\n");
        return;
    case NDM_COPY_STOPPED:     printf("copy: stopped after "); print_size(total); printf("\r\n"); break;
    case NDM_COPY_FULL:        printf("copy: the card is full\r\n"); break;
    case NDM_COPY_READ_ERROR:  print_err("read", fr); break;
    case NDM_COPY_WRITE_ERROR: print_err("write", fr); break;
    }

    /* Half an image under the name of a whole one is a trap. This command made
     * the file; but it may have been put in a drive since. */
    ndm_media_lock();
    fr = refuse_in_use("copy", dst) ? FR_LOCKED : f_unlink(dst);
    ndm_media_unlock();
    if (fr == FR_OK)
        printf("%s is not kept\r\n", dst);
    else
        printf("%s is there, but not all of it\r\n", dst);
}

static void dos_rename(const char *args)
{
    char from[128], to[128];
    FRESULT fr;

    if (!split2(args, from, sizeof(from), to, sizeof(to)))
    {
        printf("usage: rename <oldname> <newname>\r\n");
        return;
    }

    ndm_media_lock();
    if (refuse_in_use("rename", from))
    {
        ndm_media_unlock();
        return;
    }
    if (ndm_into_itself(from, to))
    {
        ndm_media_unlock();
        printf("rename: '%s' is inside '%s': a folder cannot be moved into itself\r\n", to, from);
        return;
    }
    fr = f_rename(from, to);
    ndm_media_unlock();
    if (fr != FR_OK)
        print_err("rename", fr);
    else
        printf("%s -> %s\r\n", from, to);
}

static void dos_delete(const char *args)
{
    FRESULT fr;

    if (args == NULL || *args == '\0')
    {
        printf("usage: delete <file|dir>\r\n");
        return;
    }

    ndm_media_lock();
    if (refuse_in_use("delete", args))
    {
        ndm_media_unlock();
        return;
    }
    fr = f_unlink(args);
    ndm_media_unlock();
    if (fr != FR_OK)
    {
        print_err("delete", fr);
        if (fr == FR_DENIED)
            printf("(a directory must be empty, and the file must not be open)\r\n");
        return;
    }
    printf("deleted %s\r\n", args);
}

static void dos_type(const char *args)
{
    FIL f;
    FRESULT fr;
    UINT rd;
    uint64_t shown = 0;

    if (args == NULL || *args == '\0')
    {
        printf("usage: type <file>\r\n");
        return;
    }

    fr = f_open(&f, args, FA_READ);
    if (fr != FR_OK) { print_err(args, fr); return; }

    printf("\r\n");
    for (;;)
    {
        fr = f_read(&f, g_buf, sizeof(g_buf), &rd);
        if (fr != FR_OK) { print_err("read", fr); break; }
        if (rd == 0) break;

        for (UINT i = 0; i < rd; i++)
        {
            uint8_t c = g_buf[i];
            /* Printable + CR/LF/TAB pass through; everything else becomes '.'
             * so a stray binary file cannot scramble the terminal. */
            if (c == '\n' || c == '\r' || c == '\t' || (c >= 0x20 && c < 0x7F))
                putchar(c);
            else
                putchar('.');
        }
        shown += rd;
    }
    f_close(&f);

    printf("\r\n-- ");
    print_size(shown);
    printf(" --\r\n");
}

/*
 * Write a file, time it, read it back, time it, report throughput.
 * File is IO.DAT, overwritten if present (per Ronny's spec).
 *
 * This is ALSO the write-path validation: `dos` mount + f_getfree only proved
 * READS (and on FAT32 f_getfree reads the cached FSInfo free-count, so it does
 * not even walk the FAT). CMD24/CMD25 write and the data-response handshake are
 * first exercised here. A wrong byte count, a hang, or a readback mismatch all
 * point at sd_write_blocks / write_data.
 */
static void dos_speed(const char *args)
{
    const char *name = "IO.DAT";
    FIL f;
    FRESULT fr;
    UINT bw, br;
    uint32_t mb = 4;                    /* default test size */
    uint64_t total, done;
    absolute_time_t t0;
    uint32_t ms;

    if (args != NULL && *args != '\0')
    {
        long v = strtol(args, NULL, 10);
        if (v >= 1 && v <= 256)
            mb = (uint32_t)v;
        else
            printf("(size out of range 1..256 MB, using %lu)\r\n", (unsigned long)mb);
    }
    total = (uint64_t)mb * 1024u * 1024u;

    /* Fill the staging buffer with a position-independent pattern so a
     * readback mismatch is a real content check, not just a length check. */
    for (int i = 0; i < SPEED_BUF; i++)
        g_speedbuf[i] = (BYTE)(i ^ (i >> 8) ^ 0x5A);

    /* --- WRITE (overwrite: FA_CREATE_ALWAYS) --- */
    ndm_media_lock();
    if (refuse_in_use("speed", name))
    {
        ndm_media_unlock();
        return;
    }
    fr = f_open(&f, name, FA_WRITE | FA_CREATE_ALWAYS);
    ndm_media_unlock();
    if (fr != FR_OK) { print_err(name, fr); return; }

    printf("\r\nwriting %lu MB to %s ...\r\n", (unsigned long)mb, name);
    done = 0;
    t0 = get_absolute_time();
    while (done < total)
    {
        UINT chunk = (UINT)((total - done < SPEED_BUF) ? (total - done) : SPEED_BUF);
        fr = f_write(&f, g_speedbuf, chunk, &bw);
        if (fr != FR_OK) { print_err("write", fr); f_close(&f); return; }
        if (bw != chunk) { printf("short write - disk full?\r\n"); f_close(&f); return; }
        done += bw;
    }
    /* f_sync forces the FAT + directory + any buffered data to the card, so
     * the timing includes the real cost of durability, not just RAM buffering. */
    f_sync(&f);
    ms = (uint32_t)(absolute_time_diff_us(t0, get_absolute_time()) / 1000);
    f_close(&f);

    printf("WRITE  ");
    print_size(total);
    if (ms > 0)
    {
        printf("  %lu ms  ", (unsigned long)ms);
        print_size(total * 1000ull / ms);
        printf("/s");
    }
    printf("\r\n");

    /* --- READ back --- */
    fr = f_open(&f, name, FA_READ);
    if (fr != FR_OK) { print_err(name, fr); return; }

    done = 0;
    bool mismatch = false;
    t0 = get_absolute_time();
    for (;;)
    {
        fr = f_read(&f, g_speedbuf, SPEED_BUF, &br);
        if (fr != FR_OK) { print_err("read", fr); f_close(&f); return; }
        if (br == 0) break;

        /* Verify the first and last byte of each chunk - cheap, and catches a
         * read that returns the wrong sector (the suspected `dir` bug). */
        if (g_speedbuf[0] != (BYTE)(0 ^ 0x5A) ||
            g_speedbuf[br - 1] != (BYTE)((br - 1) ^ ((br - 1) >> 8) ^ 0x5A))
            mismatch = true;

        done += br;
    }
    ms = (uint32_t)(absolute_time_diff_us(t0, get_absolute_time()) / 1000);
    f_close(&f);

    printf("READ   ");
    print_size(done);
    if (ms > 0)
    {
        printf("  %lu ms  ", (unsigned long)ms);
        print_size(done * 1000ull / ms);
        printf("/s");
    }
    printf("\r\n");

    if (done != total)
        printf("** SIZE MISMATCH: wrote %llu, read %llu **\r\n",
               (unsigned long long)total, (unsigned long long)done);
    else if (mismatch)
        printf("** CONTENT MISMATCH: readback data is wrong (read-path bug) **\r\n");
    else
        printf("OK - %lu MB verified\r\n", (unsigned long)mb);
    printf("\r\n");
}

/*
 * Raw diagnostic: dump the on-disk directory sectors via sd_read_blocks,
 * BYPASSING FatFs entirely, and read each sector TWICE to check the read is
 * deterministic. This separates "my driver returns wrong/flaky data at a
 * sector boundary" from "FatFs directory traversal is broken" - the two
 * candidates for the `dir` runaway.
 */
static void dos_dbg(const char *args)
{
    (void)args;
    /* FAT32 root dir physical LBA = database + (dirbase-2)*csize.
     * (FAT12/16 keep the root dir at a fixed sector = dirbase.) */
    uint32_t lba;
    static BYTE s1[512], s2[512];
    FATFS *fs = ndm_fs_get();

    printf("\r\nFATFS  type=%d database=%lu dirbase=%lu csize=%u n_fatent=%lu crc errors=%lu\r\n",
           (int)fs->fs_type, (unsigned long)fs->database,
           (unsigned long)fs->dirbase, (unsigned)fs->csize,
           (unsigned long)fs->n_fatent, (unsigned long)sd_proto_crc_errors());

    if (fs->fs_type == FS_FAT32 || fs->fs_type == FS_EXFAT)
        lba = (uint32_t)fs->database + ((uint32_t)fs->dirbase - 2) * fs->csize;
    else
        lba = (uint32_t)fs->dirbase;

    printf("root dir LBA = %lu\r\n", (unsigned long)lba);

    for (uint32_t s = 0; s < 3; s++)
    {
        /* FatFs's own lock keeps the discs and the file transfer off the card. */
        bool locked = ff_mutex_take(0) != 0;
        bool ok1 = locked && sd_read_blocks(s1, lba + s, 1);
        bool ok2 = locked && sd_read_blocks(s2, lba + s, 1);   /* same sector again */
        bool same = (memcmp(s1, s2, 512) == 0);

        if (locked)
            ff_mutex_give(0);

        printf("\r\n--- sector %lu (LBA %lu)  read1=%d read2=%d  deterministic=%s ---\r\n",
               (unsigned long)s, (unsigned long)(lba + s),
               ok1, ok2, same ? "YES" : "NO <-- FLAKY READ");

        /* Full 512 bytes: every 32-byte dir entry in the sector. */
        for (int i = 0; i < 512; i += 16)
        {
            printf("%03X: ", i);
            for (int j = 0; j < 16; j++)
                printf("%02X ", s1[i + j]);
            printf(" ");
            for (int j = 0; j < 16; j++)
            {
                uint8_t c = s1[i + j];
                putchar((c >= 0x20 && c < 0x7F) ? c : '.');
            }
            printf("\r\n");
        }
    }
    printf("\r\n");
}

static void dos_exit(const char *args)
{
    (void)args;

    /* Drop our mount reference (unmounts + flushes when no one else holds it). */
    ndm_fs_unmount();
    console_exit_mode();
    printf("left dos mode\r\n");
}

/* Read `region` bytes of (ctrl,unit) from position 0 through the block cache, in
 * one-ND-page chunks (what the bridge actually issues). @return false on error. */
static bool bench_read_region(unsigned ctrl, unsigned unit, uint32_t region)
{
    uint32_t off = 0;
    while (off < region)
    {
        uint32_t n = (region - off < 2048u) ? (region - off) : 2048u;
        if (!ndm_bcache_read((uint8_t)ctrl, (uint8_t)unit, off, g_speedbuf, n))
            return false;
        off += n;
    }
    return true;
}

/* MB/s * 100 for `bytes` moved in `us` microseconds (integer, no FP).
 * MB/s = bytes / us  (since bytes/(us/1e6)/1e6 == bytes/us). */
static uint32_t mbps_x100(uint32_t bytes, uint64_t us)
{
    return (us == 0) ? 0u : (uint32_t)(((uint64_t)bytes * 100u) / us);
}

/* `bench [ctrl] [unit] [kb] [iters]` - time the block-cache READ path three ways
 * so you can validate reads WITH vs WITHOUT the cache:
 *   cold   : invalidate, then read the region once  (all misses -> SD)
 *   warm   : read it `iters` times                  (all hits   -> PSRAM)
 *   bypass : cache disabled, read it `iters` times   (every read -> SD)
 * Reports us/pass, MB/s and the warm-vs-bypass speedup. Defaults: smd unit 0,
 * 64 KB, 20 iters. NOTE: run when no controller transfer is active - the cache
 * is single-core-task by contract (the storage worker), so a concurrent bus
 * transfer would race this benchmark's cache access. */
static void dos_bench(const char *args)
{
    unsigned      ctrl = NDM_CTRL_SMD, unit = 0, kb = 64, iters = 20;
    uint32_t      size, region;
    uint64_t      cold_us, warm_us, byp_us;
    uint32_t      i;
    bool          ok = true;

    if (args != NULL)
    {
        char *p = (char *)args, *end;
        unsigned long v;
        v = strtoul(p, &end, 0); if (end != p) { ctrl  = (unsigned)v; p = end; }
        v = strtoul(p, &end, 0); if (end != p) { unit  = (unsigned)v; p = end; }
        v = strtoul(p, &end, 0); if (end != p) { kb    = (unsigned)v; p = end; }
        v = strtoul(p, &end, 0); if (end != p) { iters = (unsigned)v; p = end; }
    }
    if (iters == 0) iters = 1;
    if (ctrl >= NDM_CTRL_COUNT) ctrl = NDM_CTRL_SMD;

    if (!ndm_media_present((ndm_ctrl)ctrl, (uint8_t)unit))
    {
        printf("bench: no media on ctrl %u unit %u\r\n", ctrl, unit);
        return;
    }
    size   = ndm_media_size((ndm_ctrl)ctrl, (uint8_t)unit);
    region = kb * 1024u;
    if (region > size) region = size;
    if (region == 0)
    {
        printf("bench: empty media\r\n");
        return;
    }

    printf("bench: ctrl %u unit %u  region %u KB  iters %u  (2048B chunks)\r\n",
           ctrl, unit, (unsigned)(region / 1024u), iters);

    /* COLD: force misses, read once. */
    ndm_bcache_set_bypass(false);
    ndm_bcache_invalidate((uint8_t)ctrl, (uint8_t)unit);
    ndm_bcache_reset_stats();
    {
        uint64_t t0 = time_us_64();
        ok = bench_read_region(ctrl, unit, region);
        cold_us = time_us_64() - t0;
    }
    if (!ok) { printf("bench: read error (cold)\r\n"); return; }

    /* WARM: repeated reads should all hit. */
    {
        uint64_t t0 = time_us_64();
        for (i = 0; i < iters && ok; i++)
            ok = bench_read_region(ctrl, unit, region);
        warm_us = time_us_64() - t0;
    }
    if (!ok) { printf("bench: read error (warm)\r\n"); return; }

    /* BYPASS: cache off, every read goes to the SD. */
    ndm_bcache_set_bypass(true);
    {
        uint64_t t0 = time_us_64();
        for (i = 0; i < iters && ok; i++)
            ok = bench_read_region(ctrl, unit, region);
        byp_us = time_us_64() - t0;
    }
    ndm_bcache_set_bypass(false);
    if (!ok) { printf("bench: read error (bypass)\r\n"); return; }

    {
        uint64_t warm_per = warm_us / iters;
        uint64_t byp_per  = byp_us  / iters;
        uint32_t wm = mbps_x100(region, warm_per);
        uint32_t bm = mbps_x100(region, byp_per);
        uint32_t cm = mbps_x100(region, cold_us);
        uint32_t sx = (warm_per == 0) ? 0u
                      : (uint32_t)((byp_per * 100u) / warm_per);   /* speedup x100 */
        uint32_t hits = 0, misses = 0;
        ndm_bcache_reset_stats();  /* leave counters clean (bench already reset) */
        (void)hits; (void)misses;

        printf("  cold   (miss->SD)  : %llu us         %u.%02u MB/s\r\n",
               (unsigned long long)cold_us, cm / 100u, cm % 100u);
        printf("  warm   (cache hit) : %llu us/pass    %u.%02u MB/s\r\n",
               (unsigned long long)warm_per, wm / 100u, wm % 100u);
        printf("  bypass (SD each)   : %llu us/pass    %u.%02u MB/s\r\n",
               (unsigned long long)byp_per, bm / 100u, bm % 100u);
        printf("  speedup warm vs bypass: %u.%02ux\r\n", sx / 100u, sx % 100u);
    }
}

/* --- integrity: CRC32 + the cache read/write soak ---------------------- */

/* Standard reflected CRC-32 (poly 0xEDB88320), streaming. Caller seeds with
 * 0xFFFFFFFF and finalises with ^0xFFFFFFFF. */
static uint32_t crc32_buf(uint32_t crc, const uint8_t *d, uint32_t n)
{
    uint32_t i;
    int k;
    for (i = 0; i < n; i++)
    {
        crc ^= d[i];
        for (k = 0; k < 8; k++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
    }
    return crc;
}

/* Soak scratch geometry: a small, RESTORED window we are allowed to churn. */
#define SOAK_SECTOR          2048u
#define SOAK_SCRATCH_SECTORS 16u                    /* 32 KiB churned + restored */
static uint8_t g_soak_save[SOAK_SCRATCH_SECTORS * SOAK_SECTOR];
static uint8_t g_soak_a[SOAK_SECTOR];
static uint8_t g_soak_b[SOAK_SECTOR];

/* Deterministic page content for (sector, generation) - reproducible with no
 * shadow buffer, so a read-back can be checked against the exact bytes written. */
static void soak_fill(uint8_t *page, unsigned sector, unsigned gen)
{
    uint32_t k;
    for (k = 0; k < SOAK_SECTOR; k++)
        page[k] = (uint8_t)(sector * 13u + gen * 7u + k);
}

/* CRC32 the WHOLE attached image via the RAW media path (bypasses the cache, so
 * it reflects what is actually on the SD). Yields periodically so the 10-min
 * soak's long CRC passes never stall USB. @return false on a read error. */
static bool media_crc(unsigned ctrl, unsigned unit, uint32_t size, uint32_t *out)
{
    uint32_t crc = 0xFFFFFFFFu, off = 0, chunks = 0;
    while (off < size)
    {
        uint32_t n = (size - off < SOAK_SECTOR) ? (size - off) : SOAK_SECTOR;
        if (!ndm_media_read((ndm_ctrl)ctrl, (uint8_t)unit, off, g_soak_a, n))
            return false;
        crc = crc32_buf(crc, g_soak_a, n);
        off += n;
        if ((++chunks & 255u) == 0)
            vTaskDelay(1);                          /* keep core 0 + USB alive */
    }
    *out = crc ^ 0xFFFFFFFFu;
    return true;
}

/* `crc <file>` - CRC32 + size of any FAT file, for before/after validation. */
static void dos_crc(const char *args)
{
    FIL      f;
    uint32_t crc = 0xFFFFFFFFu;
    uint64_t total = 0;
    UINT     br;

    if (args == NULL || *args == '\0') { printf("usage: crc <file>\r\n"); return; }
    if (ndm_fs_mount() != FR_OK) { printf("crc: no card\r\n"); return; }
    if (f_open(&f, args, FA_READ) != FR_OK)
    {
        ndm_fs_unmount();
        printf("crc: cannot open %s (open elsewhere? path?)\r\n", args);
        return;
    }
    for (;;)
    {
        if (f_read(&f, g_speedbuf, SPEED_BUF, &br) != FR_OK || br == 0)
            break;
        crc = crc32_buf(crc, g_speedbuf, br);
        total += br;
    }
    f_close(&f);
    ndm_fs_unmount();
    printf("crc: %s  %llu bytes  CRC32=%08lx\r\n",
           args, (unsigned long long)total, (unsigned long)(crc ^ 0xFFFFFFFFu));
}

/* `soak [minutes] [ctrl] [unit]` - hammer the block-cache READ+WRITE path and
 * PROVE the image is not corrupted:
 *   - baseline CRC32 of the whole image (raw SD),
 *   - churn a small restored scratch window: each write is read back (cache
 *     coherency) and, periodically, re-read after a cache invalidate (durability
 *     - the bytes really reached the SD),
 *   - stress eviction by reading random sectors across the WHOLE image twice and
 *     asserting the two reads agree (a corrupted line would differ),
 *   - restore the scratch window and re-CRC: final CRC == baseline CRC proves the
 *     file ends BYTE-IDENTICAL (no mangling, writes stayed contained).
 * Runs standalone (the cache is single-core-task by contract). Any key aborts. */
static void dos_soak(const char *args)
{
    unsigned minutes = 10, ctrl = NDM_CTRL_SMD, unit = 0, i;
    uint32_t size, base, base_crc = 0, fin_crc = 0, filesectors;
    uint32_t ops = 0, writes = 0, reads = 0, mism = 0, durfail = 0, consfail = 0;
    uint8_t  gen[SOAK_SCRATCH_SECTORS];
    uint64_t seed, deadline, nexthb;
    bool     fatal = false;

    if (args != NULL)
    {
        char *p = (char *)args, *end; unsigned long v;
        v = strtoul(p, &end, 0); if (end != p) { minutes = (unsigned)v; p = end; }
        v = strtoul(p, &end, 0); if (end != p) { ctrl    = (unsigned)v; p = end; }
        v = strtoul(p, &end, 0); if (end != p) { unit    = (unsigned)v; p = end; }
    }
    if (minutes == 0) minutes = 1;
    if (ctrl >= NDM_CTRL_COUNT) ctrl = NDM_CTRL_SMD;

    if (!ndm_media_present((ndm_ctrl)ctrl, (uint8_t)unit))
    { printf("soak: no media on ctrl %u unit %u\r\n", ctrl, unit); return; }
    if (!ndm_media_writable((ndm_ctrl)ctrl, (uint8_t)unit))
    { printf("soak: media not writable (active/read-only)\r\n"); return; }

    size = ndm_media_size((ndm_ctrl)ctrl, (uint8_t)unit);
    if (size < SOAK_SCRATCH_SECTORS * SOAK_SECTOR * 2u)
    { printf("soak: media too small\r\n"); return; }
    filesectors = size / SOAK_SECTOR;

    /* Scratch window: sector-aligned, near the middle, clear of page 0. */
    base = (size / 2u) & ~(SOAK_SECTOR - 1u);
    if (base + SOAK_SCRATCH_SECTORS * SOAK_SECTOR > size)
        base = (size - SOAK_SCRATCH_SECTORS * SOAK_SECTOR) & ~(SOAK_SECTOR - 1u);

    printf("soak: ctrl %u unit %u  %u min  image %u KB  scratch @%u KB (%u KiB)\r\n",
           ctrl, unit, minutes, size / 1024u, base / 1024u,
           (SOAK_SCRATCH_SECTORS * SOAK_SECTOR) / 1024u);
    printf("soak: computing baseline CRC (raw SD scan)...\r\n");
    if (!media_crc(ctrl, unit, size, &base_crc))
    { printf("soak: baseline CRC read error\r\n"); return; }
    printf("soak: baseline CRC=%08lx\r\n", (unsigned long)base_crc);

    /* Save the original scratch bytes so we can restore the file exactly. */
    for (i = 0; i < SOAK_SCRATCH_SECTORS; i++)
        if (!ndm_media_read((ndm_ctrl)ctrl, (uint8_t)unit,
                            base + i * SOAK_SECTOR,
                            &g_soak_save[i * SOAK_SECTOR], SOAK_SECTOR))
        { printf("soak: could not snapshot scratch\r\n"); return; }

    /* Establish a known scratch state (generation 0). */
    for (i = 0; i < SOAK_SCRATCH_SECTORS; i++)
    {
        gen[i] = 0;
        soak_fill(g_soak_a, i, 0);
        if (!ndm_bcache_write(ctrl, unit, base + i * SOAK_SECTOR, g_soak_a, SOAK_SECTOR))
        { printf("soak: scratch init write failed\r\n"); fatal = true; break; }
    }

    seed     = time_us_64() | 1u;
    deadline = time_us_64() + (uint64_t)minutes * 60u * 1000000u;
    nexthb   = time_us_64() + 20u * 1000000u;
    printf("soak: running... (any key aborts)\r\n");

    while (!fatal && time_us_64() < deadline)
    {
        unsigned  s;
        uint32_t  fs;

        /* WRITE a scratch sector, then read it back and compare (coherency). */
        seed = seed * 6364136223846793005ull + 1442695040888963407ull;
        s = (unsigned)((seed >> 33) % SOAK_SCRATCH_SECTORS);
        gen[s]++;
        soak_fill(g_soak_a, s, gen[s]);
        if (!ndm_bcache_write(ctrl, unit, base + s * SOAK_SECTOR, g_soak_a, SOAK_SECTOR))
        { printf("soak: WRITE FAIL sector %u\r\n", s); fatal = true; break; }
        writes++;
        if (!ndm_bcache_read(ctrl, unit, base + s * SOAK_SECTOR, g_soak_b, SOAK_SECTOR))
        { printf("soak: READ FAIL sector %u\r\n", s); fatal = true; break; }
        reads++;
        if (memcmp(g_soak_a, g_soak_b, SOAK_SECTOR) != 0)
        { if (++mism <= 3) printf("soak: MISMATCH read-back sector %u gen %u\r\n", s, gen[s]); }

        /* EVICTION stress: two reads of a random image sector must agree. */
        seed = seed * 6364136223846793005ull + 1442695040888963407ull;
        fs = (uint32_t)((seed >> 33) % filesectors);
        if (ndm_bcache_read(ctrl, unit, fs * SOAK_SECTOR, g_soak_a, SOAK_SECTOR) &&
            ndm_bcache_read(ctrl, unit, fs * SOAK_SECTOR, g_soak_b, SOAK_SECTOR))
        {
            reads += 2;
            if (memcmp(g_soak_a, g_soak_b, SOAK_SECTOR) != 0)
            { if (++consfail <= 3) printf("soak: CONSISTENCY FAIL sector %lu\r\n", (unsigned long)fs); }
        }

        /* DURABILITY: every 64 ops, invalidate then re-read from fresh SD. */
        if ((ops & 63u) == 0)
        {
            ndm_bcache_invalidate((uint8_t)ctrl, (uint8_t)unit);
            soak_fill(g_soak_a, s, gen[s]);
            if (ndm_bcache_read(ctrl, unit, base + s * SOAK_SECTOR, g_soak_b, SOAK_SECTOR) &&
                memcmp(g_soak_a, g_soak_b, SOAK_SECTOR) != 0)
            { if (++durfail <= 3) printf("soak: DURABILITY FAIL sector %u\r\n", s); }
        }

        ops++;
        if ((ops & 15u) == 0)
            vTaskDelay(1);                      /* let other core-0 tasks + USB run */

        if (time_us_64() >= nexthb)
        {
            uint64_t now = time_us_64();
            uint32_t rem = (now >= deadline) ? 0u
                                             : (uint32_t)((deadline - now) / 1000000u);
            printf("soak: %us left  ops=%lu w=%lu r=%lu  mism=%lu dur=%lu cons=%lu\r\n",
                   rem, (unsigned long)ops, (unsigned long)writes, (unsigned long)reads,
                   (unsigned long)mism, (unsigned long)durfail, (unsigned long)consfail);
            nexthb += 20u * 1000000u;
        }
        if (getchar_timeout_us(0) != PICO_ERROR_TIMEOUT)
        { printf("soak: aborted by key\r\n"); break; }
    }

    /* Final scratch state must survive a cold re-read (durability of last write). */
    ndm_bcache_invalidate((uint8_t)ctrl, (uint8_t)unit);
    for (i = 0; i < SOAK_SCRATCH_SECTORS; i++)
    {
        soak_fill(g_soak_a, i, gen[i]);
        if (!ndm_bcache_read(ctrl, unit, base + i * SOAK_SECTOR, g_soak_b, SOAK_SECTOR) ||
            memcmp(g_soak_a, g_soak_b, SOAK_SECTOR) != 0)
            durfail++;
    }

    /* RESTORE the original bytes so the image ends exactly as it started. */
    for (i = 0; i < SOAK_SCRATCH_SECTORS; i++)
        if (!ndm_bcache_write(ctrl, unit, base + i * SOAK_SECTOR,
                              &g_soak_save[i * SOAK_SECTOR], SOAK_SECTOR))
            printf("soak: RESTORE FAIL sector %u (image may differ!)\r\n", i);
    ndm_bcache_invalidate((uint8_t)ctrl, (uint8_t)unit);

    printf("soak: computing final CRC...\r\n");
    if (!media_crc(ctrl, unit, size, &fin_crc))
        printf("soak: final CRC read error\r\n");

    {
        bool crcok = (fin_crc == base_crc);
        bool pass  = !fatal && mism == 0 && durfail == 0 && consfail == 0 && crcok;
        printf("soak: DONE  ops=%lu writes=%lu reads=%lu\r\n",
               (unsigned long)ops, (unsigned long)writes, (unsigned long)reads);
        printf("soak: mismatch=%lu durability_fail=%lu consistency_fail=%lu\r\n",
               (unsigned long)mism, (unsigned long)durfail, (unsigned long)consfail);
        printf("soak: CRC baseline=%08lx final=%08lx  %s\r\n",
               (unsigned long)base_crc, (unsigned long)fin_crc,
               crcok ? "MATCH (file byte-identical)" : "*** DIFFER - FILE CHANGED ***");
        printf("soak: VERDICT=%s\r\n", pass ? "PASS" : "FAIL");
    }
}

/* The DOS mode table. `help` in commands.c walks whatever table is active,
 * so this needs no help implementation of its own. */
static const command DOS_COMMANDS[] = {
    { "help",   "this list",                          handle_help },
    { "dir",    "list directory [path]",              dos_dir     },
    { "cd",     "change directory <path> (cd .. = up)", dos_cd    },
    { "mkdir",  "make directory <path>",              dos_mkdir   },
    { "copy",   "copy <source> <dest>",               dos_copy    },
    { "mktape", "make an empty SCSI tape <file.tap> <MB>", dos_mktape },
    { "rename", "rename <oldname> <newname>",         dos_rename  },
    { "delete", "delete <file|dir>",                  dos_delete  },
    { "del",    NULL,                                 dos_delete  }, /* alias: hidden from help */
    { "erase",  NULL,                                 dos_delete  }, /* alias: hidden from help */
    { "rm",     NULL,                                 dos_delete  }, /* alias: hidden from help */
    { "type",   "print a text file <file>",           dos_type    },
#if NDM_ENABLE_NDFS
    { "ndfs",   "open an ND filesystem image <file>",  handle_ndfs },
    { "mkfs",   "create a blank ND image <fat> <tmpl>", handle_mkfs },
#endif
    { "speed",  "throughput test: write+read IO.DAT [MB]", dos_speed, true },
    { "bench",  "block-cache read A/B: bench [ctrl] [unit] [kb] [iters]", dos_bench, true },
    { "crc",    "CRC32 + size of a file: crc <file>",             dos_crc,  true },
    { "soak",   "cache R/W integrity soak: soak [min] [ctrl] [unit]", dos_soak, true },
    { "dbg",    "raw dump of root dir sectors (diagnostic)", dos_dbg,   true },
    { "advanced","show/hide diagnostic commands: advanced on|off", handle_advanced },
    { "exit",   "unmount and leave dos mode",         dos_exit    },
};

#define DOS_COUNT (sizeof(DOS_COMMANDS) / sizeof(DOS_COMMANDS[0]))

/* How many entries of the card's root `format` shows before it asks. */
#define FORMAT_SHOW  12u

/* List what a format would destroy. @return false if the card has no
 * readable volume (it is still a card, and may hold something else). */
static bool format_show_content(void)
{
    static DIR     dir;        /* static: see dos_dir() */
    static FILINFO fi;
    unsigned n = 0u;
    FRESULT  fr = ndm_fs_mount();

    if (fr != FR_OK)
    {
        printf("CONTENT   no FAT volume that can be read (%s)\r\n", fr_str(fr));
        return false;
    }
    report_card();
    if (f_opendir(&dir, "/") == FR_OK)
    {
        /* The limit: a damaged folder can go round in circles for ever. */
        while (n < DIR_MAX_ENTRIES)
        {
            fi.fname[0] = '\0';         /* FatFs does not clear it: see dos_dir() */
            if (f_readdir(&dir, &fi) != FR_OK || fi.fname[0] == '\0')
                break;
            if (n < FORMAT_SHOW)
                printf("  %s%s\r\n", fi.fname, (fi.fattrib & AM_DIR) ? "/" : "");
            n++;
        }
        f_closedir(&dir);
        if (n > FORMAT_SHOW)
            printf("  ... %u more\r\n", n - FORMAT_SHOW);
        if (n >= DIR_MAX_ENTRIES)
            printf("the top folder does not end: it is damaged\r\n");
        else
            printf("%u files and folders at the top of the card\r\n", n);
    }
    ndm_fs_unmount();
    return true;
}

/* Write a test file, read it back, compare every byte: a card can accept a
 * format and still not keep what is written to it. 32 MB: past the first part of
 * the card, where a used one is worn most. @return true if it does. */
#define FORMAT_TEST_MB  32u

static bool format_test(void)
{
    static FIL f;
    const char *name = "/LOKITEST.TMP";
    uint32_t  *w = (uint32_t *)(void *)g_speedbuf;
    uint32_t   x, i, b, wrong = 0u;
    unsigned   pass;
    UINT       n;
    FRESULT    fr = FR_OK;

    for (pass = 0u; pass < 2u && fr == FR_OK; pass++)       /* 0 = write, 1 = compare */
    {
        fr = f_open(&f, name, (pass == 0u) ? (FA_WRITE | FA_CREATE_ALWAYS) : FA_READ);
        if (fr != FR_OK)
            break;
        x = 0x2545F491u;                                    /* xorshift32: every block differs */
        for (b = 0u; b < FORMAT_TEST_MB * 1024u * 1024u / SPEED_BUF && fr == FR_OK; b++)
        {
            if (pass == 1u)
            {
                fr = f_read(&f, g_speedbuf, SPEED_BUF, &n);
                if (fr == FR_OK && n != SPEED_BUF)
                    fr = FR_DISK_ERR;
            }
            for (i = 0u; i < SPEED_BUF / 4u; i++)
            {
                x ^= x << 13; x ^= x >> 17; x ^= x << 5;
                if (pass == 0u)
                    w[i] = x;
                else if (w[i] != x)
                    wrong++;
            }
            if (pass == 0u)
            {
                fr = f_write(&f, g_speedbuf, SPEED_BUF, &n);
                if (fr == FR_OK && n != SPEED_BUF)
                    fr = FR_DISK_ERR;
            }
        }
        if (fr == FR_OK)
            fr = f_close(&f);
        else
            (void)f_close(&f);
    }
    (void)f_unlink(name);
    if (fr != FR_OK)
        print_err("format: test file", fr);
    else if (wrong != 0u)
        printf("format: %lu of %lu test words came back WRONG\r\n", (unsigned long)wrong,
               (unsigned long)(FORMAT_TEST_MB * 1024u * 1024u / 4u));
    else
        printf("TEST      %u MB written, read back and compared: no errors\r\n", FORMAT_TEST_MB);
    return fr == FR_OK && wrong == 0u;
}

/* Images attached to emulated drives keep the card open. `close` ejects them.
 * @return false if one belongs to a controller that is live on the ND bus. */
static bool format_images(bool close)
{
    unsigned c;
    uint8_t  u;

    for (c = 0u; c < NDM_CTRL_COUNT; c++)
    {
        for (u = 0u; u < ndm_media_ctrl_units((ndm_ctrl)c); u++)
        {
            const char *name = ndm_media_attached((ndm_ctrl)c, u);

            if (name == NULL)
                continue;
            if (ndm_media_active((ndm_ctrl)c, u))
            {
                printf("format: %s unit %u (%s) is in use by the ND; nothing erased\r\n",
                       ndm_media_ctrl_name((ndm_ctrl)c), u, name);
                return false;
            }
            printf("attached  %s unit %u: %s\r\n",
                   ndm_media_ctrl_name((ndm_ctrl)c), u, name);
        }
    }
    if (!close)
        return true;
    /* A second pass: nothing is closed unless all of them may be. */
    for (c = 0u; c < NDM_CTRL_COUNT; c++)
        for (u = 0u; u < ndm_media_ctrl_units((ndm_ctrl)c); u++)
            (void)ndm_media_eject((ndm_ctrl)c, u);
    return true;
}

/* The word must be typed in full and in capitals: there is no way back. */
void handle_format(const char *args)
{
    FRESULT  fr;
    unsigned c;
    bool     ok;

    if (!ndm_fs_card_present())
    {
        printf("\r\nNo SD card detected (or it would not initialise).\r\n");
        return;
    }
    if (strcmp(args, "ERASE") != 0)
    {
        printf("\r\nCARD      %s   ", sd_type_name());
        print_size((uint64_t)sd_sector_count() * 512ull);
        printf("\r\n");
        (void)format_show_content();
        (void)format_images(false);
        printf("\r\nNothing is erased yet. EVERYTHING on this card will be lost when you type:\r\n"
               "  format ERASE\r\n");
        return;
    }
    if (!format_images(true))
        return;
    printf("format: erasing. Leave the card and the power alone...\r\n");
    fr = ndm_fs_format(g_speedbuf, sizeof(g_speedbuf));
    if (fr == FR_LOCKED)
    {
        printf("format: something still uses the card (the debug log?); nothing erased\r\n");
        return;
    }
    if (fr != FR_OK)
    {
        print_err("format", fr);
        return;
    }
    fr = ndm_fs_mount();
    if (fr != FR_OK)
    {
        print_err("format: the new volume cannot be opened", fr);
        return;
    }
    /* The folders the emulated drives look for their images in. */
    for (c = 0u; c < NDM_CTRL_COUNT; c++)
    {
        fr = f_mkdir(ndm_media_ctrl_folder((ndm_ctrl)c));
        if (fr != FR_OK && fr != FR_EXIST)      /* several controllers share one */
        {
            print_err(ndm_media_ctrl_folder((ndm_ctrl)c), fr);
            ndm_fs_unmount();
            return;
        }
    }
    report_card();
    printf("testing the card, about a minute...\r\n");
    ok = format_test();
    ndm_fs_unmount();
    printf(ok ? "format: DONE, the card is empty and ready\r\n"
              : "format: this card does not keep its data. DO NOT USE IT.\r\n");
}

void handle_dos(const char *args)
{
    FRESULT fr;

    (void)args;

    if (!ndm_fs_card_present())
    {
        printf("\r\nNo SD card detected (or it would not initialise).\r\n");
        printf("Check the card is seated in the BB48R's on-board slot.\r\n");
        return;
    }

    /* Mount via the shared ref-counted mount (so the debug log sink can hold
     * the volume at the same time without a double f_mount). */
    fr = ndm_fs_mount();
    if (fr != FR_OK)
    {
        print_err("mount", fr);
        if (fr == FR_NO_FILESYSTEM)
            printf("The card has no FAT/exFAT filesystem. Leave it as it is, or see: format\r\n");
        return;
    }

    report_card();
    printf("dos mode - 'help' for commands, 'exit' to leave\r\n");
    console_enter_mode(DOS_COMMANDS, DOS_COUNT, "dos> ");
}
