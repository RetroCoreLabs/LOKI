/**************************************************************************
** COMPANION LINK - portable protocol core                               **
**                                                                        **
** See ndm_link_proto.h and docs/COMPANION-LINK.md. No hardware calls in  **
** this file: it must build unchanged for the RP2350, the ESP32-S3 and    **
** the host test.                                                         **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <string.h>

#include "ndm_link_proto.h"

/* ---- little-endian helpers ---------------------------------------------- */

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)(v >> 8);
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0]
         | ((uint32_t)p[1] << 8)
         | ((uint32_t)p[2] << 16)
         | ((uint32_t)p[3] << 24);
}

/* SEQ runs 1..255 and wraps to 1: 0 means "no data". */
static uint8_t seq_next(uint8_t seq)
{
    return (seq >= 255u) ? 1u : (uint8_t)(seq + 1u);
}

/* ---- CRC-32 --------------------------------------------------------------- *
 * Bitwise on purpose: 252 bytes per frame, a few thousand frames a second at
 * most. Swap for the RP2350 DMA sniffer or esp_rom_crc32_le() if it shows up
 * in a profile; the result must stay the IEEE 802.3 value (check: "123456789"
 * gives 0xCBF43926, test_link_proto.c). */
uint32_t ndm_link_crc32(const uint8_t *data, size_t len)
{
    return ndm_link_crc32_add(0u, data, len);
}

uint32_t ndm_link_crc32_add(uint32_t crc, const uint8_t *data, size_t len)
{
    size_t i;

    crc ^= 0xFFFFFFFFu;

    for (i = 0u; i < len; i++)
    {
        unsigned bit;

        crc ^= data[i];
        for (bit = 0u; bit < 8u; bit++)
        {
            crc = (crc & 1u) ? ((crc >> 1) ^ 0xEDB88320u) : (crc >> 1);
        }
    }
    return crc ^ 0xFFFFFFFFu;
}

/* ---- frames --------------------------------------------------------------- */

void ndm_link_frame_build(uint8_t *out, uint8_t session, uint8_t ack_session,
                          uint8_t seq, uint8_t ack,
                          const uint8_t *payload, uint16_t len)
{
    if (len > NDM_LINK_MAX_PAYLOAD)
    {
        len = NDM_LINK_MAX_PAYLOAD;
    }
    memset(out, 0, NDM_LINK_FRAME_SIZE);
    out[NDM_LINK_OFF_SYNC0]       = NDM_LINK_SYNC0;
    out[NDM_LINK_OFF_SYNC1]       = NDM_LINK_SYNC1;
    out[NDM_LINK_OFF_VERSION]     = NDM_LINK_VERSION;
    out[NDM_LINK_OFF_FLAGS]       = 0u;
    out[NDM_LINK_OFF_SESSION]     = session;
    out[NDM_LINK_OFF_ACK_SESSION] = ack_session;
    out[NDM_LINK_OFF_SEQ]         = seq;
    out[NDM_LINK_OFF_ACK]         = ack;
    put_u16(&out[NDM_LINK_OFF_LEN], len);
    if (len > 0u && payload != NULL)
    {
        memcpy(&out[NDM_LINK_OFF_PAYLOAD], payload, len);
    }
    put_u32(&out[NDM_LINK_OFF_CRC], ndm_link_crc32(out, NDM_LINK_OFF_CRC));
}

ndm_link_frame_status ndm_link_frame_check(const uint8_t *in, ndm_link_frame_info *info)
{
    uint16_t len;

    if ((in[0] == 0x00u && in[1] == 0x00u) || (in[0] == 0xFFu && in[1] == 0xFFu))
    {
        return NDM_LINK_FRAME_NOT_ARMED;
    }
    if (in[NDM_LINK_OFF_SYNC0] != NDM_LINK_SYNC0 || in[NDM_LINK_OFF_SYNC1] != NDM_LINK_SYNC1)
    {
        return NDM_LINK_FRAME_BAD_SYNC;
    }
    if (ndm_link_crc32(in, NDM_LINK_OFF_CRC) != get_u32(&in[NDM_LINK_OFF_CRC]))
    {
        return NDM_LINK_FRAME_BAD_CRC;
    }
    if (NDM_LINK_VERSION_MAJOR(in[NDM_LINK_OFF_VERSION]) != NDM_LINK_VERSION_MAJOR(NDM_LINK_VERSION))
    {
        return NDM_LINK_FRAME_BAD_VERSION;
    }
    len = get_u16(&in[NDM_LINK_OFF_LEN]);
    if (len > NDM_LINK_MAX_PAYLOAD)
    {
        return NDM_LINK_FRAME_BAD_LEN;
    }
    if (info != NULL)
    {
        info->session     = in[NDM_LINK_OFF_SESSION];
        info->ack_session = in[NDM_LINK_OFF_ACK_SESSION];
        info->seq         = in[NDM_LINK_OFF_SEQ];
        info->ack         = in[NDM_LINK_OFF_ACK];
        info->len         = len;
        info->payload     = &in[NDM_LINK_OFF_PAYLOAD];
    }
    return NDM_LINK_FRAME_OK;
}

/* ---- messages ------------------------------------------------------------- */

bool ndm_link_msg_put(ndm_link_payload *p, uint8_t type, uint8_t tag,
                      const void *data, uint16_t len)
{
    uint8_t *m;

    if (len > NDM_LINK_MSG_MAX_DATA
        || (uint32_t)p->len + NDM_LINK_MSG_HDR_SIZE + len > NDM_LINK_MAX_PAYLOAD)
    {
        return false;
    }
    m = &p->buf[p->len];
    m[0] = type;
    m[1] = tag;
    put_u16(&m[2], len);
    if (len > 0u && data != NULL)
    {
        memcpy(&m[NDM_LINK_MSG_HDR_SIZE], data, len);
    }
    p->len = (uint16_t)(p->len + NDM_LINK_MSG_HDR_SIZE + len);
    return true;
}

bool ndm_link_msg_next(const uint8_t *payload, uint16_t len, uint16_t *offset,
                       ndm_link_msg *msg)
{
    uint16_t at = *offset;
    uint16_t data_len;

    if ((uint32_t)at + NDM_LINK_MSG_HDR_SIZE > len)
    {
        return false;
    }
    data_len = get_u16(&payload[at + 2u]);
    if ((uint32_t)at + NDM_LINK_MSG_HDR_SIZE + data_len > len)
    {
        return false;   /* malformed: ignore the rest of this payload */
    }
    msg->type = payload[at];
    msg->tag  = payload[at + 1u];
    msg->len  = data_len;
    msg->data = &payload[at + NDM_LINK_MSG_HDR_SIZE];
    *offset = (uint16_t)(at + NDM_LINK_MSG_HDR_SIZE + data_len);
    return true;
}

/* ---- delivery: go-back-N, window 2 ---------------------------------------- */

void ndm_link_arq_init(ndm_link_arq *a, uint8_t session)
{
    memset(a, 0, sizeof(*a));
    a->session     = (session == 0u) ? 1u : session;
    a->tx_next_seq = 1u;
}

bool ndm_link_arq_can_queue(const ndm_link_arq *a)
{
    return a->tx_count < NDM_LINK_TX_WINDOW;
}

bool ndm_link_arq_queue(ndm_link_arq *a, const uint8_t *payload, uint16_t len)
{
    uint8_t slot;

    if (!ndm_link_arq_can_queue(a) || len > NDM_LINK_MAX_PAYLOAD)
    {
        return false;
    }
    slot = (uint8_t)((a->tx_base + a->tx_count) % NDM_LINK_TX_WINDOW);
    a->tx[slot].seq = a->tx_next_seq;
    a->tx[slot].len = len;
    if (len > 0u)
    {
        memcpy(a->tx[slot].data, payload, len);
    }
    a->tx_next_seq = seq_next(a->tx_next_seq);
    a->tx_count++;
    return true;
}

bool ndm_link_arq_wants_exchange(const ndm_link_arq *a)
{
    return a->tx_count > 0u || a->ack_owed;
}

void ndm_link_arq_prepare(ndm_link_arq *a, uint8_t *out)
{
    uint8_t seq = 0u;
    const uint8_t *data = NULL;
    uint16_t len = 0u;

    /* Nothing new to send but frames still unacknowledged for too long:
     * go back and send again from the oldest one. */
    if (a->tx_count > 0u && a->tx_sent >= a->tx_count && a->stall >= NDM_LINK_RETX_EXCHANGES)
    {
        a->tx_sent = 0u;
        a->stall   = 0u;
        a->stats.tx_retx++;
    }

    if (a->tx_sent < a->tx_count)
    {
        uint8_t slot = (uint8_t)((a->tx_base + a->tx_sent) % NDM_LINK_TX_WINDOW);

        seq  = a->tx[slot].seq;
        data = a->tx[slot].data;
        len  = a->tx[slot].len;
        a->tx_sent++;
        a->stats.tx_data++;
    }

    if (a->tx_count > 0u)
    {
        a->stall++;
    }

    ndm_link_frame_build(out, a->session, a->peer_session, seq, a->rx_last, data, len);
    a->ack_owed = false;
    a->stats.exchanges++;
}

/* Our frames up to and including `ack` are acknowledged (cumulative). */
static bool take_ack(ndm_link_arq *a, uint8_t ack)
{
    uint8_t k;

    for (k = 0u; k < a->tx_sent; k++)
    {
        uint8_t slot = (uint8_t)((a->tx_base + k) % NDM_LINK_TX_WINDOW);

        if (a->tx[slot].seq == ack)
        {
            uint8_t done = (uint8_t)(k + 1u);

            a->tx_base  = (uint8_t)((a->tx_base + done) % NDM_LINK_TX_WINDOW);
            a->tx_count = (uint8_t)(a->tx_count - done);
            a->tx_sent  = (uint8_t)(a->tx_sent - done);
            a->stall    = 0u;
            return true;
        }
    }
    return false;
}

unsigned ndm_link_arq_receive(ndm_link_arq *a, const uint8_t *in,
                              const uint8_t **payload, uint16_t *len)
{
    ndm_link_frame_info f;
    ndm_link_frame_status st;
    unsigned result = 0u;

    st = ndm_link_frame_check(in, &f);
    if (st != NDM_LINK_FRAME_OK)
    {
        if (st == NDM_LINK_FRAME_NOT_ARMED)
        {
            a->stats.rx_not_armed++;
        }
        else
        {
            a->stats.rx_bad++;
        }
        return NDM_LINK_RX_BAD;
    }

    /* The first frame we hear in this life already knows our session number.
     * It can only know it from our PREVIOUS life: we happened to draw the same
     * number again, so the peer has not noticed that we restarted, and each end
     * would wait for ever for a SEQ of the other life. Take another number; the
     * peer then sees a new session. (If instead it did hear us in this life and
     * its first answers were lost, this only costs one more start.) */
    if (a->peer_session == 0u && f.ack_session == a->session)
    {
        a->session = seq_next(a->session);
    }

    /* A new peer session: the peer has (re)booted. Whatever we had queued was
     * meant for its previous life: drop it, and number our data frames from 1
     * again for this pairing. The application starts again with HELLO. */
    if (f.session != a->peer_session)
    {
        a->peer_session = f.session;
        a->rx_last     = 0u;
        a->tx_next_seq = 1u;
        a->tx_base     = 0u;
        a->tx_count    = 0u;
        a->tx_sent     = 0u;
        a->stall       = 0u;
        a->stats.peer_resets++;
        result |= NDM_LINK_RX_PEER_RESET;
    }

    /* An ACK counts only if it was meant for THIS boot of ours. */
    if (f.ack_session == a->session && f.ack != 0u && take_ack(a, f.ack))
    {
        result |= NDM_LINK_RX_ACKED;
    }

    /* Data is taken only from a sender that has already seen THIS boot of
     * ours (f.ack_session == our session): its numbering then started at 1
     * for us. A frame it sent before it knew our session belongs to the old
     * pairing and was dropped from its queue on its side too. In order only:
     * after a new session the next SEQ expected is 1 (seq_next(0) == 1). */
    if (f.seq != 0u)
    {
        if (f.ack_session != a->session)
        {
            a->stats.rx_stale++;
        }
        else if (f.seq == seq_next(a->rx_last))
        {
            a->rx_last = f.seq;
            a->stats.rx_data++;
            if (payload != NULL)
            {
                *payload = f.payload;
            }
            if (len != NULL)
            {
                *len = f.len;
            }
            result |= NDM_LINK_RX_DATA;
        }
        else
        {
            a->stats.rx_dup++;
        }
        a->ack_owed = true;   /* repeat or new: the peer needs to hear our ACK */
    }
    return result;
}
