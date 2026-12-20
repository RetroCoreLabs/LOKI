/**************************************************************************
** TERMINAL SERVER - telnet sessions onto LOKI's character ports          **
**                                                                        **
** The ESP32 part that sits between network clients and the RP2350's      **
** character ports (docs/COMPANION-LINK.md section 7). Plain C11, no      **
** sockets: the caller hands in what a socket read gave and takes out     **
** what to write, so the whole dialogue is tested on the PC.              **
**                                                                        **
** One session per network client:                                        **
**   LOGIN     name and password (libxmsg auth_login: PBKDF2 users, a few **
**             tries with a wait between, a forced first password change) **
**   MENU      TERMINALS            list the ports and who has them       **
**             CONNECT <n>, or <n>  open port n (a terminal line)         **
**             CONSOLE              LOKI's own command shell (admin only) **
**             HELP, BYE                                                  **
**   CONNECTED raw bytes both ways; Ctrl-] (1D) closes the port and goes  **
**             back to the menu. Telnet BREAK goes to the port.           **
**                                                                        **
** Flow control, both ways, without a byte lost:                          **
**   - socket -> port: ndm_ts_input takes no more bytes than the port's   **
**     send ring has room for; the caller stops reading the socket, and   **
**     TCP holds the client back;                                         **
**   - port -> socket: every byte from the ND is telnet-encoded into the  **
**     session's wire ring at once (at most 2 bytes each). The RP2350 is  **
**     given credit only for what the ring can still hold, so a slow      **
**     client makes the ND side wait, never drops output.                 **
**                                                                        **
** Single task: the caller serialises every call, including the link's  **
** ndm_cc_handle / ndm_cc_fill on the embedded client.                    **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_TERM_SERVER_H
#define NDM_TERM_SERVER_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "ndm_char_client.h"
#include "ndm_telnet.h"
#include "libxmsg/auth/auth_login.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NDM_TS_SESSIONS     8u      /* network clients at once                     */
#define NDM_TS_WIRE         1024u   /* bytes waiting for one socket (power of two) */
#define NDM_TS_TEXT_RESERVE 256u    /* ring room kept for menu text, not credited  */
#define NDM_TS_LINE         64u     /* longest typed line at the login and menu    */
#define NDM_TS_ESCAPE       0x1Du   /* Ctrl-]: back to the menu                    */
#define NDM_TS_LOGIN_TRIES  3u
#define NDM_TS_LOGIN_DELAY  1000u   /* ms after a failed try                       */

typedef enum
{
    NDM_TS_FREE = 0,
    NDM_TS_LOGIN,
    NDM_TS_MENU,
    NDM_TS_OPENING,      /* CHAR_OPEN sent, waiting for the answer */
    NDM_TS_CONNECTED,
    NDM_TS_CLOSING       /* say goodbye, then the caller closes the socket */
} ndm_ts_state;

typedef struct
{
    ndm_ts_state state;
    ndm_telnet   tn;
    AuthLogin    login;
    AuthLevel    level;
    char         user[AUTH_NAME_MAX + 1u];

    char         line[NDM_TS_LINE + 1u];
    uint8_t      line_len;
    bool         line_cr;          /* last byte ended a line with CR (eat a LF) */
    bool         list_wanted;      /* print the port list at the next list_done */

    uint8_t      port;             /* open or opening port, 0 = none */
    uint16_t     grant;            /* bytes the RP2350 may still send us */

    uint8_t      wire[NDM_TS_WIRE];
    uint16_t     w_head, w_len;
    uint32_t     dropped_text;     /* menu text that did not fit (should stay 0) */
} ndm_ts_session;

typedef struct
{
    ndm_char_client       cc;      /* the link client; the caller feeds it */
    ndm_ts_session        s[NDM_TS_SESSIONS];
    const AuthUserStore  *store;
    const AuthRandom     *rng;
    uint32_t              now;     /* ms, from the last call that gave a time */
    bool                  list_busy;
} ndm_term_server;

void ndm_ts_init(ndm_term_server *t, const AuthUserStore *store, const AuthRandom *rng);

/** A client connected. @return its session number, or -1 when all are in
 *  use (the caller then refuses the socket). The opening telnet offer and
 *  the login prompt are waiting in the output. */
int ndm_ts_accept(ndm_term_server *t, uint32_t now_ms);

/** Bytes read from the socket. @return how many were taken; fewer than n
 *  while the port cannot take more (read them again later). */
size_t ndm_ts_input(ndm_term_server *t, int sid, const uint8_t *in, size_t n, uint32_t now_ms);

/** Bytes to write to the socket. Gives the RP2350 more credit as the ring
 *  drains. @return how many were put in out. */
size_t ndm_ts_output(ndm_term_server *t, int sid, uint8_t *out, size_t cap);

/** The caller should close the socket once ndm_ts_output gives nothing. */
bool ndm_ts_closing(const ndm_term_server *t, int sid);

/** The socket went away: the port (if any) is closed, the session freed. */
void ndm_ts_hangup(ndm_term_server *t, int sid);

/** Call now and then (login waits). */
void ndm_ts_tick(ndm_term_server *t, uint32_t now_ms);

ndm_ts_state ndm_ts_session_state(const ndm_term_server *t, int sid);

#ifdef __cplusplus
}
#endif

#endif /* NDM_TERM_SERVER_H */
