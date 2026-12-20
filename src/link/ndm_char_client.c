/**************************************************************************
** COMPANION LINK - character ports, ESP32 side. See ndm_char_client.h.   **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <string.h>

#include "ndm_char_client.h"

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static bool valid_port(uint8_t port)
{
    return port >= 1u && port <= NDM_CHAR_MAX_PORTS;
}

static void port_reset(ndm_cc_port *pt)
{
    pt->open       = false;
    pt->opening    = false;
    pt->credit_tx  = 0u;
    pt->granted_rx = 0u;
    pt->owed       = 0u;
    pt->ring_head  = 0u;
    pt->ring_count = 0u;
}

void ndm_cc_init(ndm_char_client *c, const ndm_cc_callbacks *cb, void *ctx)
{
    memset(c, 0, sizeof(*c));
    c->cb       = cb;
    c->ctx      = ctx;
    c->next_tag = 1u;
}

/* ---- requests ---------------------------------------------------------------- */

static int pending_free(const ndm_char_client *c)
{
    unsigned i;
    for (i = 0u; i < NDM_CC_MAX_PENDING; i++)
        if (!c->pending[i].used)
            return (int)i;
    return -1;
}

static bool req_push(ndm_char_client *c, uint8_t type, uint8_t tag, uint8_t port, uint8_t arg)
{
    ndm_cc_req *r;
    if (c->req_count >= NDM_CC_REQ_QUEUE)
        return false;
    r = &c->req[(c->req_head + c->req_count) % NDM_CC_REQ_QUEUE];
    r->type = type;
    r->tag  = tag;
    r->port = port;
    r->arg  = arg;
    c->req_count++;
    return true;
}

/* A request that expects a CHAR_RESULT: takes a pending slot and a tag. */
static bool req_with_reply(ndm_char_client *c, uint8_t type, uint8_t port, uint8_t arg)
{
    int slot = pending_free(c);
    uint8_t tag;

    if (slot < 0 || c->req_count >= NDM_CC_REQ_QUEUE)
        return false;
    tag = c->next_tag;
    if (++c->next_tag == 0u)
        c->next_tag = 1u;
    c->pending[slot].used = true;
    c->pending[slot].tag  = tag;
    c->pending[slot].type = type;
    c->pending[slot].port = port;
    return req_push(c, type, tag, port, arg);
}

bool ndm_cc_list(ndm_char_client *c)
{
    return req_with_reply(c, NDM_LINK_MSG_CHAR_LIST, 0u, 0u);
}

bool ndm_cc_open(ndm_char_client *c, uint8_t port, uint8_t flags)
{
    ndm_cc_port *pt;
    if (!valid_port(port))
        return false;
    pt = &c->port[port];
    if (pt->open || pt->opening)
        return false;
    if (!req_with_reply(c, NDM_LINK_MSG_CHAR_OPEN, port, flags))
        return false;
    pt->opening = true;
    return true;
}

void ndm_cc_close(ndm_char_client *c, uint8_t port)
{
    ndm_cc_port *pt;
    if (!valid_port(port))
        return;
    pt = &c->port[port];
    if (!pt->open && !pt->opening)
        return;
    /* An open still waiting for its reply is closed too: the RP2350 handles
     * the OPEN first, then this CLOSE, so the port ends up free either way. */
    port_reset(pt);
    (void)req_push(c, NDM_LINK_MSG_CHAR_CLOSE, 0u, port, NDM_CHAR_CLOSE_CLIENT_GONE);
}

void ndm_cc_break(ndm_char_client *c, uint8_t port)
{
    if (valid_port(port) && c->port[port].open)
        (void)req_push(c, NDM_LINK_MSG_CHAR_BREAK, 0u, port, 0u);
}

/* ---- bytes ------------------------------------------------------------------- */

uint16_t ndm_cc_write_room(const ndm_char_client *c, uint8_t port)
{
    if (!valid_port(port) || !c->port[port].open)
        return 0u;
    return (uint16_t)(NDM_CC_TX_RING - c->port[port].ring_count);
}

uint16_t ndm_cc_write(ndm_char_client *c, uint8_t port, const uint8_t *d, uint16_t n)
{
    ndm_cc_port *pt;
    uint16_t room, i;

    room = ndm_cc_write_room(c, port);
    if (n > room)
        n = room;
    if (n == 0u)
        return 0u;
    pt = &c->port[port];
    for (i = 0u; i < n; i++)
        pt->ring[(pt->ring_head + pt->ring_count + i) % NDM_CC_TX_RING] = d[i];
    pt->ring_count = (uint16_t)(pt->ring_count + n);
    return n;
}

void ndm_cc_consumed(ndm_char_client *c, uint8_t port, uint16_t n)
{
    if (valid_port(port) && c->port[port].open)
        c->port[port].owed = (uint16_t)(c->port[port].owed + n);
}

bool ndm_cc_is_open(const ndm_char_client *c, uint8_t port)
{
    return valid_port(port) && c->port[port].open;
}

const ndm_cc_port_info *ndm_cc_info(const ndm_char_client *c, uint8_t port)
{
    if (!valid_port(port) || !c->port[port].known)
        return NULL;
    return &c->port[port].info;
}

/* ---- from the RP2350 ------------------------------------------------------------ */

static void on_result(ndm_char_client *c, const ndm_link_msg *m)
{
    unsigned i;
    if (m->len < 2u)
    {
        c->stats.bad_msg++;
        return;
    }
    for (i = 0u; i < NDM_CC_MAX_PENDING; i++)
    {
        if (!c->pending[i].used || c->pending[i].tag != m->tag)
            continue;
        c->pending[i].used = false;
        if (c->pending[i].type == NDM_LINK_MSG_CHAR_LIST)
        {
            if (c->cb != NULL && c->cb->list_done != NULL)
                c->cb->list_done(c->ctx, m->data[0], m->data[1]);
        }
        else
        {
            uint8_t      port = c->pending[i].port;
            ndm_cc_port *pt   = &c->port[port];
            if (!pt->opening)
                return;                 /* closed by the session meanwhile */
            pt->opening = false;
            if (m->data[0] == 0u)
            {
                pt->open       = true;
                pt->granted_rx = NDM_CHAR_ESP_WINDOW;   /* implied at open */
                pt->credit_tx  = 0u;                    /* until its first CHAR_CREDIT */
            }
            if (c->cb != NULL && c->cb->open_result != NULL)
                c->cb->open_result(c->ctx, port, m->data[0]);
        }
        return;
    }
    c->stats.bad_msg++;                 /* a reply to nothing we asked */
}

static void on_port(ndm_char_client *c, const ndm_link_msg *m)
{
    ndm_cc_port *pt;
    uint16_t nlen;

    if (m->len < 8u || !valid_port(m->data[0]))
    {
        c->stats.bad_msg++;
        return;
    }
    pt = &c->port[m->data[0]];
    pt->known       = true;
    pt->info.port   = m->data[0];
    pt->info.cls    = m->data[1];
    pt->info.unit   = m->data[2];
    pt->info.line   = m->data[3];
    pt->info.state  = m->data[4];
    pt->info.caps   = m->data[5];
    pt->info.iox    = rd16(&m->data[6]);
    nlen = (uint16_t)(m->len - 8u);
    if (nlen > NDM_CHAR_NAME_MAX)
        nlen = NDM_CHAR_NAME_MAX;
    memcpy(pt->info.name, &m->data[8], nlen);
    pt->info.name[nlen] = '\0';
    if (c->cb != NULL && c->cb->port_info != NULL)
        c->cb->port_info(c->ctx, &pt->info);
}

static void on_data(ndm_char_client *c, const ndm_link_msg *m)
{
    ndm_cc_port *pt;
    uint16_t n;

    if (m->len < 1u || !valid_port(m->data[0]))
    {
        c->stats.bad_msg++;
        return;
    }
    pt = &c->port[m->data[0]];
    n  = (uint16_t)(m->len - 1u);
    if (!pt->open)
    {
        c->stats.rx_not_open += n;      /* crossed a CLOSE on the wire */
        return;
    }
    if (n > pt->granted_rx)
    {
        c->stats.rx_overrun += (uint32_t)(n - pt->granted_rx);
        n = pt->granted_rx;
    }
    pt->granted_rx = (uint16_t)(pt->granted_rx - n);
    c->stats.rx_bytes += n;
    if (n > 0u && c->cb != NULL && c->cb->data != NULL)
        c->cb->data(c->ctx, m->data[0], &m->data[1], n);
}

static void on_credit(ndm_char_client *c, const ndm_link_msg *m)
{
    ndm_cc_port *pt;
    uint32_t v;
    if (m->len < 3u || !valid_port(m->data[0]))
    {
        c->stats.bad_msg++;
        return;
    }
    pt = &c->port[m->data[0]];
    if (!pt->open)
        return;
    v = (uint32_t)pt->credit_tx + rd16(&m->data[1]);
    pt->credit_tx = (uint16_t)((v > 0xFFFFu) ? 0xFFFFu : v);
}

static void on_close(ndm_char_client *c, const ndm_link_msg *m)
{
    ndm_cc_port *pt;
    if (m->len < 2u || !valid_port(m->data[0]))
    {
        c->stats.bad_msg++;
        return;
    }
    pt = &c->port[m->data[0]];
    if (!pt->open)
        return;
    port_reset(pt);
    if (c->cb != NULL && c->cb->closed != NULL)
        c->cb->closed(c->ctx, m->data[0], m->data[1]);
}

bool ndm_cc_handle(ndm_char_client *c, const ndm_link_msg *m)
{
    switch (m->type)
    {
    case NDM_LINK_MSG_CHAR_RESULT: on_result(c, m); return true;
    case NDM_LINK_MSG_CHAR_PORT:   on_port(c, m);   return true;
    case NDM_LINK_MSG_CHAR_DATA:   on_data(c, m);   return true;
    case NDM_LINK_MSG_CHAR_CREDIT: on_credit(c, m); return true;
    case NDM_LINK_MSG_CHAR_CLOSE:  on_close(c, m);  return true;
    default:
        if (m->type >= 0x40u && m->type <= 0x4Fu)
        {
            c->stats.bad_msg++;         /* OPEN, LIST, BREAK: ESP -> RP only */
            return true;
        }
        return false;
    }
}

/* ---- to the RP2350 ---------------------------------------------------------------- */

void ndm_cc_fill(ndm_char_client *c, ndm_link_payload *p)
{
    unsigned k;

    /* 1. requests, in order */
    while (c->req_count > 0u)
    {
        const ndm_cc_req *r = &c->req[c->req_head];
        uint8_t d[2] = { r->port, r->arg };
        uint16_t len = (r->type == NDM_LINK_MSG_CHAR_LIST) ? 0u :
                       (r->type == NDM_LINK_MSG_CHAR_BREAK) ? 1u : 2u;

        if (!ndm_link_msg_put(p, r->type, r->tag, d, len))
            return;
        c->req_head = (uint8_t)((c->req_head + 1u) % NDM_CC_REQ_QUEUE);
        c->req_count--;
    }

    /* 2. credit back for output handed on */
    for (k = 1u; k <= NDM_CHAR_MAX_PORTS; k++)
    {
        ndm_cc_port *pt = &c->port[k];
        uint8_t d[3];
        if (!pt->open || pt->owed == 0u)
            continue;
        d[0] = (uint8_t)k;
        wr16(&d[1], pt->owed);
        if (!ndm_link_msg_put(p, NDM_LINK_MSG_CHAR_CREDIT, 0u, d, 3u))
            return;
        pt->granted_rx = (uint16_t)(pt->granted_rx + pt->owed);
        pt->owed = 0u;
    }

    /* 3. data, round robin, never past the RP2350's credit */
    for (k = 0u; k < NDM_CHAR_MAX_PORTS; k++)
    {
        uint8_t      port = (uint8_t)(1u + (c->rr + k) % NDM_CHAR_MAX_PORTS);
        ndm_cc_port *pt   = &c->port[port];
        uint8_t      d[NDM_LINK_MSG_MAX_DATA];
        uint16_t     n, i, room;

        if (!pt->open || pt->ring_count == 0u || pt->credit_tx == 0u)
            continue;
        room = (uint16_t)(NDM_LINK_MAX_PAYLOAD - p->len);
        if (room <= NDM_LINK_MSG_HDR_SIZE + 1u)
            break;
        n = pt->ring_count;
        if (n > pt->credit_tx)
            n = pt->credit_tx;
        if (n > (uint16_t)(room - NDM_LINK_MSG_HDR_SIZE - 1u))
            n = (uint16_t)(room - NDM_LINK_MSG_HDR_SIZE - 1u);
        d[0] = port;
        for (i = 0u; i < n; i++)
            d[1u + i] = pt->ring[(pt->ring_head + i) % NDM_CC_TX_RING];
        if (!ndm_link_msg_put(p, NDM_LINK_MSG_CHAR_DATA, 0u, d, (uint16_t)(n + 1u)))
            break;
        pt->ring_head  = (uint16_t)((pt->ring_head + n) % NDM_CC_TX_RING);
        pt->ring_count = (uint16_t)(pt->ring_count - n);
        pt->credit_tx  = (uint16_t)(pt->credit_tx - n);
        c->stats.tx_bytes += n;
    }
    c->rr = (uint8_t)((c->rr + 1u) % NDM_CHAR_MAX_PORTS);
}

void ndm_cc_peer_reset(ndm_char_client *c)
{
    unsigned k;
    for (k = 1u; k <= NDM_CHAR_MAX_PORTS; k++)
    {
        ndm_cc_port *pt = &c->port[k];
        bool was = pt->open || pt->opening;
        port_reset(pt);
        pt->known = false;
        if (was && c->cb != NULL && c->cb->closed != NULL)
            c->cb->closed(c->ctx, (uint8_t)k, NDM_CC_CLOSED_PEER_RESET);
    }
    /* A port list asked for and not answered will never be answered: say so,
     * or the caller waits for it for ever. (Opens are told above, through
     * closed(), because their port was marked opening.) */
    for (k = 0u; k < NDM_CC_MAX_PENDING; k++)
        if (c->pending[k].used && c->pending[k].type == NDM_LINK_MSG_CHAR_LIST &&
            c->cb != NULL && c->cb->list_done != NULL)
            c->cb->list_done(c->ctx, NDM_CC_CLOSED_PEER_RESET, 0u);
    memset(c->pending, 0, sizeof(c->pending));
    c->req_head  = 0u;
    c->req_count = 0u;
}
