/**************************************************************************
** CONSOLE TASK (core 0, FreeRTOS)                                       **
**                                                                       **
** Line editor over USB CDC, feeding the command table in commands.c.    **
** Structure reused from RC422Dev/src/console.cpp.                       **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "FreeRTOS.h"
#include "task.h"

#include "console.h"
#include "commands.h"
#include "chipinfo.h"

#if NDM_ENABLE_BUSSIM
#include "nd_terminal_backend.h"   /* connect-mode: route keys to a terminal line */
#define TERM_DETACH_KEY 0x1C       /* Ctrl-\ (FS) - returns from a connected line  */
#endif

#define LINE_MAX 128

static void showPrompt(void)
{
    /* Mode-aware: "ndm> " at the root, "dos> " inside dos mode. The console
     * does not know what modes exist - it just asks for the active prompt. */
    printf("%s", console_prompt());
    fflush(stdout);
}

static void consoleTask(void *pvParameters)
{
    char line[LINE_MAX];
    size_t len = 0;

    (void)pvParameters;

    /* Give the host a moment to enumerate the CDC device, otherwise the
     * banner is transmitted into the void and the first thing the user sees
     * is a bare prompt. */
    vTaskDelay(pdMS_TO_TICKS(500));

    printf("\r\n\r\nNDModulE - ND Controller card Emulator\r\n");

    /* If the previous boot ended in a fault, the watchdog scratch register
     * captured why (main.c). Report it prominently - this is how a crash tells
     * us what it was (STACK OVERFLOW vs HARD FAULT vs MALLOC FAILED) instead of
     * us guessing. ndm_boot_panic_str() is defined in main.c. */
    {
        extern const char *ndm_boot_panic_str(void);
        extern void ndm_boot_fault_detail(uint32_t *pc, uint32_t *cfsr, uint32_t *bfar);
        const char *why = ndm_boot_panic_str();
        if (why != NULL)
        {
            uint32_t pc = 0, cfsr = 0, bfar = 0;
            ndm_boot_fault_detail(&pc, &cfsr, &bfar);
            printf("!!! previous boot crashed: %s (auto-recovered by watchdog) !!!\r\n",
                   why);
            if (pc != 0 || cfsr != 0)
                printf("    fault PC=0x%08lx  CFSR=0x%08lx  BFAR=0x%08lx\r\n",
                       (unsigned long)pc, (unsigned long)cfsr, (unsigned long)bfar);
        }
    }

    /* Print the chip banner unprompted at boot: the RP2350 stepping decides
     * whether the card's fail-safe pull-downs actually hold (RP2350-E9), so it
     * should never be something you have to remember to ask for. */
    chipinfo_print();

    printf("type 'help'\r\n");
    showPrompt();

    for (;;)
    {
        /* Non-blocking: this task must not hog core 0 waiting on a key. */
        int c = getchar_timeout_us(0);

#if NDM_ENABLE_BUSSIM
        /* CONNECT MODE: while the console is attached to a terminal line, the
         * line editor is bypassed entirely. Each key is delivered to that line's
         * receiver (the bus service task prints the line's transmit separately),
         * and Ctrl-\ detaches. Local echo is on so the operator sees their
         * typing - there is no ND CPU to echo it back yet. */
        {
            /* NB: name is 'cline', NOT 'line' - the outer command buffer is also
             * called line[]; a same-named int here would shadow it (a real
             * maintenance trap, and a -Wshadow warning). */
            int cline = nd_terminal_backend_connected();
            if (cline >= 0)
            {
                if (c == PICO_ERROR_TIMEOUT)
                {
                    /* Idle: shorter nap than the command loop - the connected
                     * line's transmit should feel responsive. */
                    vTaskDelay(pdMS_TO_TICKS(5));
                    continue;
                }
                if (c == TERM_DETACH_KEY)
                {
                    nd_terminal_backend_connect(-1);
                    printf("\r\n-- detached from terminal %d --\r\n", cline + 1);
                    len = 0;                 /* drop any half-typed command line */
                    showPrompt();
                    continue;
                }
                nd_terminal_backend_rx_push((uint8_t)cline, (uint8_t)c);
                putchar(c);                  /* local echo */
                fflush(stdout);
                continue;
            }
        }
#endif

        if (c == PICO_ERROR_TIMEOUT)
        {
            vTaskDelay(pdMS_TO_TICKS(10));
            continue;
        }

        if (c == '\r' || c == '\n')
        {
            printf("\r\n");
            line[len] = '\0';
            if (len > 0)
                process_command(line);
            len = 0;
            showPrompt();
            continue;
        }

        if (c == '\b' || c == 0x7F)     /* backspace / DEL */
        {
            if (len > 0)
            {
                len--;
                printf("\b \b");        /* erase the glyph on the terminal */
                fflush(stdout);
            }
            continue;
        }

        if (c >= 0x20 && c < 0x7F && len < (LINE_MAX - 1))
        {
            line[len++] = (char)c;
            putchar(c);                 /* local echo */
            fflush(stdout);
        }
        /* Anything else (control chars, escape sequences) is dropped. */
    }
}

void initialize_console_task(void)
{
    xTaskCreate(consoleTask,
                "console",
                CONSOLE_TASK_STACK / sizeof(StackType_t),
                NULL,
                CONSOLE_TASK_PRIORITY,
                NULL);
}
