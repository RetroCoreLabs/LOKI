/**************************************************************************
** LOKI ESP32 - SFTP: the SD card's files over SSH, port 22               **
**                                                                        **
** What is said is in LOKI src/net/ndm_sftp.c (tested on the PC); the     **
** encryption is libssh (lib/LibSSH-ESP32). libssh waits, so it has a     **
** task of its own, which lives as long as a connection. That task only   **
** moves bytes to and from two buffers; users, the SD card and the link   **
** stay with the loop.                                                    **
**                                                                        **
** Admin users only, by password, one at a time and never beside FTP: the **
** link has one file open at a time. The key that LOKI is known by is     **
** made on the first start and kept.                                      **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef LOKI_SFTP_H
#define LOKI_SFTP_H

#include <stdint.h>

/** Listen. Call after the Wi-Fi was started (the key needs its noise) and
 *  after ftp_begin(). */
void sftp_begin(void);
void sftp_poll(uint32_t now_ms);

/** For STATUS: who is connected, and LOKI's key as SSH programs show it. */
void sftp_status(char *buf, unsigned cap);

/** Bytes of its stack that the last connection never used; 0 before the first. */
unsigned sftp_stack_spare(void);

#endif /* LOKI_SFTP_H */
