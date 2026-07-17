/**************************************************************************
** CONSOLE COMMAND TABLE                                                 **
**                                                                       **
** The Command/CommandHandler pattern is taken verbatim from the working **
** RC422Dev HDLC bridge (src/commands.h) - it is clean, extensible and   **
** already proven on hardware. Reused, not reinvented.                   **
**                                                                       **
** Commands are registered in ONE table (commands.c). Adding one means   **
** adding a row - no dispatch switch to keep in sync, and the help text  **
** cannot drift from the command list because it IS the command list.    **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#ifndef NDM_COMMANDS_H
#define NDM_COMMANDS_H

#ifdef __cplusplus
extern "C" {
#endif

/** Handler for one console command. `args` is everything after the name. */
typedef void (*CommandHandler)(const char *args);

/** One row of the command table. */
typedef struct Command
{
    const char    *name;      /**< what the user types                      */
    const char    *helpText;  /**< one line, shown by `help`                */
    CommandHandler handler;   /**< invoked with the argument tail           */
} Command;

/** Parse one input line and dispatch it. Unknown commands print a hint. */
void processCommand(char *input);

/* Handlers implemented across the app. `chip` lives in chipinfo.c. */
void handleHelp(const char *args);
void handleInfo(const char *args);
void handleTask(const char *args);
void handleReset(const char *args);

#ifdef __cplusplus
}
#endif

#endif /* NDM_COMMANDS_H */
