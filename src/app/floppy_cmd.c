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

#define FLOPPY_LIST_MAX 32

/* Last `list` result, so `attach <n>` can select by index. */
static char g_list[FLOPPY_LIST_MAX][NDM_NAME_MAX];
static int  g_list_n = 0;

static uint8_t floppy_units(void)
{
    return ndm_media_ctrl_units(NDM_CTRL_FLOPPY);
}

/* Show what is on each floppy unit (also printed on entry). */
static void print_status(void)
{
    uint8_t u;
    for (u = 0; u < floppy_units(); u++)
    {
        const char *n = ndm_media_attached(NDM_CTRL_FLOPPY, u);
        if (n != NULL)
            printf(" floppy %u: %-20s (%lu bytes%s)\r\n", (unsigned)u, n,
                   (unsigned long)ndm_media_size(NDM_CTRL_FLOPPY, u),
                   ndm_media_readonly(NDM_CTRL_FLOPPY, u) ? ", read-only" : "");
        else
            printf(" floppy %u: <empty>\r\n", (unsigned)u);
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

/* attach <0|1> <index|filename> - index from the last `list`, else a filename. */
static void floppy_attach(const char *args)
{
    char        buf[80];
    char       *ut, *fn;
    int         unit;
    const char *name;

    strncpy(buf, (args != NULL) ? args : "", sizeof buf - 1);
    buf[sizeof buf - 1] = '\0';
    ut = strtok(buf, " \t");
    fn = strtok(NULL, " \t");
    if (ut == NULL || fn == NULL)
    {
        printf(" usage: attach <0|1> <index|filename>\r\n");
        return;
    }

    unit = atoi(ut);
    if (unit < 0 || unit >= (int)floppy_units())
    {
        printf(" unit must be 0..%u\r\n", (unsigned)(floppy_units() - 1));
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

    if (ndm_media_attach(NDM_CTRL_FLOPPY, (uint8_t)unit, name))
        printf(" floppy %d <- %s\r\n", unit, name);
    else
        printf(" attach failed (no such file in %s, or no card)\r\n",
               ndm_media_ctrl_folder(NDM_CTRL_FLOPPY));
}

static void floppy_eject(const char *args)
{
    int unit;

    if (args == NULL || args[0] == '\0')
    {
        printf(" usage: eject <0|1>\r\n");
        return;
    }
    unit = atoi(args);
    if (unit < 0 || unit >= (int)floppy_units())
    {
        printf(" unit must be 0..%u\r\n", (unsigned)(floppy_units() - 1));
        return;
    }
    if (ndm_media_eject(NDM_CTRL_FLOPPY, (uint8_t)unit))
        printf(" floppy %d ejected\r\n", unit);
    else
        printf(" floppy %d was empty\r\n", unit);
}

/* dump <0|1> [byte-pos] - hexdump 256 bytes; verifies block read (diagnostic). */
static void floppy_dump(const char *args)
{
    char     buf[48];
    char    *ut, *ps;
    int      unit, i, j;
    uint32_t pos;
    uint8_t  data[256];

    strncpy(buf, (args != NULL) ? args : "", sizeof buf - 1);
    buf[sizeof buf - 1] = '\0';
    ut = strtok(buf, " \t");
    ps = strtok(NULL, " \t");
    if (ut == NULL)
    {
        printf(" usage: dump <0|1> [byte-pos]\r\n");
        return;
    }
    unit = atoi(ut);
    pos  = (ps != NULL) ? (uint32_t)strtoul(ps, NULL, 0) : 0;

    if (!ndm_media_present(NDM_CTRL_FLOPPY, (uint8_t)unit))
    {
        printf(" floppy %d is empty\r\n", unit);
        return;
    }
    if (!ndm_media_read(NDM_CTRL_FLOPPY, (uint8_t)unit, pos, data, sizeof data))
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
    { "status", "show floppy 0/1 attachments",                floppy_status },
    { "attach", "attach <0|1> <index|filename>",              floppy_attach },
    { "eject",  "eject <0|1>",                                floppy_eject  },
    { "dump",   "hexdump <0|1> [byte-pos]  (diagnostic)",     floppy_dump   },
    { "exit",   "leave floppy mode",                          floppy_exit   },
};
#define FLOPPY_COUNT (sizeof(FLOPPY_COMMANDS) / sizeof(FLOPPY_COMMANDS[0]))

void handle_floppy(const char *args)
{
    (void)args;
    console_enter_mode(FLOPPY_COMMANDS, FLOPPY_COUNT, "floppy> ");
    printf("floppy mode - 'list', 'attach <0|1> <n>', 'eject'; 'help'/'exit'.\r\n");
    print_status();
}
