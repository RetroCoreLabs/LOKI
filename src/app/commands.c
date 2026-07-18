/**************************************************************************
** CONSOLE COMMAND TABLE + MODES                                         **
**                                                                       **
** Pattern reused from RC422Dev/src/commands.cpp, extended with modes.   **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#include <stdio.h>
#include <string.h>
#include <stdbool.h>

#include "pico/stdlib.h"
#include "pico/bootrom.h"
#include "FreeRTOS.h"
#include "task.h"

#include "commands.h"
#include "chipinfo.h"
#include "timekeep.h"
#include "buildinfo.h"

#if NDM_ENABLE_DEBUG
#include "ndm_dbg.h"
#endif

#if NDM_ENABLE_DOS
#include "dos.h"
#endif

/* The ROOT table. Adding a command = adding a row; `help` walks this same
 * array, so the help text physically cannot drift from what is implemented. */
static const Command ROOT_COMMANDS[] = {
    { "help",  "this list",                                      handleHelp  },
    { "chip",  "RP2350 stepping, E9 status, clocks, SDK, build", handleChip  },
    { "build", "build number, modules, compile time",           handleBuild },
    { "info",  "firmware + FreeRTOS heap/version info",          handleInfo  },
    { "task",  "list FreeRTOS tasks (core 0 only)",              handleTask  },
    { "date",    "show current date (set with settime)",         handleDate    },
    { "time",    "show current time (set with settime)",         handleTime    },
    { "settime", "set the clock: settime YYYY-MM-DD HH:MM:SS",   handleSetTime },
#if NDM_ENABLE_DEBUG
    { "debug",   "bus debug logger: debug on|off|test [n]|status", handleDebug },
#endif
#if NDM_ENABLE_DOS
    /* The ONE place a build option touches the table. This is the "small
     * tweak" carve-out - selecting a ROW, not selecting a subsystem. The
     * subsystem itself (src/app/dos.c, src/fs/) is chosen by CMake. */
    { "dos",   "enter FAT filesystem mode (SD card)",            handleDos   },
#endif
    { "reset", "reboot into BOOTSEL (USB mass storage)",         handleReset },
};

#define ROOT_COUNT (sizeof(ROOT_COMMANDS) / sizeof(ROOT_COMMANDS[0]))

/* The ACTIVE table. Starts at root; `dos` points it elsewhere. */
static const Command *g_tbl    = ROOT_COMMANDS;
static size_t         g_count  = ROOT_COUNT;
static const char    *g_prompt = "ndm> ";

void console_enter_mode(const Command *tbl, size_t count, const char *prompt)
{
    if (tbl == NULL || count == 0)
        return;
    g_tbl    = tbl;
    g_count  = count;
    g_prompt = (prompt != NULL) ? prompt : "> ";
}

void console_exit_mode(void)
{
    g_tbl    = ROOT_COMMANDS;
    g_count  = ROOT_COUNT;
    g_prompt = "ndm> ";
}

const char *console_prompt(void)
{
    return g_prompt;
}

bool console_in_mode(void)
{
    return (g_tbl != ROOT_COMMANDS);
}

void handleHelp(const char *args)
{
    (void)args;

    printf("\r\n");
    if (!console_in_mode())
        printf("NDModulE - ND Controller card Emulator   HAL: %s\r\n\r\n", NDM_HAL_NAME);

    /* Walks the ACTIVE table - so `help` inside dos mode lists dos commands,
     * with no second help implementation to keep in sync. */
    for (size_t i = 0; i < g_count; i++)
        printf("  %-8s %s\r\n", g_tbl[i].name, g_tbl[i].helpText);

    printf("\r\n");
}

void handleInfo(const char *args)
{
    (void)args;

    printf("\r\n");
    printf("FIRMWARE  NDModulE  %s %s\r\n", __DATE__, __TIME__);
    printf("FREERTOS  %s\r\n", tskKERNEL_VERSION_NUMBER);
    printf("CORES     FreeRTOS on %d core(s); core 1 is bare-metal (bus loop)\r\n",
           (int)configNUMBER_OF_CORES);
    printf("HEAP      %u free / %u total, min ever free %u\r\n",
           (unsigned)xPortGetFreeHeapSize(),
           (unsigned)configTOTAL_HEAP_SIZE,
           (unsigned)xPortGetMinimumEverFreeHeapSize());
    printf("MODULES   FAT:%s DOS:%s\r\n",
           NDM_ENABLE_FAT ? "yes" : "no",
           NDM_ENABLE_DOS ? "yes" : "no");
    printf("\r\n");
}

void handleTask(const char *args)
{
    (void)args;

    /* Only core 0's tasks exist - the bus loop on core 1 is not a task and is
     * deliberately invisible to the scheduler. */
    printf("\r\nTASK            STATE PRI  STACK  NUM\r\n");
#if (configUSE_TRACE_FACILITY == 1) && (configUSE_STATS_FORMATTING_FUNCTIONS == 1)
    {
        char buf[512];
        vTaskList(buf);
        printf("%s\r\n", buf);
    }
#else
    printf("(configUSE_TRACE_FACILITY / STATS_FORMATTING disabled)\r\n");
#endif
    printf("core 1: bare-metal bus loop (not scheduled)\r\n\r\n");
}

void handleReset(const char *args)
{
    (void)args;
    printf("\r\nRebooting into BOOTSEL...\r\n");
    sleep_ms(100);
    reset_usb_boot(0, 0);
}

void processCommand(char *input)
{
    char *name;
    char *args;

    if (input == NULL)
        return;

    while (*input == ' ' || *input == '\t')
        input++;
    if (*input == '\0')
        return;

    /* Split "name rest-of-line" at the first blank. */
    name = input;
    args = strpbrk(input, " \t");
    if (args != NULL)
    {
        *args++ = '\0';
        while (*args == ' ' || *args == '\t')
            args++;
    }
    else
    {
        args = input + strlen(input);   /* empty tail, never NULL */
    }

    for (size_t i = 0; i < g_count; i++)
    {
        if (strcasecmp(name, g_tbl[i].name) == 0)
        {
            g_tbl[i].handler(args);
            return;
        }
    }

    printf("unknown command '%s' - try 'help'\r\n", name);
}
