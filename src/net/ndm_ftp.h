/**************************************************************************
** FTP SERVER - the files on LOKI's SD card, for an FTP program           **
**                                                                        **
** RFC 959 with the usual additions (EPSV, SIZE, MDTM, REST for           **
** downloads), over ndm_file_cli. Plain C11, no sockets: the caller hands **
** in what a socket read gave and takes out what to write, so the whole   **
** dialogue is tested on the PC (test_ftp.c).                             **
**                                                                        **
**   - One user at a time; one transfer at a time, as FTP has it.         **
**   - Users are telnet's, admin only: the card holds everything LOKI     **
**     emulates, as LOKI's own console does, which telnet also keeps for  **
**     admins. A user who must change the password does that by telnet.   **
**   - Passive only (the PC connects to LOKI, also for the data).         **
**   - Files go as they are, whatever TYPE says: nothing here is text     **
**     that could survive a changed byte.                                 **
**   - An upload replaces the old file only when all of it has come       **
**     (the RP2350 side does that, ndm_file_fat.c).                       **
**   - FTP sends the password readable over the network.                  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_FTP_H
#define NDM_FTP_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "ndm_file.h"
#include "libxmsg/auth/auth_user.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NDM_FTP_PORT          21u
#define NDM_FTP_DATA_PORT   2121u
#define NDM_FTP_LINE         300u
#define NDM_FTP_OUT         1024u
#define NDM_FTP_LOGIN_TRIES    3u
#define NDM_FTP_LOGIN_DELAY 1000u       /* ms before the answer to a wrong password  */
#define NDM_FTP_IDLE_MS  1800000u       /* 30 min without a command                  */
#define NDM_FTP_CONNECT_MS 30000u       /* for the PC to make the data connection    */
#define NDM_FTP_STALL_MS  120000u       /* a transfer in which nothing moves         */

typedef struct
{
    const AuthUserStore *store;
    ndm_file_cli        *file;
    uint8_t              ip[4];         /* ours, for the answer to PASV              */

    bool                 connected, closing;
    uint8_t              tries;
    bool                 logged_in;
    char                 user[AUTH_NAME_MAX + 1u];
    uint32_t             seen, hold_from;
    bool                 hold;          /* the answer waits (wrong password)         */

    char                 line[NDM_FTP_LINE + 1u];
    uint16_t             line_len;
    bool                 line_long, line_ready, skip_next;
    char                 out[NDM_FTP_OUT];
    uint16_t             out_len;

    char                 cwd[NDM_FILE_PATH_MAX + 1u];
    char                 path[NDM_FILE_PATH_MAX + 1u];
    char                 from[NDM_FILE_PATH_MAX + 1u];   /* RNFR; "" = none          */
    uint32_t             rest;

    uint8_t              job;           /* what the file client is doing for us      */
    bool                 passive, data_open, data_failed, data_end, data_finish;
    bool                 told, aborted, timed_out;
    uint32_t             moved_at;
    char                 text[340];     /* one line of a LIST: 48 + a 255 letter name */
    uint16_t             text_len, text_off;
} ndm_ftp;

void ndm_ftp_init(ndm_ftp *f, const AuthUserStore *store, ndm_file_cli *file);

/* ---- the control connection ---- */
/** @return false: somebody is connected already. */
bool   ndm_ftp_connect(ndm_ftp *f, const uint8_t ip[4], uint32_t now);
/** @return how much was taken; offer the rest again later. */
size_t ndm_ftp_input(ndm_ftp *f, const uint8_t *in, size_t n, uint32_t now);
size_t ndm_ftp_output(ndm_ftp *f, uint8_t *out, size_t cap, uint32_t now);
/** Close the connection once ndm_ftp_output gives nothing. */
bool   ndm_ftp_closing(const ndm_ftp *f);
void   ndm_ftp_hangup(ndm_ftp *f);
/** Often: carries on with what is being done. */
void   ndm_ftp_poll(ndm_ftp *f, uint32_t now);

/* ---- the data connection (NDM_FTP_DATA_PORT) ---- */
/** Take one that comes in now? Otherwise refuse it. */
bool   ndm_ftp_data_wanted(const ndm_ftp *f);
void   ndm_ftp_data_opened(ndm_ftp *f, uint32_t now);
/** The other end closed it; ok = false: it broke. All that was read from it
 *  must have been handed in before. */
void   ndm_ftp_data_closed(ndm_ftp *f, bool ok);
size_t ndm_ftp_data_in(ndm_ftp *f, const uint8_t *in, size_t n, uint32_t now);
size_t ndm_ftp_data_out(ndm_ftp *f, uint8_t *out, size_t cap, uint32_t now);
/** True once: close the data connection after what ndm_ftp_data_out gave. */
bool   ndm_ftp_data_finish(ndm_ftp *f);

#ifdef __cplusplus
}
#endif

#endif /* NDM_FTP_H */
