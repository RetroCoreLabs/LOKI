/**************************************************************************
** COMPANION LINK - the ESP32-S3's settings, from LOKI's console          **
**                                                                        **
** CFG_* messages (docs/COMPANION-LINK.md section 6.10), both ends:       **
**                                                                        **
**   RP2350 (ndm_espcfg_cli)               ESP32 (ndm_espcfg_srv)               **
**   CFG_RUN words of a command  ->     runs it                           **
**                               <-     CFG_TEXT, the answer in pieces    **
**                               <-     CFG_RESULT                        **
**                                                                        **
** The words are the ones the ESP32's own USB console takes, and the same **
** code there runs both, so nothing can be set on one console only. The   **
** words are sent apart (each ends with a zero byte): a password may hold **
** spaces and quotes. Neither end keeps a copy of them.                   **
**                                                                        **
** One command at a time; the TAG ties the answer to it.                  **
** Plain C11, no SDK, no ESP-IDF; tested on the PC (test_espcfg.c).      **
** Not locked: each end is used by one task, or under its owner's lock.   **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_ESPCFG_H
#define NDM_ESPCFG_H

#include <stdint.h>
#include <stdbool.h>

#include "ndm_link_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NDM_ESPCFG_WORDS_MAX    6u
#define NDM_ESPCFG_RUN_MAX    240u   /* all words with their zero bytes           */
#define NDM_ESPCFG_TEXT_MAX  1800u   /* an answer: 16 users, or the whole status  */

/* CFG_RESULT, and why a command ended. */
typedef enum
{
    NDM_ESPCFG_OK = 0,
    NDM_ESPCFG_REFUSED,        /* not done; the text says why                    */
    NDM_ESPCFG_BAD_DATA,       /* the message made no sense                      */
    NDM_ESPCFG_BUSY,           /* the one before is not finished                 */
    NDM_ESPCFG_LINK_LOST,      /* the ESP restarted before it answered           */
    NDM_ESPCFG_CANCELLED       /* ended here                                     */
} ndm_espcfg_status;

/* ---- RP2350 end ----------------------------------------------------------- */
typedef enum { NDM_ESPCFG_CLI_IDLE = 0, NDM_ESPCFG_CLI_RUNNING, NDM_ESPCFG_CLI_ENDED } ndm_espcfg_cli_state;

typedef struct
{
    ndm_espcfg_cli_state state;
    uint8_t           status;   /* ndm_espcfg_status, valid when ENDED           */
    uint8_t           tag;
    bool              due;      /* still to be sent                           */
    uint8_t           req[NDM_ESPCFG_RUN_MAX];
    uint16_t          req_len;
    char              text[NDM_ESPCFG_TEXT_MAX + 1u];
    uint16_t          text_len;
} ndm_espcfg_cli;

void ndm_espcfg_cli_init(ndm_espcfg_cli *c);

/** Start a command. @return false if one runs, or the words do not fit. */
bool ndm_espcfg_cli_run(ndm_espcfg_cli *c, unsigned n, const char *const *words);

/** Stop waiting; a late answer is ignored. */
void ndm_espcfg_cli_cancel(ndm_espcfg_cli *c);

void ndm_espcfg_cli_fill(ndm_espcfg_cli *c, ndm_link_payload *p);
bool ndm_espcfg_cli_handle(ndm_espcfg_cli *c, const ndm_link_msg *m);
void ndm_espcfg_cli_peer_reset(ndm_espcfg_cli *c);

/* ---- ESP32 end ------------------------------------------------------------ */

/** Runs one command and writes its answer to `out` (`cap` bytes with the
 *  ending zero). The words may be changed. @return done, or refused. */
typedef bool (*ndm_espcfg_run_fn)(void *ctx, unsigned n, char **words, char *out, unsigned cap);

typedef struct
{
    ndm_espcfg_run_fn run;
    void          *ctx;
    bool           waiting;     /* a command to run                           */
    uint8_t        tag;
    char           req[NDM_ESPCFG_RUN_MAX];
    uint16_t       req_len;
    bool           answering;   /* the text, then the result, still to go     */
    uint8_t        status;
    char           text[NDM_ESPCFG_TEXT_MAX + 1u];
    uint16_t       text_len, text_sent;
    bool           refuse_due;  /* a message that came while busy, or bad     */
    uint8_t        refuse_tag, refuse_status;
} ndm_espcfg_srv;

void ndm_espcfg_srv_init(ndm_espcfg_srv *s, ndm_espcfg_run_fn run, void *ctx);

/** Run what has arrived. From the sketch's loop: a new password takes a
 *  good part of a second. */
void ndm_espcfg_srv_poll(ndm_espcfg_srv *s);

/** Nothing left to run or to say. */
bool ndm_espcfg_srv_idle(const ndm_espcfg_srv *s);

void ndm_espcfg_srv_fill(ndm_espcfg_srv *s, ndm_link_payload *p);
bool ndm_espcfg_srv_handle(ndm_espcfg_srv *s, const ndm_link_msg *m);
void ndm_espcfg_srv_peer_reset(ndm_espcfg_srv *s);

#ifdef __cplusplus
}
#endif

#endif /* NDM_ESPCFG_H */
