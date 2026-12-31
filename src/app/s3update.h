/**************************************************************************
** `link`, `link reset`, `link update` - the ESP32-S3 from LOKI's console **
**                                                                        **
** `link update` sends the S3 the firmware packed into this program       **
** (CMake NDM_ESP_IMAGE); `link update sd [file]` sends a file from the   **
** SD card. The S3 must already run a LOKI program: an empty or foreign   **
** one is loaded over the S3's own USB (esp32/loki-esp/build.ps1).        **
**                                                                        **
** `update` (update_cmd.h) uses the same way for a release's S3 program.  **
**                                                                        **
** Console task, core 0.                                                  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef S3UPDATE_H
#define S3UPDATE_H

#include <stdbool.h>

void s3_link_command(const char *args);

/** Send the S3 the program in a file on the SD card and wait until it runs it.
 *  Prints what happens. @return true if the S3 runs that program now. */
bool s3_update_file(const char *path);

/** Does the S3 say it runs this build (8 hex digits)? */
bool s3_runs(const char *id);

#endif /* S3UPDATE_H */
