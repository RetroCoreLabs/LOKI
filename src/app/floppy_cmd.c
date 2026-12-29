/**************************************************************************
** FLOPPY IMAGE SUB-SHELL - see floppy_cmd.h. Thin front-end over          **
** ndm_media; all attach/list/block logic lives there.                    **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "commands.h"       /* command table + console_enter/exit_mode + handle_help */
#include "ndm_media.h"
#include "floppy_cmd.h"
#include "ndm_config.h"
#include "ndm_config_fw.h"   /* which floppy controllers this boot runs */

#define FLOPPY_LIST_MAX 32

/* Last `list` result, so `attach <n>` can select by index. */
static char g_list[FLOPPY_LIST_MAX][NDM_NAME_MAX];
static int  g_list_n = 0;

/* A drive is "<unit>" on the floppy controller at thumbwheel 0, or
 * "<tw>:<unit>" on another one (floppy controllers 0 and 1, units 0-3). */
typedef struct
{
    ndm_ctrl slot;
    uint8_t  tw;
    uint8_t  unit;
} drive;

static bool controller_running(uint8_t tw)
{
    const ndm_config *c = ndm_config_running();
    unsigned i;
    for (i = 0u; i < c->dev_count; i++)
        if (c->dev[i].kind == (uint8_t)NDM_KIND_FLOPPY && c->dev[i].tw == tw)
            return true;
    return false;
}

static bool parse_drive(const char *s, drive *d)
{
    const char *colon = strchr(s, ':');
    char *end;
    long tw = 0, unit;
    int slot;

    if (colon != NULL)
    {
        tw = strtol(s, &end, 10);
        if (end != colon)
            return false;
        s = colon + 1;
    }
    unit = strtol(s, &end, 10);
    if (*s == '\0' || *end != '\0' || tw < 0 || tw > 255)
        return false;
    slot = ndm_media_slot("floppy", (uint8_t)tw);
    if (slot < 0 || unit < 0 || unit >= (long)ndm_media_ctrl_units((ndm_ctrl)slot))
        return false;
    d->slot = (ndm_ctrl)slot;
    d->tw   = (uint8_t)tw;
    d->unit = (uint8_t)unit;
    return true;
}

static void drive_name(const drive *d, char *out, size_t n)
{
    if (d->tw == 0u)
        snprintf(out, n, "%u", (unsigned)d->unit);
    else
        snprintf(out, n, "%u:%u", (unsigned)d->tw, (unsigned)d->unit);
}

static void bad_drive(void)
{
    printf(" drive is <unit> (0-3) or <controller>:<unit> (1:0 .. 1:3)\r\n");
}

/* Show what is on each floppy drive (also printed on entry). */
static void print_status(void)
{
    uint8_t tw;
    for (tw = 0u; tw < 2u; tw++)
    {
        drive d;
        int slot = ndm_media_slot("floppy", tw);
        if (slot < 0 || (tw != 0u && !controller_running(tw)))
            continue;
        if (!controller_running(tw))
            printf(" (no floppy controller on thumbwheel 0 in the running configuration)\r\n");
        d.slot = (ndm_ctrl)slot;
        d.tw   = tw;
        for (d.unit = 0u; d.unit < ndm_media_ctrl_units(d.slot); d.unit++)
        {
            char dn[8];
            const char *n = ndm_media_attached(d.slot, d.unit);
            drive_name(&d, dn, sizeof dn);
            if (n != NULL)
                printf(" floppy %-4s %-20s (%lu bytes%s)\r\n", dn, n,
                       (unsigned long)ndm_media_size(d.slot, d.unit),
                       ndm_media_readonly(d.slot, d.unit) ? ", read-only" : "");
            else
                printf(" floppy %-4s <empty>\r\n", dn);
        }
    }
}

static void floppy_status(const char *args)
{
    (void)args;
    print_status();
}

static void floppy_list(const char *args)
{
    int cnt, i;
    (void)args;

    cnt = ndm_media_list(NDM_CTRL_FLOPPY, g_list, FLOPPY_LIST_MAX);
    if (cnt < 0)
    {
        g_list_n = 0;
        printf(" no %s folder (or no card)\r\n", ndm_media_ctrl_folder(NDM_CTRL_FLOPPY));
        return;
    }
    g_list_n = (cnt < FLOPPY_LIST_MAX) ? cnt : FLOPPY_LIST_MAX;

    printf(" images in %s:\r\n", ndm_media_ctrl_folder(NDM_CTRL_FLOPPY));
    for (i = 0; i < g_list_n; i++)
        printf("  %2d  %s\r\n", i + 1, g_list[i]);
    if (cnt == 0)
        printf("  (none)\r\n");
    else if (cnt > g_list_n)
        printf("  ... (%d more not shown)\r\n", cnt - g_list_n);
}

/* attach <drive> <index|filename> - index from the last `list`, else a
 * filename; "-" ejects. Takes effect at once and goes into the saved
 * configuration (kept over a power cut after `config save`). */
static void floppy_attach(const char *args)
{
    char        buf[80];
    char       *ut, *fn;
    drive       d;
    char        dn[8];
    char        buf2[48];                   /* the drive that has the file */
    const char *name;

    strncpy(buf, (args != NULL) ? args : "", sizeof buf - 1);
    buf[sizeof buf - 1] = '\0';
    ut = strtok(buf, " \t");
    fn = strtok(NULL, " \t");
    if (ut == NULL || fn == NULL)
    {
        printf(" usage: attach <drive> <index|filename|->\r\n");
        return;
    }
    if (!parse_drive(ut, &d))
    {
        bad_drive();
        return;
    }
    drive_name(&d, dn, sizeof dn);
    if (strcmp(fn, "-") == 0)
    {
        printf(ndm_media_eject(d.slot, d.unit) ? " floppy %s ejected\r\n"
                                               : " floppy %s was empty\r\n", dn);
        return;
    }

    /* A bare number (no dot) selects from the last `list`; otherwise a name. */
    if (fn[0] >= '1' && fn[0] <= '9' && strchr(fn, '.') == NULL)
    {
        int idx = atoi(fn);
        if (idx < 1 || idx > g_list_n)
        {
            printf(" index %d not in list - run 'list' first\r\n", idx);
            return;
        }
        name = g_list[idx - 1];
    }
    else
    {
        name = fn;
    }

    if (ndm_media_elsewhere(d.slot, d.unit, name, buf2, sizeof buf2))
    {
        printf(" %s is already in %s: take it out there first\r\n", name, buf2);
        return;
    }
    if (ndm_media_attach(d.slot, d.unit, name))
        printf(" floppy %s <- %s\r\n", dn, name);
    else
        printf(" attach failed (no such file in %s, or no card)\r\n",
               ndm_media_ctrl_folder(d.slot));
}

static void floppy_eject(const char *args)
{
    drive d;
    char  dn[8];

    if (args == NULL || !parse_drive(args, &d))
    {
        bad_drive();
        return;
    }
    drive_name(&d, dn, sizeof dn);
    if (ndm_media_eject(d.slot, d.unit))
        printf(" floppy %s ejected\r\n", dn);
    else
        printf(" floppy %s was empty\r\n", dn);
}

/* dump <0|1> [byte-pos] - hexdump 256 bytes; verifies block read (diagnostic). */
static void floppy_dump(const char *args)
{
    char     buf[48];
    char    *ut, *ps;
    int      i, j;
    drive    d;
    uint32_t pos;
    uint8_t  data[256];

    strncpy(buf, (args != NULL) ? args : "", sizeof buf - 1);
    buf[sizeof buf - 1] = '\0';
    ut = strtok(buf, " \t");
    ps = strtok(NULL, " \t");
    if (ut == NULL)
    {
        printf(" usage: dump <drive> [byte-pos]\r\n");
        return;
    }
    if (!parse_drive(ut, &d))
    {
        bad_drive();
        return;
    }
    pos  = (ps != NULL) ? (uint32_t)strtoul(ps, NULL, 0) : 0;

    if (!ndm_media_present(d.slot, d.unit))
    {
        printf(" that floppy is empty\r\n");
        return;
    }
    if (!ndm_media_read(d.slot, d.unit, pos, data, sizeof data))
    {
        printf(" read failed at %lu\r\n", (unsigned long)pos);
        return;
    }

    for (i = 0; i < (int)sizeof data; i += 16)
    {
        printf(" %06lx  ", (unsigned long)(pos + (uint32_t)i));
        for (j = 0; j < 16; j++)
            printf("%02x ", data[i + j]);
        printf(" ");
        for (j = 0; j < 16; j++)
        {
            uint8_t ch = data[i + j];
            putchar((ch >= 0x20 && ch < 0x7F) ? (char)ch : '.');
        }
        printf("\r\n");
    }
}

static void floppy_exit(const char *args)
{
    (void)args;
    console_exit_mode();
}

static const command FLOPPY_COMMANDS[] = {
    { "help",   "this list",                                  handle_help   },
    { "list",   "list *.img in the floppy folder",            floppy_list   },
    { "ls",     "list *.img in the floppy folder",            floppy_list   },
    { "status", "show what is in each floppy drive",          floppy_status },
    { "attach", "attach <drive> <index|filename|->",          floppy_attach },
    { "eject",  "eject <drive>",                              floppy_eject  },
    { "dump",   "hexdump <drive> [byte-pos]  (diagnostic)",   floppy_dump   },
    { "exit",   "leave floppy mode",                          floppy_exit   },
};
#define FLOPPY_COUNT (sizeof(FLOPPY_COMMANDS) / sizeof(FLOPPY_COMMANDS[0]))

/* `floppy`                       enter floppy mode
 * `floppy <drive> <index|name|->` swap at once, from the main prompt
 * A drive is 0-3, or 1:0 .. 1:3 on the second floppy controller. */
void handle_floppy(const char *args)
{
    if (args != NULL && args[0] != '\0')
    {
        if (strchr(args, ' ') == NULL)
        {
            printf(" usage: floppy <drive> <index|filename|->   (or 'floppy' for floppy mode)\r\n");
            return;
        }
        floppy_attach(args);
        return;
    }
    console_enter_mode(FLOPPY_COMMANDS, FLOPPY_COUNT, "floppy> ");
    printf("floppy mode - 'list', 'attach <drive> <n>', 'eject <drive>'; 'help'/'exit'.\r\n"
           "a drive is 0-3, or 1:0-1:3 on a second floppy controller.\r\n"
           "from the main prompt: 'floppy <drive> <name>' swaps in one line.\r\n");
    print_status();
}
