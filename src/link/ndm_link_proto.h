/**************************************************************************
** COMPANION LINK - portable protocol core (frames, messages, delivery)  **
**                                                                        **
** The RP2350 <-> ESP32-S3 link of docs/COMPANION-LINK.md, without any    **
** hardware: plain C11, no pico-sdk, no FreeRTOS, no ESP-IDF. The RP2350  **
** SPI0 master (ndm_link_spi.c) and the future ESP32 slave both drive     **
** this same code; the host test (test/host/test_link_proto.c) runs two   **
** of these end points against each other with corrupted frames.          **
**                                                                        **
**   frame   = 512 bytes, header + 496-byte payload + CRC-32              **
**   payload = messages back to back: TYPE, TAG, LEN(16), data            **
**   delivery: go-back-N, window 2, cumulative ACK, per-boot SESSION id   **
**                                                                        **
** One exchange = one frame each way at the same time (full duplex):      **
**   ndm_link_arq_prepare() builds the frame to clock out,                **
**   ndm_link_arq_receive() takes the frame that was clocked in.          **
**                                                                        **
** STATUS: DRAFT, host-tested only. Not run on hardware.                  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_LINK_PROTO_H
#define NDM_LINK_PROTO_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- frame layout (docs/COMPANION-LINK.md sec 4) ------------------------ */
#define NDM_LINK_FRAME_SIZE      512u   /* both ends must agree; multiple of 4 */
#define NDM_LINK_HDR_SIZE         12u
#define NDM_LINK_CRC_SIZE          4u
#define NDM_LINK_MAX_PAYLOAD     (NDM_LINK_FRAME_SIZE - NDM_LINK_HDR_SIZE - NDM_LINK_CRC_SIZE) /* 496 */

#define NDM_LINK_SYNC0          0x4Cu   /* 'L'                                */
#define NDM_LINK_SYNC1          0x4Bu   /* 'K'                                */
#define NDM_LINK_VERSION        0x10u   /* protocol 1.0: major high nibble    */
#define NDM_LINK_VERSION_MAJOR(v) ((uint8_t)((v) >> 4))

#define NDM_LINK_OFF_SYNC0         0u
#define NDM_LINK_OFF_SYNC1         1u
#define NDM_LINK_OFF_VERSION       2u
#define NDM_LINK_OFF_FLAGS         3u
#define NDM_LINK_OFF_SESSION       4u
#define NDM_LINK_OFF_ACK_SESSION   5u
#define NDM_LINK_OFF_SEQ           6u
#define NDM_LINK_OFF_ACK           7u
#define NDM_LINK_OFF_LEN           8u   /* u16 little-endian                  */
#define NDM_LINK_OFF_PAYLOAD      12u
#define NDM_LINK_OFF_CRC         (NDM_LINK_FRAME_SIZE - NDM_LINK_CRC_SIZE) /* u32 LE over all bytes before it */

/* ---- messages (docs/COMPANION-LINK.md sec 5) ---------------------------- */
#define NDM_LINK_MSG_HDR_SIZE      4u
#define NDM_LINK_MSG_MAX_DATA    (NDM_LINK_MAX_PAYLOAD - NDM_LINK_MSG_HDR_SIZE) /* 492 */

typedef enum
{
    NDM_LINK_MSG_HELLO            = 0x01,
    NDM_LINK_MSG_PING             = 0x02,
    NDM_LINK_MSG_PONG             = 0x03,
    NDM_LINK_MSG_ERROR            = 0x04,
    NDM_LINK_MSG_BUS_MASTER_CLEAR = 0x10,
    NDM_LINK_MSG_CLOCK_SET        = 0x20,
    NDM_LINK_MSG_MEDIA_LIST       = 0x30,
    NDM_LINK_MSG_MEDIA_ENTRY      = 0x31,
    NDM_LINK_MSG_MEDIA_STATUS     = 0x32,
    NDM_LINK_MSG_MEDIA_UNIT       = 0x33,
    NDM_LINK_MSG_MEDIA_ATTACH     = 0x34,
    NDM_LINK_MSG_MEDIA_EJECT      = 0x35,
    NDM_LINK_MSG_MEDIA_RESULT     = 0x3F,
    /* 0x40-0x4F: the CHAR_* group in ndm_link_char.h uses these numbers for
     * every character port. TERM_LINE (0x45) now has the CHAR_PORT layout
     * (docs/COMPANION-LINK.md 6.3); the TERM_ names are the earlier draft. */
    NDM_LINK_MSG_TERM_OPEN        = 0x40,
    NDM_LINK_MSG_TERM_CLOSE       = 0x41,
    NDM_LINK_MSG_TERM_DATA        = 0x42,
    NDM_LINK_MSG_TERM_CREDIT      = 0x43,
    NDM_LINK_MSG_TERM_LIST        = 0x44,
    NDM_LINK_MSG_TERM_LINE        = 0x45,
    NDM_LINK_MSG_TERM_BREAK       = 0x46,
    NDM_LINK_MSG_TERM_RESULT      = 0x4F,
    NDM_LINK_MSG_HDLC_FRAME       = 0x50,
    NDM_LINK_MSG_HDLC_LINK        = 0x51,
    NDM_LINK_MSG_HDLC_CREDIT      = 0x52,
    NDM_LINK_MSG_HDLC_CONFIG      = 0x53, /* not used: routes are set with CFG_RUN    */
    NDM_LINK_MSG_HDLC_RESULT      = 0x5F,
    /* 0x70-0x7F: files on LOKI's SD card (ndm_file.h) */
    NDM_LINK_MSG_FILE_OPEN        = 0x70,
    NDM_LINK_MSG_FILE_OPENED      = 0x71,
    NDM_LINK_MSG_FILE_DATA        = 0x72,
    NDM_LINK_MSG_FILE_ROOM        = 0x73,
    NDM_LINK_MSG_FILE_CLOSE       = 0x74,
    NDM_LINK_MSG_FILE_STAT        = 0x75,
    NDM_LINK_MSG_FILE_DELETE      = 0x76,
    NDM_LINK_MSG_FILE_RENAME      = 0x77,
    NDM_LINK_MSG_FILE_MKDIR       = 0x78,
    NDM_LINK_MSG_FILE_RESULT      = 0x7F,
    /* 0x90-0x9F: new firmware for the ESP32 (ndm_fw_update.h) */
    NDM_LINK_MSG_FW_BEGIN         = 0x90,
    NDM_LINK_MSG_FW_READ          = 0x91,
    NDM_LINK_MSG_FW_DATA          = 0x92,
    NDM_LINK_MSG_FW_ABORT         = 0x93,
    NDM_LINK_MSG_FW_RESULT        = 0x9F,
    /* 0xA0-0xAF: the ESP32's Wi-Fi, set from LOKI's console (ndm_net_ctl.h) */
    NDM_LINK_MSG_NET_GET          = 0xA0,
    NDM_LINK_MSG_NET_STATE        = 0xA1,
    NDM_LINK_MSG_NET_SCAN         = 0xA2,
    NDM_LINK_MSG_NET_FOUND        = 0xA3,
    NDM_LINK_MSG_NET_JOIN         = 0xA4,
    NDM_LINK_MSG_NET_FORGET       = 0xA5,
    NDM_LINK_MSG_NET_PING         = 0xA6,
    NDM_LINK_MSG_NET_PONG         = 0xA7,
    NDM_LINK_MSG_NET_FETCH        = 0xA8,
    NDM_LINK_MSG_NET_PROGRESS     = 0xA9,
    NDM_LINK_MSG_NET_STOP         = 0xAA,
    NDM_LINK_MSG_NET_RESULT       = 0xAF,
    /* 0xB0-0xBF: the ESP32's other settings, from LOKI's console (ndm_espcfg.h) */
    NDM_LINK_MSG_CFG_RUN          = 0xB0,
    NDM_LINK_MSG_CFG_TEXT         = 0xB1,
    NDM_LINK_MSG_CFG_RESULT       = 0xBF
} ndm_link_msg_type;

/* HDLC_FRAME flags (docs/COMPANION-LINK.md sec 8). */
#define NDM_LINK_HDLC_FIRST        0x01u  /* first piece of a frame                 */
#define NDM_LINK_HDLC_LAST         0x02u  /* last piece: the frame is complete      */
#define NDM_LINK_HDLC_ABORT        0x04u  /* drop the frame collected so far        */
#define NDM_LINK_HDLC_BAD_FCS      0x08u  /* (ESP -> RP) FCS failed on the TCP line */

typedef enum
{
    NDM_LINK_ERR_UNKNOWN_TYPE = 1,
    NDM_LINK_ERR_BAD_DATA     = 2,
    NDM_LINK_ERR_BUSY         = 3,
    NDM_LINK_ERR_FAILED       = 4,
    NDM_LINK_ERR_IN_USE       = 5,   /* line taken, or image attached and active */
    NDM_LINK_ERR_NOT_FOUND    = 6,
    NDM_LINK_ERR_READ_ONLY    = 7,
    NDM_LINK_ERR_FULL         = 8,   /* no room left on the card */
    NDM_LINK_ERR_EXISTS       = 9,
    NDM_LINK_ERR_NO_CARD      = 10
} ndm_link_err_code;

#define NDM_LINK_ROLE_RP2350       1u
#define NDM_LINK_ROLE_ESP32        2u

/* ---- CRC-32 (IEEE 802.3, reflected, poly 0xEDB88320) -------------------- */
uint32_t ndm_link_crc32(const uint8_t *data, size_t len);

/** The same CRC in pieces: start with crc = 0 and pass each result back in. */
uint32_t ndm_link_crc32_add(uint32_t crc, const uint8_t *data, size_t len);

/* ---- one frame ----------------------------------------------------------- */
typedef enum
{
    NDM_LINK_FRAME_OK = 0,
    NDM_LINK_FRAME_NOT_ARMED,   /* starts 00 00 or FF FF: the slave had nothing queued */
    NDM_LINK_FRAME_BAD_SYNC,
    NDM_LINK_FRAME_BAD_VERSION, /* different MAJOR version                              */
    NDM_LINK_FRAME_BAD_LEN,
    NDM_LINK_FRAME_BAD_CRC
} ndm_link_frame_status;

typedef struct
{
    uint8_t  session;
    uint8_t  ack_session;
    uint8_t  seq;
    uint8_t  ack;
    uint16_t len;
    const uint8_t *payload;     /* points into the checked frame */
} ndm_link_frame_info;

/** Fill `out` (NDM_LINK_FRAME_SIZE bytes): header, payload (zero padded), CRC. */
void ndm_link_frame_build(uint8_t *out, uint8_t session, uint8_t ack_session,
                          uint8_t seq, uint8_t ack,
                          const uint8_t *payload, uint16_t len);

/** Check a received frame; on NDM_LINK_FRAME_OK fill `info`. */
ndm_link_frame_status ndm_link_frame_check(const uint8_t *in, ndm_link_frame_info *info);

/* ---- messages inside a payload ------------------------------------------ */
typedef struct
{
    uint8_t  buf[NDM_LINK_MAX_PAYLOAD];
    uint16_t len;
} ndm_link_payload;

typedef struct
{
    uint8_t  type;
    uint8_t  tag;
    uint16_t len;
    const uint8_t *data;
} ndm_link_msg;

static inline void ndm_link_payload_clear(ndm_link_payload *p)
{
    p->len = 0u;
}

/** Append one message. @return false (payload unchanged) if it does not fit. */
bool ndm_link_msg_put(ndm_link_payload *p, uint8_t type, uint8_t tag,
                      const void *data, uint16_t len);

/** Walk the messages of a payload. Start with *offset = 0.
 *  @return false at the end, or at a message that runs past `len` (malformed:
 *  the rest of the payload is ignored). */
bool ndm_link_msg_next(const uint8_t *payload, uint16_t len, uint16_t *offset,
                       ndm_link_msg *msg);

/* ---- delivery: go-back-N, window 2 --------------------------------------- */
#define NDM_LINK_TX_WINDOW         2u
#define NDM_LINK_RETX_EXCHANGES    3u   /* exchanges without ACK progress before going back */

typedef struct
{
    uint32_t exchanges;
    uint32_t rx_data;          /* data frames accepted (delivered)                  */
    uint32_t rx_dup;           /* data frames dropped: repeat or out of order        */
    uint32_t rx_stale;         /* data frames dropped: sender had not seen our session */
    uint32_t rx_not_armed;
    uint32_t rx_bad;           /* sync, version, length or CRC                       */
    uint32_t tx_data;          /* data frames sent, first time                       */
    uint32_t tx_retx;          /* go-back events                                     */
    uint32_t peer_resets;      /* a new peer SESSION was seen                        */
} ndm_link_stats;

typedef struct
{
    uint8_t  session;          /* ours, 1..255                                       */
    uint8_t  peer_session;     /* 0 = none seen yet                                  */
    uint8_t  rx_last;          /* last SEQ accepted in order; 0 = none (expect 1)    */
    uint8_t  tx_next_seq;      /* SEQ for the next frame queued                      */
    uint8_t  tx_base;          /* ring index of the oldest unacknowledged frame      */
    uint8_t  tx_count;         /* frames in the ring (sent or not)                   */
    uint8_t  tx_sent;          /* of those, how many went out since the last go-back */
    uint8_t  stall;            /* exchanges without ACK progress                     */
    bool     ack_owed;         /* we accepted data the peer has not seen ACKed yet   */
    struct
    {
        uint8_t  seq;
        uint16_t len;
        uint8_t  data[NDM_LINK_MAX_PAYLOAD];
    } tx[NDM_LINK_TX_WINDOW];
    ndm_link_stats stats;
} ndm_link_arq;

/** Start fresh with our own session id (1..255; 0 is mapped to 1). */
void ndm_link_arq_init(ndm_link_arq *a, uint8_t session);

/** Room for another data frame? */
bool ndm_link_arq_can_queue(const ndm_link_arq *a);

/** Queue a payload as the next data frame. @return false if the window is full. */
bool ndm_link_arq_queue(ndm_link_arq *a, const uint8_t *payload, uint16_t len);

/** Does this end want an exchange (unsent or unacknowledged data, or an ACK owed)?
 *  Drives REQ on the RP2350 and "arm + RDY" on the ESP32. */
bool ndm_link_arq_wants_exchange(const ndm_link_arq *a);

/** Build the frame to send in the next exchange (NDM_LINK_FRAME_SIZE bytes). */
void ndm_link_arq_prepare(ndm_link_arq *a, uint8_t *out);

/* Result bits of ndm_link_arq_receive(). */
#define NDM_LINK_RX_BAD         0x01u   /* frame dropped (see stats)                    */
#define NDM_LINK_RX_DATA        0x02u   /* *payload / *len hold new in-order data         */
#define NDM_LINK_RX_PEER_RESET  0x04u   /* new peer session: our queue was dropped,       */
                                        /* start again with HELLO                          */
#define NDM_LINK_RX_ACKED       0x08u   /* at least one of our frames was acknowledged    */

/** Take the frame clocked in during the same exchange. On NDM_LINK_RX_DATA,
 *  *payload points into `in` (valid until `in` is reused). */
unsigned ndm_link_arq_receive(ndm_link_arq *a, const uint8_t *in,
                              const uint8_t **payload, uint16_t *len);

#ifdef __cplusplus
}
#endif

#endif /* NDM_LINK_PROTO_H */
