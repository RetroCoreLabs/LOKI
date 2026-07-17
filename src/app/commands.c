/**************************************************************************
** CONSOLE COMMAND TABLE                                                 **
**                                                                       **
** Pattern reused from RC422Dev/src/commands.cpp.                        **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#include <stdio.h>
#include <string.h>
#include <ctype.h>

#include "pico/stdlib.h"
#include "pico/bootrom.h"
#include "FreeRTOS.h"
#include "task.h"

#include "commands.h"
#include "chipinfo.h"

/* The one table. Adding a command = adding a row here; `help` walks this same
 * array, so the help text physically cannot drift from what is implemented. */
static const Command COMMANDS[] = {
    { "help",  "this list",                                     handleHelp  },
    { "chip",  "RP2350 stepping, E9 status, clocks, SDK, build", handleChip  },
    { "info",  "firmware + FreeRTOS heap/version info",          handleInfo  },
    { "task",  "list FreeRTOS tasks (core 0 only)",              handleTask  },
    { "reset", "reboot into BOOTSEL (USB mass storage)",         handleReset },
};

#define COMMAND_COUNT (sizeof(COMMANDS) / sizeof(COMMANDS[0]))

void handleHelp(const char *args)
{
    (void)args;

    printf("\r\nNDModulE - ND Controller card Emulator\r\n");
    printf("HAL: %s\r\n\r\n", NDM_HAL_NAME);

    for (size_t i = 0; i < COMMAND_COUNT; i++)
        printf("  %-8s %s\r\n", COMMANDS[i].name, COMMANDS[i].helpText);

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
    printf("\r\n");
}

void handleTask(const char *args)
{
    (void)args;

    /* Only core 0's tasks exist - the bus loop on core 1 is not a task and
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

    /* Skip leading blanks; ignore an empty line. */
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
        args = input + strlen(input);   /* empty argument tail, never NULL */
    }

    for (size_t i = 0; i < COMMAND_COUNT; i++)
    {
        if (strcasecmp(name, COMMANDS[i].name) == 0)
        {
            COMMANDS[i].handler(args);
            return;
        }
    }

    printf("unknown command '%s' - try 'help'\r\n", name);
}
