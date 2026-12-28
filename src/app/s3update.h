/**************************************************************************
** `link`, `link reset`, `link update` - the ESP32-S3 from LOKI's console **
**                                                                        **
** `link update` sends the S3 the firmware packed into this program       **
** (CMake NDM_ESP_IMAGE); `link update sd [file]` sends a file from the   **
** SD card. The S3 must already run a LOKI program: an empty or foreign   **
** one is loaded over the S3's own USB (esp32/loki-esp/build.ps1).        **
**                                                                        **
** Console task, core 0.                                                  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef S3UPDATE_H
#define S3UPDATE_H

void s3_link_command(const char *args);

#endif /* S3UPDATE_H */
