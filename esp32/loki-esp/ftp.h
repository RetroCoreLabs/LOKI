/**************************************************************************
** LOKI ESP32 - the FTP server's sockets                                  **
**                                                                        **
** What is said is in LOKI src/net/ndm_ftp.c (tested on the PC); this     **
** only moves the bytes. Never waits for a slow PC: the link to LOKI runs **
** in the same loop.                                                      **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef LOKI_FTP_H
#define LOKI_FTP_H

#include <stdint.h>

#include "ndm_esp_link.h"

/** Listen, and reach the SD card through `link`. */
void ftp_begin(ndm_esp_link *link);
void ftp_poll(uint32_t now_ms);

/** The one file client of the link, for SFTP or a download (fetch.h). @return NULL
 *  while somebody uses FTP; until it is given back FTP lets nobody in. */
ndm_file_cli *ftp_file_take(void);
void ftp_file_give_back(void);

/** For STATUS: who is connected, or "nobody". */
const char *ftp_status(void);

#endif /* LOKI_FTP_H */
