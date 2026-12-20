/**************************************************************************
** HDLC TCP ROUTE - see ndm_hdlc_route.h.                                 **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <string.h>

#include "ndm_hdlc_route.h"

void ndm_hr_init(ndm_hdlc_route *r, uint8_t channel, uint32_t accm)
{
    memset(r, 0, sizeof(*r));
    r->channel = channel;
    (void)byte_frame_rx_init(&r->dec, r->dec_buf, sizeof(r->dec_buf), true);
    byte_frame_tx_init(&r->enc, accm, true);
    r->state_dirty = true;            /* say "down" at the first fill */
}

/* ---- TCP -> link ----------------------------------------------------------- */

size_t ndm_hr_tcp_in(ndm_hdlc_route *r, const uint8_t *in, size_t n)
{
    size_t off = 0u;

    /* Feed only while a frame that ends here has somewhere to go. */
    while (off < n && r->up_count < NDM_HR_QUEUE)
    {
        size_t used = 0u;
        byte_frame_rx_status st = byte_frame_rx_feed(&r->dec, in + off, n - off, &used);
        off += used;
        if (st == BYTE_FRAME_RX_FRAME)
        {
            size_t len = 0u;
            const uint8_t *f = byte_frame_rx_frame(&r->dec, &len);
            ndm_hr_frame *slot = &r->up[(r->up_head + r->up_count) % NDM_HR_QUEUE];
            if (f == NULL || len > NDM_HR_FRAME_MAX)
            {
                r->stats.too_long++;
                continue;
            }
            memcpy(slot->data, f, len);
            slot->len = (uint16_t)len;
            r->up_count++;
            r->stats.frames_from_tcp++;
        }
        else if (st == BYTE_FRAME_RX_FCS_ERROR)
            r->stats.fcs_errors++;
        else if (st == BYTE_FRAME_RX_TOO_LONG)
            r->stats.too_long++;
        if (used == 0u)
            break;                    /* nothing taken: avoid spinning */
    }
    return off;
}

/* ---- link -> TCP ------------------------------------------------------------- */

size_t ndm_hr_tcp_out(ndm_hdlc_route *r, uint8_t *out, size_t cap)
{
    size_t o = 0u;

    while (o < cap)
    {
        if (!r->enc_busy)
        {
            if (r->down_count == 0u)
                break;
            {
                const ndm_hr_frame *f = &r->down[r->down_head];
                if (byte_frame_tx_begin(&r->enc, f->data, f->len) != 0)
                {
                    /* a frame of length 0 cannot be sent: drop it */
                    r->down_head = (uint8_t)((r->down_head + 1u) % NDM_HR_QUEUE);
                    r->down_count--;
                    continue;
                }
            }
            r->enc_busy = true;
        }
        o += byte_frame_tx_produce(&r->enc, out + o, cap - o);
        if (byte_frame_tx_done(&r->enc))
        {
            r->enc_busy  = false;
            r->down_head = (uint8_t)((r->down_head + 1u) % NDM_HR_QUEUE);
            r->down_count--;
            r->stats.frames_to_tcp++;
        }
        else
            break;                    /* out is full */
    }
    return o;
}

void ndm_hr_set_state(ndm_hdlc_route *r, bool up, uint8_t route)
{
    r->state       = up ? 1u : 0u;
    r->route       = route;
    r->state_dirty = true;
    if (!up)
        byte_frame_rx_reset(&r->dec);
}

/* ---- messages from the other end ---------------------------------------------- */

static void on_frame(ndm_hdlc_route *r, const ndm_link_msg *m)
{
    uint8_t       flags = m->data[1];
    uint16_t      n     = (uint16_t)(m->len - 2u);
    ndm_hr_frame *slot;

    if (flags & NDM_HDLC_F_ABORT)
    {
        if (r->assembling)
            r->stats.link_aborts++;
        r->assembling = false;        /* its credit stays used: the frame was started */
        return;
    }
    if (flags & NDM_HDLC_F_FIRST)
    {
        if (r->assembling)
        {
            r->stats.bad_msg++;       /* a new frame while one is open: drop the old */
            r->assembling = false;
        }
        if (r->granted_down == 0u || r->down_count >= NDM_HR_QUEUE)
        {
            r->stats.link_overrun++;  /* started without credit */
            return;
        }
        r->granted_down--;
        r->assembling = true;
        r->down[(r->down_head + r->down_count) % NDM_HR_QUEUE].len = 0u;
    }
    if (!r->assembling)
    {
        r->stats.bad_msg++;           /* a middle piece of nothing */
        return;
    }
    slot = &r->down[(r->down_head + r->down_count) % NDM_HR_QUEUE];
    if ((uint32_t)slot->len + n > NDM_HR_FRAME_MAX)
    {
        r->stats.too_long++;
        r->assembling = false;
        return;
    }
    memcpy(&slot->data[slot->len], &m->data[2], n);
    slot->len = (uint16_t)(slot->len + n);
    if (flags & NDM_HDLC_F_LAST)
    {
        r->assembling = false;
        if (slot->len > 0u)
            r->down_count++;
    }
}

bool ndm_hr_handle(ndm_hdlc_route *r, const ndm_link_msg *m)
{
    if (m->type < NDM_LINK_MSG_HDLC_FRAME || m->type > NDM_LINK_MSG_HDLC_RESULT)
        return false;
    if (m->len < 1u || m->data[0] != r->channel)
        return false;
    switch (m->type)
    {
    case NDM_LINK_MSG_HDLC_FRAME:
        if (m->len < 2u)
            r->stats.bad_msg++;
        else
            on_frame(r, m);
        return true;
    case NDM_LINK_MSG_HDLC_CREDIT:
        if (m->len < 2u)
            r->stats.bad_msg++;
        else
        {
            unsigned v = (unsigned)r->credit_up + m->data[1];
            r->credit_up = (uint8_t)((v > 255u) ? 255u : v);
        }
        return true;
    default:
        return true;                  /* HDLC_LINK from a peer, CONFIG: not this layer's */
    }
}

/* ---- to the other end ---------------------------------------------------------- */

void ndm_hr_fill(ndm_hdlc_route *r, ndm_link_payload *p)
{
    /* 1. link state */
    if (r->state_dirty)
    {
        uint8_t d[3] = { r->channel, r->state, r->route };
        if (!ndm_link_msg_put(p, NDM_LINK_MSG_HDLC_LINK, 0u, d, 3u))
            return;
        r->state_dirty = false;
    }

    /* 2. credit: room in the TCP-bound queue not yet granted */
    {
        unsigned used = (unsigned)r->down_count + (r->assembling ? 1u : 0u) + r->granted_down;
        if (used < NDM_HR_QUEUE)
        {
            uint8_t d[2] = { r->channel, (uint8_t)(NDM_HR_QUEUE - used) };
            if (!ndm_link_msg_put(p, NDM_LINK_MSG_HDLC_CREDIT, 0u, d, 2u))
                return;
            r->granted_down = (uint8_t)(r->granted_down + d[1]);
        }
    }

    /* 3. pieces of the frames from TCP, as far as credit and room go */
    while (r->up_count > 0u)
    {
        const ndm_hr_frame *f = &r->up[r->up_head];
        uint8_t  d[2u + NDM_HR_PIECE];
        uint16_t room, n;
        uint8_t  flags = 0u;

        if (r->up_sent == 0u)
        {
            if (r->credit_up == 0u)
                return;               /* no frame starts without credit */
            flags |= NDM_HDLC_F_FIRST;
        }
        room = (uint16_t)(NDM_LINK_MAX_PAYLOAD - p->len);
        if (room <= NDM_LINK_MSG_HDR_SIZE + 2u)
            return;
        n = (uint16_t)(f->len - r->up_sent);
        if (n > NDM_HR_PIECE)
            n = NDM_HR_PIECE;
        if (n > (uint16_t)(room - NDM_LINK_MSG_HDR_SIZE - 2u))
            n = (uint16_t)(room - NDM_LINK_MSG_HDR_SIZE - 2u);
        if (r->up_sent + n == f->len)
            flags |= NDM_HDLC_F_LAST;
        d[0] = r->channel;
        d[1] = flags;
        memcpy(&d[2], &f->data[r->up_sent], n);
        if (!ndm_link_msg_put(p, NDM_LINK_MSG_HDLC_FRAME, 0u, d, (uint16_t)(n + 2u)))
            return;
        if (flags & NDM_HDLC_F_FIRST)
            r->credit_up--;
        r->up_sent = (uint16_t)(r->up_sent + n);
        if (r->up_sent == f->len)
        {
            r->up_sent = 0u;
            r->up_head = (uint8_t)((r->up_head + 1u) % NDM_HR_QUEUE);
            r->up_count--;
        }
    }
}

void ndm_hr_peer_reset(ndm_hdlc_route *r)
{
    /* The RP2350's grants and a frame it was sending are gone; a frame we
     * were sending in pieces starts again from its first piece. */
    r->credit_up    = 0u;
    r->up_sent      = 0u;
    r->assembling   = false;
    r->granted_down = 0u;
    r->state_dirty  = true;
}
