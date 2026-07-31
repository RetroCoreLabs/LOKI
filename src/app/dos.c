/**************************************************************************
** DOS MODE - FAT filesystem shell on the SD card                        **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "pico/stdlib.h"

#include "pico/time.h"    /* time_us_64 - bench timing */

#include "ff.h"
#include "sd_spi.h"
#include "ndm_fs.h"       /* shared, ref-counted FAT mount */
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
static BYTE g_speedbuf[SPEED_BUF];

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

    if (f_getcwd(cwd, sizeof(cwd)) == FR_OK)
        printf("\r\nDirectory of %s\r\n\r\n", cwd);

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

static void dos_copy(const char *args)
{
    char src[128], dst[128];
    FIL fs_in, fs_out;
    FRESULT fr;
    UINT rd, wr;
    uint64_t total = 0;
    absolute_time_t t0;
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

    t0 = get_absolute_time();
    for (;;)
    {
        fr = f_read(&fs_in, g_buf, sizeof(g_buf), &rd);
        if (fr != FR_OK) { print_err("read", fr); break; }
        if (rd == 0) break;

        fr = f_write(&fs_out, g_buf, rd, &wr);
        if (fr != FR_OK) { print_err("write", fr); break; }
        if (wr != rd) { printf("short write - disk full?\r\n"); break; }

        total += wr;
    }
    ms = (uint32_t)(absolute_time_diff_us(t0, get_absolute_time()) / 1000);

    f_close(&fs_in);
    f_close(&fs_out);

    if (fr == FR_OK)
    {
        printf("copied ");
        print_size(total);
        if (ms > 0)
        {
            printf(" in %lu ms (", (unsigned long)ms);
            print_size(total * 1000ull / ms);
            printf("/s)");
        }
        printf("\r\n");
    }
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

    fr = f_rename(from, to);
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

    fr = f_unlink(args);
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
    fr = f_open(&f, name, FA_WRITE | FA_CREATE_ALWAYS);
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

    printf("\r\nFATFS  type=%d database=%lu dirbase=%lu csize=%u n_fatent=%lu\r\n",
           (int)fs->fs_type, (unsigned long)fs->database,
           (unsigned long)fs->dirbase, (unsigned)fs->csize,
           (unsigned long)fs->n_fatent);

    if (fs->fs_type == FS_FAT32 || fs->fs_type == FS_EXFAT)
        lba = (uint32_t)fs->database + ((uint32_t)fs->dirbase - 2) * fs->csize;
    else
        lba = (uint32_t)fs->dirbase;

    printf("root dir LBA = %lu\r\n", (unsigned long)lba);

    for (uint32_t s = 0; s < 3; s++)
    {
        bool ok1 = sd_read_blocks(s1, lba + s, 1);
        bool ok2 = sd_read_blocks(s2, lba + s, 1);   /* same sector again */
        bool same = (memcmp(s1, s2, 512) == 0);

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

/* The DOS mode table. `help` in commands.c walks whatever table is active,
 * so this needs no help implementation of its own. */
static const command DOS_COMMANDS[] = {
    { "help",   "this list",                          handle_help },
    { "dir",    "list directory [path]",              dos_dir     },
    { "cd",     "change directory <path> (cd .. = up)", dos_cd    },
    { "mkdir",  "make directory <path>",              dos_mkdir   },
    { "copy",   "copy <source> <dest>",               dos_copy    },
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
    { "speed",  "throughput test: write+read IO.DAT [MB]", dos_speed },
    { "bench",  "block-cache read A/B: bench [ctrl] [unit] [kb] [iters]", dos_bench },
    { "dbg",    "raw dump of root dir sectors (diagnostic)", dos_dbg },
    { "exit",   "unmount and leave dos mode",         dos_exit    },
};

#define DOS_COUNT (sizeof(DOS_COMMANDS) / sizeof(DOS_COMMANDS[0]))

void handle_dos(const char *args)
{
    FRESULT fr;

    (void)args;

    if (!sd_init())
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
            printf("The card has no FAT/exFAT filesystem. Format it on a PC.\r\n");
        return;
    }

    report_card();
    printf("dos mode - 'help' for commands, 'exit' to leave\r\n");
    console_enter_mode(DOS_COMMANDS, DOS_COUNT, "dos> ");
}
