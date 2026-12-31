/**************************************************************************
** `update` - new firmware for LOKI and its ESP32-S3, from GitHub         **
**                                                                        **
**   update              what runs, and what is on the SD card            **
**   update check        ask GitHub which release is the newest           **
**   update install      ... fetch it and install it                      **
**   update sd           install what is in /update on the SD card        **
**                                                                        **
** LOKI never asks GitHub by itself. The S3 fetches (fetch.h in its       **
** sketch); every file is checked against the release's list              **
** (ndm_fw_list.h) before anything is written. The S3 is updated first:   **
** the last step restarts LOKI. Console task, core 0.                     **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef UPDATE_CMD_H
#define UPDATE_CMD_H

void handle_update(const char *args);

#endif /* UPDATE_CMD_H */
