/**************************************************************************
** COMPANION LINK - character ports, ESP32 side (the client)              **
**                                                                        **
** The other end of ndm_link_char (RP2350). Lists the ports, opens and    **
** closes them for network sessions, and moves the bytes with credit both **
** ways, as docs/COMPANION-LINK.md section 6.3 lays down:                 **
**   - after a successful open the RP2350 may send us 256 bytes (our      **
**     implied grant); we give credit back as the session hands bytes on  **
**     to its socket (ndm_cc_consumed);                                   **
**   - we may send nothing until the RP2350's first CHAR_CREDIT, and then **
**     only as much as it granted. Bytes the session writes wait in the   **
**     port's own ring (NDM_CC_TX_RING); when that is full ndm_cc_write    **
**     takes fewer, and the session stops reading its socket, so TCP      **
**     holds a fast typist back instead of a byte being dropped.          **
**                                                                        **
** Plain C11, no ESP-IDF, no allocation: the host test runs it against    **
** the real RP2350 side over the real frame layer. One task only.         **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_CHAR_CLIENT_H
#define NDM_CHAR_CLIENT_H

#include <stdint.h>
#include <stdbool.h>

#include "ndm_link_proto.h"
#include "ndm_link_char.h"   /* message types, classes, caps, states */

#ifdef __cplusplus
extern "C" {
#endif

#define NDM_CC_TX_RING        256u   /* bytes a session may have waiting, per port (power of two) */
#define NDM_CC_REQ_QUEUE      16u    /* OPEN/CLOSE/BREAK/LIST waiting to go out                  */
#define NDM_CC_MAX_PENDING    4u     /* requests awaiting a CHAR_RESULT (the RP2350 keeps 8)      */

/* Reasons passed to closed() besides the CHAR_CLOSE reasons of ndm_link_char.h. */
#define NDM_CC_CLOSED_PEER_RESET  0xFEu   /* the RP2350 restarted: every session ends */

typedef struct
{
    uint8_t  port;          /* 1..N */
    uint8_t  cls;           /* NDM_CHAR_CLASS_* */
    uint8_t  unit;
    uint8_t  line;
    uint8_t  state;         /* NDM_CHAR_FREE ... as the RP2350 saw it at the LIST */
    uint8_t  caps;          /* NDM_CHAR_CAP_* */
    uint16_t iox;
    char     name[NDM_CHAR_NAME_MAX + 1u];
} ndm_cc_port_info;

/** What the client tells the sessions. Any pointer may be NULL. */
typedef struct
{
    void (*port_info)(void *ctx, const ndm_cc_port_info *p);              /* one per CHAR_PORT */
    void (*list_done)(void *ctx, uint8_t status, uint8_t count);
    void (*open_result)(void *ctx, uint8_t port, uint8_t status);         /* 0 = open        */
    void (*data)(void *ctx, uint8_t port, const uint8_t *d, uint16_t n);  /* output of the ND */
    void (*closed)(void *ctx, uint8_t port, uint8_t reason);              /* the RP2350 ended it */
} ndm_cc_callbacks;

typedef struct
{
    uint32_t rx_bytes;       /* CHAR_DATA bytes from the RP2350, handed on          */
    uint32_t tx_bytes;       /* CHAR_DATA bytes sent                                 */
    uint32_t rx_overrun;     /* bytes beyond our grant: dropped                      */
    uint32_t rx_not_open;    /* bytes for a port we have not open: dropped           */
    uint32_t bad_msg;        /* malformed CHAR messages                              */
} ndm_cc_stats;

typedef struct
{
    bool     known;          /* in the last LIST */
    bool     open;           /* session open */
    bool     opening;        /* OPEN sent, no reply yet */
    ndm_cc_port_info info;
    uint16_t credit_tx;      /* bytes the RP2350 will still take from us */
    uint16_t granted_rx;     /* bytes the RP2350 may still send us */
    uint16_t owed;           /* bytes handed on, not yet granted back */
    uint8_t  ring[NDM_CC_TX_RING];
    uint16_t ring_head, ring_count;
} ndm_cc_port;

typedef struct
{
    uint8_t type, tag, port, arg;
} ndm_cc_req;

typedef struct
{
    ndm_cc_port            port[NDM_CHAR_MAX_PORTS + 1u];   /* index = port number, 0 unused */
    ndm_cc_req             req[NDM_CC_REQ_QUEUE];
    uint8_t                req_head, req_count;
    struct { uint8_t tag, type, port; bool used; } pending[NDM_CC_MAX_PENDING];
    uint8_t                next_tag;
    uint8_t                rr;
    const ndm_cc_callbacks *cb;
    void                  *ctx;
    ndm_cc_stats           stats;
} ndm_char_client;

void ndm_cc_init(ndm_char_client *c, const ndm_cc_callbacks *cb, void *ctx);

/** Ask for the port list (answers come as port_info ..., list_done).
 *  @return false when too many requests are waiting. */
bool ndm_cc_list(ndm_char_client *c);

/** Open a port for a session (flags: NDM_CHAR_OPEN_TAKEOVER). The answer
 *  comes as open_result. @return false when the port is busy here or too
 *  many requests are waiting. */
bool ndm_cc_open(ndm_char_client *c, uint8_t port, uint8_t flags);

/** The session ended (the network client went away). Bytes still waiting
 *  are dropped; the RP2350 frees the port. */
void ndm_cc_close(ndm_char_client *c, uint8_t port);

/** Telnet BREAK. */
void ndm_cc_break(ndm_char_client *c, uint8_t port);

/** Bytes typed by the user. @return how many were taken (the rest stays
 *  with the caller, who stops reading the socket until there is room). */
uint16_t ndm_cc_write(ndm_char_client *c, uint8_t port, const uint8_t *d, uint16_t n);

/** Room for ndm_cc_write on a port (0 when it is not open). */
uint16_t ndm_cc_write_room(const ndm_char_client *c, uint8_t port);

/** The session handed n bytes of ND output on to its socket: the RP2350
 *  may send that many more. */
void ndm_cc_consumed(ndm_char_client *c, uint8_t port, uint16_t n);

bool ndm_cc_is_open(const ndm_char_client *c, uint8_t port);
const ndm_cc_port_info *ndm_cc_info(const ndm_char_client *c, uint8_t port);  /* NULL if unknown */

/** One CHAR message from the RP2350 (types 0x40-0x4F). @return false when
 *  the type is not a CHAR message. */
bool ndm_cc_handle(ndm_char_client *c, const ndm_link_msg *m);

/** Add what is waiting to a frame payload: requests, credits, then data
 *  round robin over the ports. */
void ndm_cc_fill(ndm_char_client *c, ndm_link_payload *p);

/** The RP2350 restarted (new peer session): every session ends
 *  (closed(port, NDM_CC_CLOSED_PEER_RESET)), the port list is forgotten,
 *  waiting requests are dropped, and a port list asked for and not yet
 *  answered ends with list_done(NDM_CC_CLOSED_PEER_RESET, 0). */
void ndm_cc_peer_reset(ndm_char_client *c);

#ifdef __cplusplus
}
#endif

#endif /* NDM_CHAR_CLIENT_H */
