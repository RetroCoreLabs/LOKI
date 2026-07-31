/**************************************************************************
** CONSOLE COMMAND TABLE + MODES                                         **
**                                                                       **
** The command/command_handler pattern is taken verbatim from the working **
** RC422Dev HDLC bridge (src/commands.h) - clean, extensible, already    **
** proven on hardware. Reused, not reinvented.                           **
**                                                                       **
** MODES: the console dispatches against a CURRENT table, not a fixed    **
** one. `dos` swaps the table to the DOS command set and changes the     **
** prompt; `exit` swaps back. `help` walks whatever table is active, so  **
** it can never drift from what is actually available - and no command   **
** set is duplicated to add a mode.                                      **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#ifndef NDM_COMMANDS_H
#define NDM_COMMANDS_H

#include <stddef.h>
#include <stdbool.h>   /* console_in_mode() returns bool - keep header self-contained */

#ifdef __cplusplus
extern "C" {
#endif

/** Handler for one console command. `args` is everything after the name. */
typedef void (*command_handler)(const char *args);

/** One row of a command table. */
typedef struct command
{
    const char    *name;      /**< what the user types                      */
    const char    *helpText;  /**< one line shown by `help`; NULL = hidden alias */
    command_handler handler;   /**< invoked with the argument tail           */
    bool           advanced;  /**< diagnostic/dev command: hidden + refused    */
                              /**< unless `advanced on` (default false)        */
} command;

/** Parse one input line and dispatch against the ACTIVE table. */
void process_command(char *input);

/**
 * Switch the console to a different command table (enter a mode).
 * @param tbl    the mode's table (must outlive the mode - use a static)
 * @param count  rows in tbl
 * @param prompt prompt to show, e.g. "dos> "
 */
void console_enter_mode(const command *tbl, size_t count, const char *prompt);

/** Return to the root command table. */
void console_exit_mode(void);

/** The active prompt string. Never NULL. */
const char *console_prompt(void);

/** True when a mode (not the root table) is active. */
bool console_in_mode(void);

/* Root handlers. `chip` is in chipinfo.c, `dos` in dos.c. */
void handle_help(const char *args);
/** `advanced on|off` - toggle visibility+use of diagnostic/dev commands. Shared
 *  by the root and dos tables (the global flag lives in commands.c). */
void handle_advanced(const char *args);
void handle_info(const char *args);
void handle_task(const char *args);
void handle_reset(const char *args);

#ifdef __cplusplus
}
#endif

#endif /* NDM_COMMANDS_H */
