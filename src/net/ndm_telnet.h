/**************************************************************************
** TELNET - the protocol layer of the ESP32's terminal server            **
**                                                                        **
** Turns a telnet byte stream into plain terminal bytes and back:         **
**   - option negotiation (RFC 854/855): the server offers WILL ECHO,     **
**     WILL SUPPRESS-GO-AHEAD, WILL BINARY and asks DO BINARY, DO         **
**     SUPPRESS-GO-AHEAD; every other option is refused. A request is     **
**     answered only when it changes something, so two ends never loop    **
**     (RFC 854 "loop prevention");                                       **
**   - sub-negotiation (IAC SB ... IAC SE) is skipped;                    **
**   - IAC IAC is a data byte 0xFF; IAC BRK is a BREAK;                    **
**   - from the client, when it does not send BINARY: CR LF and CR NUL    **
**     are one CR (the ND's RETURN), as the network virtual terminal      **
**     (RFC 854) sends them;                                              **
**   - to the client: 0xFF goes out as IAC IAC; when we do not send       **
**     BINARY a CR not followed by LF is followed by NUL (RFC 854).       **
**                                                                        **
** Plain C11, no allocation, one session per ndm_telnet. Host-tested by   **
** test/host/test_telnet.c.                                               **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_TELNET_H
#define NDM_TELNET_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NDM_TN_IAC   255u
#define NDM_TN_DONT  254u
#define NDM_TN_DO    253u
#define NDM_TN_WONT  252u
#define NDM_TN_WILL  251u
#define NDM_TN_SB    250u
#define NDM_TN_BRK   243u
#define NDM_TN_SE    240u

#define NDM_TN_OPT_BINARY  0u
#define NDM_TN_OPT_ECHO    1u
#define NDM_TN_OPT_SGA     3u

/** What the input side hands on. */
typedef struct
{
    void (*data)(void *ctx, uint8_t b);                       /* a terminal byte   */
    void (*reply)(void *ctx, const uint8_t *d, size_t n);     /* send to the client */
    void (*brk)(void *ctx);                                   /* IAC BRK           */
} ndm_tn_callbacks;

typedef struct
{
    uint8_t state;           /* input parser state                         */
    uint8_t cmd;             /* WILL/WONT/DO/DONT being read               */
    bool    in_cr;           /* the last input data byte was CR            */
    bool    out_cr;          /* the last output byte was CR (NVT mode)     */
    /* per option we support: enabled, and "we asked, no answer yet" */
    bool    us[4], us_asked[4];       /* our side: WILL/WONT          */
    bool    him[4], him_asked[4];     /* the client's side: DO/DONT   */
    const ndm_tn_callbacks *cb;
    void   *ctx;
} ndm_telnet;

void ndm_tn_init(ndm_telnet *t, const ndm_tn_callbacks *cb, void *ctx);

/** The server's opening offer (to send right after accept).
 *  @return bytes written to out (at most 15). */
size_t ndm_tn_start(ndm_telnet *t, uint8_t *out, size_t cap);

/** Bytes from the client's socket. */
void ndm_tn_input(ndm_telnet *t, const uint8_t *in, size_t n);

/** Encode terminal bytes for the client's socket. Takes as many of `in` as
 *  fit (each may need two bytes of out). @return bytes written to out;
 *  *taken = bytes of in used. */
size_t ndm_tn_output(ndm_telnet *t, const uint8_t *in, size_t n,
                     uint8_t *out, size_t cap, size_t *taken);

/** Are the options on? (us = this server, him = the client) */
bool ndm_tn_us(const ndm_telnet *t, uint8_t opt);
bool ndm_tn_him(const ndm_telnet *t, uint8_t opt);

#ifdef __cplusplus
}
#endif

#endif /* NDM_TELNET_H */
