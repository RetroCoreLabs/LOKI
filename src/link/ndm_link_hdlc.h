/**************************************************************************
** COMPANION LINK - HDLC_* messages, the RP2350 end                       **
**                                                                        **
** Moves whole frames between the HDLC controllers' rings                 **
** (src/bus/nd_hdlc_backend.c) and the ESP32's TCP routes                 **
** (src/net/ndm_hdlc_route.c), docs/COMPANION-LINK.md sections 6.4 and 8:  **
**   - a frame goes in pieces of at most 490 bytes; no frame starts        **
**     without the other end's credit, credit counts whole frames;        **
**   - this end gives credit for the free places in the ring. The          **
**     controller empties it only while the ND has its receiver running,   **
**     so a stopped ND holds the TCP sender back and loses nothing;        **
**   - HDLC_LINK up or down is the controller's carrier. While down, what  **
**     the controller sent before it saw that is dropped, as on a line     **
**     with nobody at the other end;                                      **
**   - a frame longer than the controller takes is dropped and counted.    **
**                                                                        **
** Core 0, under the link's lock. Plain C11, static (host-tested,          **
** test/host/test_link_hdlc.c).                                           **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_LINK_HDLC_H
#define NDM_LINK_HDLC_H

#include <stdint.h>
#include <stdbool.h>

#include "ndm_link_proto.h"
#include "nd_hdlc_backend.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NDM_LINK_HDLC_PIECE 490u    /* most frame bytes in one HDLC_FRAME */

typedef struct
{
    uint32_t to_esp;            /* frames sent                                */
    uint32_t from_esp;          /* frames received and handed on              */
    uint32_t dropped_down;      /* from the controller while the line was down */
    uint32_t too_long;          /* from the ESP, longer than the controller takes */
    uint32_t aborted;           /* half a frame, called off by the ESP         */
    uint32_t overrun;           /* started without our credit                 */
    uint32_t bad_msg;
} ndm_link_hdlc_stats;

typedef struct
{
    bool     up;                /* HDLC_LINK's state                          */
    uint8_t  route;             /* 0 off, 1 TCP server, 2 TCP client           */
    uint8_t  credit;            /* frames the ESP still takes                 */
    uint16_t sent;              /* bytes of the oldest frame already sent      */
    bool     abort_due;         /* tell the ESP to forget half a frame         */
    uint8_t  granted;           /* frames the ESP may still start             */
    bool     assembling;        /* pieces are arriving                        */
    bool     fcs_bad;
    uint16_t got;
    ndm_link_hdlc_stats stats;
} ndm_link_hdlc_ch;

typedef struct
{
    ndm_link_hdlc_ch ch[NDM_HDLC_CHANNELS];
    uint8_t          next;      /* channel that goes first next time          */
    uint8_t          msg[2u + NDM_LINK_HDLC_PIECE];
} ndm_link_hdlc;

void ndm_link_hdlc_init(ndm_link_hdlc *l);

/** An HDLC_* message. @return false when it is of another kind. */
bool ndm_link_hdlc_handle(ndm_link_hdlc *l, const ndm_link_msg *m);

/** Add credit and frame pieces to a payload. */
void ndm_link_hdlc_fill(ndm_link_hdlc *l, ndm_link_payload *p);

/** The ESP restarted: every line down, all credit gone. */
void ndm_link_hdlc_peer_reset(ndm_link_hdlc *l);

#ifdef __cplusplus
}
#endif

#endif /* NDM_LINK_HDLC_H */
