/**************************************************************************
** HDLC TCP ROUTE - the ESP32 end of one emulated HDLC line              **
**                                                                        **
** TCP side: RFC 1662 byte stuffing, as HDLCGW and nd100x put HDLC on a   **
** TCP connection (7E flags, 7D escape with XOR 20, 16-bit FCS), using    **
** libxmsg's byte_frame coder. Link side: HDLC_FRAME messages to the      **
** RP2350 (docs/COMPANION-LINK.md sections 6.4 and 8):                    **
**   - a frame on the link is address + control + information, no FCS;   **
**     the route checks the FCS of what comes from TCP and adds one to    **
**     what goes to TCP;                                                  **
**   - a frame longer than one message goes in pieces (flag bit 0 first,  **
**     bit 1 last); bit 2 aborts a frame half sent;                       **
**   - HDLC_CREDIT counts whole frames: no frame starts without credit.   **
**     This end grants as many as its TCP-bound queue has room for; when  **
**     the RP2350 grants none, frames from TCP wait in this end's queue,  **
**     and when that is full ndm_hr_tcp_in takes no more bytes, so TCP    **
**     holds the far end back;                                            **
**   - a frame whose FCS fails on TCP is dropped and counted;             **
**   - HDLC_LINK tells the RP2350 the TCP connection is up or down (what  **
**     the emulated controller shows the ND as carrier).                  **
**                                                                        **
** Plain C11, static buffers, no allocation. One task.                    **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_HDLC_ROUTE_H
#define NDM_HDLC_ROUTE_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "ndm_link_proto.h"
#include "libhdlc/byte_frame.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NDM_LINK_MSG_HDLC_FRAME   0x50u  /* both: u8 channel, u8 flags, bytes          */
#define NDM_LINK_MSG_HDLC_LINK    0x51u  /* ESP -> RP: u8 channel, u8 state, u8 route  */
#define NDM_LINK_MSG_HDLC_CREDIT  0x52u  /* both: u8 channel, u8 frames               */
#define NDM_LINK_MSG_HDLC_CONFIG  0x53u  /* RP -> ESP (not handled here)              */
#define NDM_LINK_MSG_HDLC_RESULT  0x5Fu

#define NDM_HDLC_F_FIRST   0x01u
#define NDM_HDLC_F_LAST    0x02u
#define NDM_HDLC_F_ABORT   0x04u
#define NDM_HDLC_F_FCS_BAD 0x08u

#define NDM_HDLC_ROUTE_OFF        0u
#define NDM_HDLC_ROUTE_TCP_SERVER 1u
#define NDM_HDLC_ROUTE_TCP_CLIENT 2u
#define NDM_HDLC_ROUTE_XMSG_NODE  3u

#define NDM_HR_FRAME_MAX   2048u   /* longest frame (address + control + information) */
#define NDM_HR_QUEUE       4u      /* frames held each way                            */
#define NDM_HR_PIECE       490u    /* most frame bytes in one HDLC_FRAME message      */

typedef struct
{
    uint32_t frames_from_tcp;     /* good frames decoded from TCP          */
    uint32_t frames_to_tcp;       /* frames encoded to TCP                 */
    uint32_t fcs_errors;          /* dropped: bad FCS on TCP               */
    uint32_t too_long;            /* dropped: longer than NDM_HR_FRAME_MAX */
    uint32_t link_aborts;         /* frames the RP2350 aborted             */
    uint32_t link_overrun;        /* frames from the RP2350 without credit */
    uint32_t bad_msg;
} ndm_hr_stats;

typedef struct
{
    uint16_t len;
    uint8_t  data[NDM_HR_FRAME_MAX];
} ndm_hr_frame;

typedef struct
{
    uint8_t channel;

    /* TCP -> link */
    byte_frame_rx dec;
    uint8_t       dec_buf[NDM_HR_FRAME_MAX + 2u];   /* + FCS */
    ndm_hr_frame  up[NDM_HR_QUEUE];
    uint8_t       up_head, up_count;
    uint16_t      up_sent;          /* bytes of the head frame already in pieces */
    uint8_t       credit_up;        /* frames the RP2350 will still take         */

    /* link -> TCP */
    ndm_hr_frame  down[NDM_HR_QUEUE];
    uint8_t       down_head, down_count;
    bool          assembling;       /* pieces of a frame are arriving into
                                       down[(head + count) % QUEUE]             */
    uint8_t       granted_down;     /* frames the RP2350 may still start         */
    byte_frame_tx enc;
    bool          enc_busy;         /* down[head] is being encoded            */

    /* link state to report */
    bool          state_dirty;
    uint8_t       state, route;

    ndm_hr_stats  stats;
} ndm_hdlc_route;

/** @param accm  which bytes below 0x20 this end escapes when sending:
 *  BYTE_FRAME_ACCM_NONE (nd100x, real ND machines) or
 *  BYTE_FRAME_ACCM_ALL_CONTROL (RFC 1662 default). Received bytes are
 *  decoded either way. Which one each peer (HDLCGW's TCP server, the
 *  RetroCore emulator) wants is NOT VERIFIED yet: a setting per route. */
void ndm_hr_init(ndm_hdlc_route *r, uint8_t channel, uint32_t accm);

/** Bytes read from the TCP connection. @return how many were taken; fewer
 *  than n when the queue to the RP2350 is full (read the rest later). */
size_t ndm_hr_tcp_in(ndm_hdlc_route *r, const uint8_t *in, size_t n);

/** Bytes to write to the TCP connection. @return how many were put in out. */
size_t ndm_hr_tcp_out(ndm_hdlc_route *r, uint8_t *out, size_t cap);

/** The TCP connection came up or went down (sent as HDLC_LINK). Going down
 *  drops a half-decoded frame. */
void ndm_hr_set_state(ndm_hdlc_route *r, bool up, uint8_t route);

/** An HDLC message for this channel. @return false when not ours (other
 *  type or other channel). */
bool ndm_hr_handle(ndm_hdlc_route *r, const ndm_link_msg *m);

/** Add link state, credit and frame pieces to a frame payload. */
void ndm_hr_fill(ndm_hdlc_route *r, ndm_link_payload *p);

/** The RP2350 restarted: its credit and a half-received frame are gone. */
void ndm_hr_peer_reset(ndm_hdlc_route *r);

#ifdef __cplusplus
}
#endif

#endif /* NDM_HDLC_ROUTE_H */
