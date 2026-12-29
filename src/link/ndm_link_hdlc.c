/**************************************************************************
** COMPANION LINK - HDLC_* messages, the RP2350 end. See ndm_link_hdlc.h. **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <string.h>

#include "ndm_link_hdlc.h"

void ndm_link_hdlc_init(ndm_link_hdlc *l)
{
    memset(l, 0, sizeof(*l));
}

/* ---- from the ESP ---------------------------------------------------------- */

static void on_frame(ndm_link_hdlc_ch *c, uint8_t ch, const ndm_link_msg *m)
{
    uint8_t  flags = m->data[1];
    uint16_t n     = (uint16_t)(m->len - 2u);
    uint8_t *slot;

    if (flags & NDM_LINK_HDLC_ABORT)
    {
        if (c->assembling)
            c->stats.aborted++;
        c->assembling = false;          /* its credit is used: it was started */
        return;
    }
    if (flags & NDM_LINK_HDLC_FIRST)
    {
        if (c->assembling)
            c->stats.bad_msg++;         /* a new one while one is open: drop the old */
        c->assembling = false;
        if (c->granted == 0u)
        {
            c->stats.overrun++;
            return;
        }
        c->granted--;
        c->assembling = true;
        c->fcs_bad    = false;
        c->got        = 0u;
    }
    if (!c->assembling)
        return;                         /* the rest of a frame dropped above */
    slot = nd_hdlc_backend_rx_slot(ch);
    if (slot == NULL || (uint32_t)c->got + n > ND_HDLC_MAX_RX_FRAME)
    {
        /* Credit is only given for a free place, so it is the length. */
        c->stats.too_long++;
        c->assembling = false;
        return;
    }
    memcpy(&slot[c->got], &m->data[2], n);
    c->got = (uint16_t)(c->got + n);
    if (flags & NDM_LINK_HDLC_BAD_FCS)
        c->fcs_bad = true;
    if (flags & NDM_LINK_HDLC_LAST)
    {
        c->assembling = false;
        if (c->got > 0u)
        {
            nd_hdlc_backend_rx_put(ch, c->got, c->fcs_bad);
            c->stats.from_esp++;
        }
    }
}

static void on_link(ndm_link_hdlc_ch *c, uint8_t ch, bool up, uint8_t route)
{
    c->route = route;
    if (!up)
        c->assembling = false;          /* the rest never comes */
    c->up = up;
    nd_hdlc_backend_set_carrier(ch, up);
}

bool ndm_link_hdlc_handle(ndm_link_hdlc *l, const ndm_link_msg *m)
{
    ndm_link_hdlc_ch *c;
    uint8_t           ch;

    if ((m->type & 0xF0u) != 0x50u)
        return false;
    /* A channel without a controller: the ESP's route is set, ours is not. */
    if (m->len < 2u || !nd_hdlc_backend_used(m->data[0]))
        return true;
    ch = m->data[0];
    c  = &l->ch[ch];
    switch (m->type)
    {
    case NDM_LINK_MSG_HDLC_FRAME:
        on_frame(c, ch, m);
        break;
    case NDM_LINK_MSG_HDLC_LINK:
        if (m->len < 3u)
            c->stats.bad_msg++;
        else
            on_link(c, ch, m->data[1] != 0u, m->data[2]);
        break;
    case NDM_LINK_MSG_HDLC_CREDIT:
    {
        unsigned v = (unsigned)c->credit + m->data[1];
        c->credit = (uint8_t)((v > 255u) ? 255u : v);
        break;
    }
    default:
        break;                          /* HDLC_RESULT: nothing asks for one yet */
    }
    return true;
}

/* ---- to the ESP ------------------------------------------------------------ */

/* Forget what the controller sent: nobody is at the other end. */
static void drop_all(ndm_link_hdlc_ch *c, uint8_t ch)
{
    uint16_t len;

    if (c->sent != 0u)
        c->abort_due = true;
    c->sent = 0u;
    while (nd_hdlc_backend_tx_peek(ch, &len) != NULL)
    {
        nd_hdlc_backend_tx_done(ch);
        c->stats.dropped_down++;
    }
}

/* One piece. @return false when there is nothing (more) to send or no room. */
static bool put_piece(ndm_link_hdlc *l, uint8_t ch, ndm_link_payload *p)
{
    ndm_link_hdlc_ch *c = &l->ch[ch];
    const uint8_t    *f;
    uint16_t          len = 0u, room, n;
    uint8_t           flags = 0u;

    f = nd_hdlc_backend_tx_peek(ch, &len);
    if (f == NULL)
        return false;
    if (c->sent == 0u)
    {
        if (c->credit == 0u)
            return false;               /* no frame starts without credit */
        flags |= NDM_LINK_HDLC_FIRST;
    }
    room = (uint16_t)(NDM_LINK_MAX_PAYLOAD - p->len);
    if (room <= NDM_LINK_MSG_HDR_SIZE + 2u)
        return false;
    room = (uint16_t)(room - NDM_LINK_MSG_HDR_SIZE - 2u);
    n = (uint16_t)(len - c->sent);
    if (n > NDM_LINK_HDLC_PIECE)
        n = NDM_LINK_HDLC_PIECE;
    if (n > room)
        n = room;
    if (c->sent + n == len)
        flags |= NDM_LINK_HDLC_LAST;
    l->msg[0] = ch;
    l->msg[1] = flags;
    memcpy(&l->msg[2], &f[c->sent], n);
    if (!ndm_link_msg_put(p, NDM_LINK_MSG_HDLC_FRAME, 0u, l->msg, (uint16_t)(n + 2u)))
        return false;
    if (flags & NDM_LINK_HDLC_FIRST)
        c->credit--;
    c->sent = (uint16_t)(c->sent + n);
    if (flags & NDM_LINK_HDLC_LAST)
    {
        c->sent = 0u;
        nd_hdlc_backend_tx_done(ch);
        c->stats.to_esp++;
    }
    return true;
}

void ndm_link_hdlc_fill(ndm_link_hdlc *l, ndm_link_payload *p)
{
    unsigned i;

    /* Short ones first: a call-off and credit, for every channel. */
    for (i = 0u; i < NDM_HDLC_CHANNELS; i++)
    {
        ndm_link_hdlc_ch *c = &l->ch[i];
        unsigned          room, held;

        if (!nd_hdlc_backend_used((uint8_t)i))
            continue;
        if (!c->up)
            drop_all(c, (uint8_t)i);
        if (c->abort_due)
        {
            uint8_t d[2] = { (uint8_t)i, NDM_LINK_HDLC_ABORT };
            if (!ndm_link_msg_put(p, NDM_LINK_MSG_HDLC_FRAME, 0u, d, 2u))
                return;
            c->abort_due = false;
        }
        room = nd_hdlc_backend_rx_room((uint8_t)i);
        held = (unsigned)c->granted + (c->assembling ? 1u : 0u);
        if (room > held)
        {
            uint8_t d[2] = { (uint8_t)i, (uint8_t)(room - held) };
            if (!ndm_link_msg_put(p, NDM_LINK_MSG_HDLC_CREDIT, 0u, d, 2u))
                return;
            c->granted = (uint8_t)(c->granted + d[1]);
        }
    }
    /* Then frames: one piece per channel and turn, another channel first each
     * time, so that a busy one does not keep the others out. */
    for (i = 0u; i < NDM_HDLC_CHANNELS; i++)
    {
        uint8_t ch = (uint8_t)((l->next + i) % NDM_HDLC_CHANNELS);

        if (nd_hdlc_backend_used(ch) && put_piece(l, ch, p))
            l->next = (uint8_t)((ch + 1u) % NDM_HDLC_CHANNELS);
    }
}

void ndm_link_hdlc_peer_reset(ndm_link_hdlc *l)
{
    unsigned i;

    for (i = 0u; i < NDM_HDLC_CHANNELS; i++)
    {
        ndm_link_hdlc_ch *c = &l->ch[i];

        c->credit     = 0u;
        c->granted    = 0u;
        c->sent       = 0u;             /* the other end knows of no half frame */
        c->abort_due  = false;
        c->assembling = false;
        c->up         = false;
        c->route      = 0u;
        nd_hdlc_backend_set_carrier((uint8_t)i, false);
    }
}
