/**************************************************************************
** SFTP SERVER - the files on LOKI's SD card, for an SFTP program         **
**                                                                        **
** Version 3 of the protocol (draft-ietf-secsh-filexfer-02), which every  **
** SFTP program speaks, over ndm_file_cli. What travels here is the plain **
** text inside the SSH connection: encryption, login and the socket are   **
** the caller's (esp32/loki-esp/sftp.cpp). Plain C11, tested on the PC    **
** (test_sftp.c).                                                         **
**                                                                        **
**   - One file or folder open at a time, as the link has it.             **
**   - A file is written from start to end; it replaces the old one only  **
**     when it is closed and all of it has come (ndm_file_fat.c).         **
**   - Reading may jump; each jump costs opening the file again.          **
**   - Rights and times that a program sets are accepted and not kept:    **
**     the card has no rights, and LOKI writes its own time. A refusal    **
**     would make WinSCP and `sftp -p` call every upload failed.          **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_SFTP_H
#define NDM_SFTP_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "ndm_file.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NDM_SFTP_IDLE_MS   1800000u     /* 30 min without a request                  */
#define NDM_SFTP_IN           1024u     /* the longest request, but for WRITE's data */
#define NDM_SFTP_OUT          4096u
#define NDM_SFTP_PACKET_MAX 270336u     /* 264 KB: 256 KB of data and its header     */
#define NDM_SFTP_READ_MAX   261120u     /* 255 KB: the most one READ is given        */

typedef struct
{
    ndm_file_cli *file;
    bool          connected, closing, greeted;
    uint32_t      seen;

    /* the request coming in */
    uint8_t       phase;
    uint8_t       in[NDM_SFTP_IN];
    uint16_t      in_len, in_want;
    uint32_t      left;                 /* of the packet, after what `in` holds      */
    bool          too_long;

    /* the answer going out: `out`, then data_left bytes straight from the file */
    uint8_t       out[NDM_SFTP_OUT];
    uint16_t      out_len, out_off;
    uint32_t      data_left;

    uint8_t       job;                  /* what the file client is doing for us      */
    uint8_t       kind;                 /* what is open                              */
    uint32_t      handle;               /* its number; never used twice              */
    uint32_t      size, time, pos;
    bool          bad;                  /* a file being written has a hole           */
    const char   *bad_why;
    bool          cut;                  /* nothing of the old file is to stay        */
    uint32_t      want;                 /* a READ that waits for the file to jump    */
    char          path[NDM_FILE_PATH_MAX + 1u];
    char          open_path[NDM_FILE_PATH_MAX + 1u];
} ndm_sftp;

void   ndm_sftp_init(ndm_sftp *f, ndm_file_cli *file);

/** The SFTP part of an SSH connection begins (its user may see the card).
 *  @return false: the one before is not cleared away yet. */
bool   ndm_sftp_connect(ndm_sftp *f, uint32_t now);
/** @return how much was taken; offer the rest again later. */
size_t ndm_sftp_input(ndm_sftp *f, const uint8_t *in, size_t n, uint32_t now);
size_t ndm_sftp_output(ndm_sftp *f, uint8_t *out, size_t cap, uint32_t now);
/** Close the connection: nothing said to it, or by it, makes sense any more. */
bool   ndm_sftp_closing(const ndm_sftp *f);
void   ndm_sftp_hangup(ndm_sftp *f);
/** Nobody connected, and the card's file is let go. */
bool   ndm_sftp_idle(const ndm_sftp *f);
/** Often: carries on with what is being done. */
void   ndm_sftp_poll(ndm_sftp *f, uint32_t now);

#ifdef __cplusplus
}
#endif

#endif /* NDM_SFTP_H */
