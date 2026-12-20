/**************************************************************************
** COMPANION LINK - character ports (CHAR_* messages, RP2350 side)       **
**                                                                        **
** Moves bytes between the ESP32-S3 (telnet / SSH / TCP clients) and the  **
** emulated ND character controllers on the RP2350: terminal lines, the   **
** line printer, tape reader/punch and any later serial controller. See   **
** docs/COMPANION-LINK.md section 6.3 (messages) and section 7 (routing). **
**                                                                        **
**   PORT  = one character endpoint of one emulated controller, numbered  **
**           1..N by the RP2350 at start-up. The ESP32 never sees         **
**           controller internals: it lists the ports (CHAR_LIST ->       **
**           CHAR_PORT ...), opens one by number (CHAR_OPEN) and then     **
**           moves CHAR_DATA. The port table maps the number to the       **
**           controller and its line (ndm_char_port_cfg).                 **
**   OWNER = who the port's bytes go to: nobody (free), the link (an ESP  **
**           session), the USB console, or not available. One owner at a **
**           time; the RP2350 decides.                                    **
**   CREDIT = flow control, per port, each way: a side may send only as   **
**           many CHAR_DATA bytes as the other has granted. A successful  **
**           open implies the ESP's grant of 256; the RP2350's first      **
**           grant (the room in the controller's receive ring, e.g. 32    **
**           bytes) follows in a CHAR_CREDIT right after the open's       **
**           reply; more comes in CHAR_CREDIT. So the ESP stops reading   **
**           a fast client's socket instead of the RP2350 dropping bytes, **
**           and the ND's output waits (its transmitter stays busy)       **
**           instead of being lost.                                       **
**                                                                        **
** MEMORY: the link keeps NO byte buffers of its own. Received bytes go   **
** straight into the controller's own receive ring (rx_put), and the      **
** credit the ESP gets is exactly the free room in that ring; output is   **
** pulled from the controller only as far as the ESP's credit reaches.    **
** Everything is static, sized at build time; nothing is allocated.       **
**                                                                        **
** Plain C11, no pico-sdk, no FreeRTOS: the host test                     **
** (test/host/test_link_char.c) plays the ESP32 against it, and the ESP32 **
** firmware can build the same message layouts from this header.          **
**                                                                        **
** Runs on ONE core (core 0, the link task). The device side is reached   **
** only through the ops callbacks, which must not block.                  **
**                                                                        **
** STATUS: host-tested only. Not connected to the SPI driver or to the    **
** terminal backend yet, not run on hardware.                             **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_LINK_CHAR_H
#define NDM_LINK_CHAR_H

#include <stdint.h>
#include <stdbool.h>

#include "ndm_link_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- message types: the CHAR group, 0x40-0x4F --------------------------- *
 * The numbers of the earlier TERM_* draft are kept; the group now covers
 * every character controller, addressed by port number.                    */
#define NDM_LINK_MSG_CHAR_OPEN    0x40u  /* ESP -> RP: u8 port, u8 flags          -> CHAR_RESULT */
#define NDM_LINK_MSG_CHAR_CLOSE   0x41u  /* both:      u8 port, u8 reason                         */
#define NDM_LINK_MSG_CHAR_DATA    0x42u  /* both:      u8 port, bytes                             */
#define NDM_LINK_MSG_CHAR_CREDIT  0x43u  /* both:      u8 port, u16 more bytes the sender takes   */
#define NDM_LINK_MSG_CHAR_LIST    0x44u  /* ESP -> RP: -    -> CHAR_PORT per port, CHAR_RESULT    */
#define NDM_LINK_MSG_CHAR_PORT    0x45u  /* RP -> ESP: u8 port, u8 class, u8 unit, u8 line,
                                                      u8 state, u8 caps, u16 IOX base, name        */
#define NDM_LINK_MSG_CHAR_BREAK   0x46u  /* ESP -> RP: u8 port (telnet BREAK)                     */
#define NDM_LINK_MSG_CHAR_RESULT  0x4Fu  /* RP -> ESP: u8 status, u8 port (OPEN) or count (LIST)  */

/* CHAR_OPEN flags */
#define NDM_CHAR_OPEN_TAKEOVER    0x01u  /* take the port from the USB console   */

/* CHAR_CLOSE reasons */
#define NDM_CHAR_CLOSE_CLIENT_GONE  0u   /* ESP: the network client went away    */
#define NDM_CHAR_CLOSE_CONSOLE      1u   /* RP: the USB console took the port    */
#define NDM_CHAR_CLOSE_REMOVED      2u   /* RP: the port is no longer available  */

/* Port classes (what kind of controller the port belongs to). */
#define NDM_CHAR_CLASS_TERMINAL     1u   /* async terminal line (IOX 300, 310, ...)   */
#define NDM_CHAR_CLASS_LINEPRINTER  2u   /* output only                               */
#define NDM_CHAR_CLASS_PAPERTAPE    3u   /* reader (input) and/or punch (output)       */
#define NDM_CHAR_CLASS_SERIAL       4u   /* any other async serial controller          */
#define NDM_CHAR_CLASS_LOKI_CONSOLE 5u   /* LOKI's own command shell (beside USB)      */

/* Port capabilities. */
#define NDM_CHAR_CAP_INPUT          0x01u /* bytes ESP -> ND (keyboard, tape reader)  */
#define NDM_CHAR_CAP_OUTPUT         0x02u /* bytes ND -> ESP (screen, printer, punch) */
#define NDM_CHAR_CAP_BREAK          0x04u /* the controller can take a BREAK          */

/* Port state = owner (CHAR_PORT state byte). */
#define NDM_CHAR_FREE               0u
#define NDM_CHAR_LINK               1u    /* an ESP session has it                     */
#define NDM_CHAR_CONSOLE            2u    /* LOKI's USB console has it ('connect')     */
#define NDM_CHAR_UNAVAILABLE        3u

/* Flow control. */
#define NDM_CHAR_ESP_WINDOW       256u    /* credit the ESP grants us at a successful open */
#define NDM_CHAR_MAX_PORTS         16u
#define NDM_CHAR_NAME_MAX          16u

/* ---- device side ---------------------------------------------------------- *
 * The controller backends implement these. `line` is the cfg's line field,
 * passed back so one ops table can serve several ports of one controller.     */
typedef struct ndm_char_ops
{
    /** Hand one received byte to the controller's receive ring.
     *  @return false when the ring is full (cannot happen while the ESP keeps
     *  to its credit; counted as rx_overrun if it does). */
    bool     (*rx_put)(void *ctx, uint8_t line, uint8_t byte);

    /** Bytes in the receive ring the controller has not taken yet. May only
     *  shrink between calls (the controller takes them on another core). */
    uint16_t (*rx_level)(void *ctx, uint8_t line);

    /** Take up to `max` bytes the ND has sent on this line.
     *  @return how many were copied to buf (0 = nothing waiting). */
    uint16_t (*tx_get)(void *ctx, uint8_t line, uint8_t *buf, uint16_t max);

    /** The owner changed: `to_link` true = bytes now go to/from the link;
     *  false = the link no longer has the port. */
    void     (*owner)(void *ctx, uint8_t line, bool to_link);

    /** A BREAK from the client (may be NULL if the port has no CAP_BREAK). */
    void     (*brk)(void *ctx, uint8_t line);
} ndm_char_ops;

typedef struct ndm_char_port_cfg
{
    uint8_t  cls;                       /* NDM_CHAR_CLASS_*                       */
    uint8_t  unit;                      /* controller unit (thumbwheel)           */
    uint8_t  line;                      /* line within the controller             */
    uint8_t  caps;                      /* NDM_CHAR_CAP_*                         */
    uint16_t rx_window;                 /* size of the controller's receive ring:
                                           the most credit the ESP ever holds     */
    uint16_t iox_base;                  /* shown to the user, e.g. 0300           */
    char     name[NDM_CHAR_NAME_MAX];   /* e.g. "TERM 1"; NUL-terminated here     */
    const ndm_char_ops *ops;
    void    *ctx;
} ndm_char_port_cfg;

typedef struct
{
    uint32_t rx_bytes;        /* CHAR_DATA bytes taken from the ESP          */
    uint32_t tx_bytes;        /* CHAR_DATA bytes sent to the ESP             */
    uint32_t rx_overrun;      /* bytes the ESP sent beyond its credit: dropped */
    uint32_t rx_not_open;     /* CHAR_DATA bytes for a port the link does not
                                 own (e.g. sent before a CLOSE arrived): dropped */
    uint32_t bad_msg;         /* CHAR messages too short, for no port, or of a
                                 type the ESP must not send                      */
    uint32_t res_lost;        /* replies dropped: reply queue full             */
} ndm_char_stats;

typedef struct
{
    ndm_char_port_cfg cfg;
    uint8_t  owner;                     /* NDM_CHAR_FREE ...                      */
    uint16_t tx_credit;                 /* bytes we may still send to the ESP     */
    uint16_t rx_granted;                /* bytes the ESP may still send us        */
    uint8_t  close_reason;              /* pending CHAR_CLOSE, 0xFF = none        */
} ndm_char_port;

typedef struct
{
    uint8_t type, tag, status, value;
} ndm_char_result;

#define NDM_CHAR_RESULTS 8u

typedef struct
{
    ndm_char_port   port[NDM_CHAR_MAX_PORTS];
    uint8_t         count;
    ndm_char_result res[NDM_CHAR_RESULTS];   /* replies waiting to go out       */
    uint8_t         res_head, res_count;
    bool            list_active;             /* a CHAR_LIST answer is going out */
    uint8_t         list_tag, list_next;
    uint8_t         rr;                      /* round robin for CHAR_DATA       */
    ndm_char_stats  stats;
} ndm_char_link;

/** Start with no ports. */
void ndm_char_init(ndm_char_link *l);

/** Add a port. @return its number 1..N, or 0 when the table is full. */
uint8_t ndm_char_add_port(ndm_char_link *l, const ndm_char_port_cfg *cfg);

/** Take one received message. @return true if it was a CHAR message (handled,
 *  or counted as bad); false = not this group, pass it on. */
bool ndm_char_handle(ndm_char_link *l, const ndm_link_msg *m);

/** Append outgoing CHAR messages to `p` while they fit: replies first, then
 *  closes, then credit for room the controllers made in their receive rings,
 *  then data (round robin over the ports). Call every link-task pass. */
void ndm_char_fill(ndm_char_link *l, ndm_link_payload *p);

/** The USB console wants port `port` ('connect'). A free port is given; a
 *  link-owned port only with `takeover` (the ESP session gets CHAR_CLOSE,
 *  reason CONSOLE). @return true if the console now owns it. */
bool ndm_char_console_take(ndm_char_link *l, uint8_t port, bool takeover);

/** The USB console lets go of `port`. */
void ndm_char_console_release(ndm_char_link *l, uint8_t port);

/** The ESP rebooted (new peer session): every link-owned port becomes free,
 *  queued replies are dropped, nothing is sent about it. */
void ndm_char_peer_reset(ndm_char_link *l);

/** Owner of `port` (NDM_CHAR_FREE ...), NDM_CHAR_UNAVAILABLE for no such port. */
uint8_t ndm_char_owner(const ndm_char_link *l, uint8_t port);

#ifdef __cplusplus
}
#endif

#endif /* NDM_LINK_CHAR_H */
