/**************************************************************************
** COMPANION LINK - character ports. See ndm_link_char.h and              **
** docs/COMPANION-LINK.md section 6.3.                                    **
**                                                                        **
** Flow control invariant, per link-owned port (receive side):            **
**     rx_granted + level + freed == rx_window                            **
** granted = the ESP may still send it; level = in the controller's ring, **
** not taken yet; freed = taken, not granted back yet. The controller     **
** only ever takes bytes (level only shrinks behind our back), so         **
**     freed = rx_window - rx_granted - level                              **
** read at any moment is never more than the real free room, and a        **
** correct ESP can never overflow the ring. A wrong one is counted in     **
** rx_overrun.                                                             **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <string.h>

#include "ndm_link_char.h"

#define NO_CLOSE        0xFFu

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static void wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

/* Port number 1..count -> entry, or NULL. */
static ndm_char_port *port_at(ndm_char_link *l, uint8_t n)
{
    if (n == 0u || n > l->count)
        return NULL;
    return &l->port[n - 1u];
}

static uint16_t rx_level(const ndm_char_port *pt)
{
    return (pt->cfg.ops->rx_level != NULL) ? pt->cfg.ops->rx_level(pt->cfg.ctx, pt->cfg.line) : 0u;
}

/* Taken by the controller and not granted back yet (see the invariant). */
static uint16_t rx_freed(const ndm_char_port *pt)
{
    uint32_t used = (uint32_t)pt->rx_granted + rx_level(pt);
    return (used >= pt->cfg.rx_window) ? 0u : (uint16_t)(pt->cfg.rx_window - used);
}

static void tell_owner(ndm_char_port *pt, bool to_link)
{
    if (pt->cfg.ops != NULL && pt->cfg.ops->owner != NULL)
        pt->cfg.ops->owner(pt->cfg.ctx, pt->cfg.line, to_link);
}

static void result_push(ndm_char_link *l, uint8_t tag, uint8_t status, uint8_t value)
{
    ndm_char_result *r;

    if (l->res_count >= NDM_CHAR_RESULTS)
    {
        l->stats.res_lost++;
        return;
    }
    r = &l->res[(l->res_head + l->res_count) % NDM_CHAR_RESULTS];
    r->type   = NDM_LINK_MSG_CHAR_RESULT;
    r->tag    = tag;
    r->status = status;
    r->value  = value;
    l->res_count++;
}

/* The link loses the port (client gone, console took it, peer reset).
 * Bytes already in the controller's ring stay there: they were typed. */
static void link_drop(ndm_char_port *pt, uint8_t new_owner)
{
    pt->rx_granted = 0u;
    pt->tx_credit  = 0u;
    pt->owner     = new_owner;
    tell_owner(pt, false);
}

void ndm_char_init(ndm_char_link *l)
{
    memset(l, 0, sizeof(*l));
}

uint8_t ndm_char_add_port(ndm_char_link *l, const ndm_char_port_cfg *cfg)
{
    ndm_char_port *pt;

    if (l->count >= NDM_CHAR_MAX_PORTS || cfg == NULL || cfg->ops == NULL)
        return 0u;
    if ((cfg->caps & NDM_CHAR_CAP_INPUT) != 0u &&
        (cfg->ops->rx_put == NULL || cfg->ops->rx_level == NULL || cfg->rx_window == 0u))
        return 0u;   /* an input port needs a ring to put bytes in */
    pt = &l->port[l->count];
    memset(pt, 0, sizeof(*pt));
    pt->cfg = *cfg;
    pt->cfg.name[NDM_CHAR_NAME_MAX - 1u] = '\0';
    pt->owner        = NDM_CHAR_FREE;
    pt->close_reason = NO_CLOSE;
    l->count++;
    return l->count;
}

/* ---- received messages ---------------------------------------------------- */

static void on_open(ndm_char_link *l, const ndm_link_msg *m)
{
    ndm_char_port *pt;
    uint8_t flags;

    if (m->len < 1u)
    {
        l->stats.bad_msg++;
        result_push(l, m->tag, NDM_LINK_ERR_BAD_DATA, 0u);
        return;
    }
    flags = (m->len >= 2u) ? m->data[1] : 0u;
    pt = port_at(l, m->data[0]);
    if (pt == NULL || pt->owner == NDM_CHAR_UNAVAILABLE)
    {
        result_push(l, m->tag, NDM_LINK_ERR_NOT_FOUND, m->data[0]);
        return;
    }
    if (pt->owner == NDM_CHAR_LINK ||
        (pt->owner == NDM_CHAR_CONSOLE && (flags & NDM_CHAR_OPEN_TAKEOVER) == 0u))
    {
        result_push(l, m->tag, NDM_LINK_ERR_IN_USE, m->data[0]);
        return;
    }
    /* Free, or taken from the console on request. The ESP's grant to us is
     * implied (NDM_CHAR_ESP_WINDOW); ours to the ESP starts at 0 and the
     * first CHAR_CREDIT, sent right after this reply, gives the room in the
     * ring (bytes the console typed may still be in it). */
    pt->owner        = NDM_CHAR_LINK;
    pt->tx_credit    = NDM_CHAR_ESP_WINDOW;
    pt->rx_granted   = 0u;
    pt->close_reason = NO_CLOSE;
    tell_owner(pt, true);
    result_push(l, m->tag, 0u, m->data[0]);
}

static void on_close(ndm_char_link *l, const ndm_link_msg *m)
{
    ndm_char_port *pt;

    if (m->len < 1u || (pt = port_at(l, m->data[0])) == NULL)
    {
        l->stats.bad_msg++;
        return;
    }
    if (pt->owner == NDM_CHAR_LINK)
        link_drop(pt, NDM_CHAR_FREE);
    /* A CLOSE for a port the link no longer has crossed our own CLOSE: nothing to do. */
}

static void on_data(ndm_char_link *l, const ndm_link_msg *m)
{
    ndm_char_port *pt;
    uint16_t i;

    if (m->len < 1u || (pt = port_at(l, m->data[0])) == NULL)
    {
        l->stats.bad_msg++;
        return;
    }
    if (pt->owner != NDM_CHAR_LINK)
    {
        l->stats.rx_not_open += (uint32_t)(m->len - 1u);
        return;
    }
    for (i = 1u; i < m->len; i++)
    {
        if (pt->rx_granted == 0u || (pt->cfg.caps & NDM_CHAR_CAP_INPUT) == 0u ||
            !pt->cfg.ops->rx_put(pt->cfg.ctx, pt->cfg.line, m->data[i]))
        {
            l->stats.rx_overrun++;
            continue;
        }
        pt->rx_granted--;
        l->stats.rx_bytes++;
    }
}

static void on_credit(ndm_char_link *l, const ndm_link_msg *m)
{
    ndm_char_port *pt;
    uint32_t c;

    if (m->len < 3u || (pt = port_at(l, m->data[0])) == NULL)
    {
        l->stats.bad_msg++;
        return;
    }
    if (pt->owner != NDM_CHAR_LINK)
        return;   /* late credit for a closed session */
    c = (uint32_t)pt->tx_credit + rd16(&m->data[1]);
    pt->tx_credit = (c > 0xFFFFu) ? 0xFFFFu : (uint16_t)c;
}

static void on_break(ndm_char_link *l, const ndm_link_msg *m)
{
    ndm_char_port *pt;

    if (m->len < 1u || (pt = port_at(l, m->data[0])) == NULL)
    {
        l->stats.bad_msg++;
        return;
    }
    if (pt->owner == NDM_CHAR_LINK && (pt->cfg.caps & NDM_CHAR_CAP_BREAK) != 0u &&
        pt->cfg.ops->brk != NULL)
        pt->cfg.ops->brk(pt->cfg.ctx, pt->cfg.line);
}

bool ndm_char_handle(ndm_char_link *l, const ndm_link_msg *m)
{
    if ((m->type & 0xF0u) != 0x40u)
        return false;

    switch (m->type)
    {
    case NDM_LINK_MSG_CHAR_OPEN:   on_open(l, m);   break;
    case NDM_LINK_MSG_CHAR_CLOSE:  on_close(l, m);  break;
    case NDM_LINK_MSG_CHAR_DATA:   on_data(l, m);   break;
    case NDM_LINK_MSG_CHAR_CREDIT: on_credit(l, m); break;
    case NDM_LINK_MSG_CHAR_BREAK:  on_break(l, m);  break;
    case NDM_LINK_MSG_CHAR_LIST:
        if (l->list_active)
        {
            result_push(l, m->tag, NDM_LINK_ERR_BUSY, 0u);
        }
        else
        {
            l->list_active = true;
            l->list_tag    = m->tag;
            l->list_next   = 0u;
        }
        break;
    default:
        /* CHAR_PORT, CHAR_RESULT (RP -> ESP only) and unassigned 0x4x. */
        l->stats.bad_msg++;
        result_push(l, m->tag, NDM_LINK_ERR_UNKNOWN_TYPE, 0u);
        break;
    }
    return true;
}

/* ---- towards the ESP ------------------------------------------------------- */

static bool put_port_entry(ndm_link_payload *p, uint8_t tag, uint8_t n, const ndm_char_port *pt)
{
    uint8_t  d[8u + NDM_CHAR_NAME_MAX];
    uint16_t nlen = (uint16_t)strlen(pt->cfg.name);

    d[0] = n;
    d[1] = pt->cfg.cls;
    d[2] = pt->cfg.unit;
    d[3] = pt->cfg.line;
    d[4] = pt->owner;
    d[5] = pt->cfg.caps;
    wr16(&d[6], pt->cfg.iox_base);
    memcpy(&d[8], pt->cfg.name, nlen);
    return ndm_link_msg_put(p, NDM_LINK_MSG_CHAR_PORT, tag, d, (uint16_t)(8u + nlen));
}

void ndm_char_fill(ndm_char_link *l, ndm_link_payload *p)
{
    uint8_t i;

    /* 1. replies */
    while (l->res_count > 0u)
    {
        const ndm_char_result *r = &l->res[l->res_head];
        uint8_t d[2] = { r->status, r->value };

        if (!ndm_link_msg_put(p, r->type, r->tag, d, 2u))
            return;
        l->res_head = (uint8_t)((l->res_head + 1u) % NDM_CHAR_RESULTS);
        l->res_count--;
    }

    /* 2. a CHAR_LIST answer: one CHAR_PORT per port, then CHAR_RESULT */
    while (l->list_active)
    {
        if (l->list_next < l->count)
        {
            if (!put_port_entry(p, l->list_tag, (uint8_t)(l->list_next + 1u),
                                &l->port[l->list_next]))
                return;
            l->list_next++;
        }
        else
        {
            uint8_t d[2] = { 0u, l->count };
            if (!ndm_link_msg_put(p, NDM_LINK_MSG_CHAR_RESULT, l->list_tag, d, 2u))
                return;
            l->list_active = false;
        }
    }

    /* 3. closes and credits */
    for (i = 0u; i < l->count; i++)
    {
        ndm_char_port *pt = &l->port[i];
        uint8_t n = (uint8_t)(i + 1u);

        if (pt->close_reason != NO_CLOSE)
        {
            uint8_t d[2] = { n, pt->close_reason };
            if (!ndm_link_msg_put(p, NDM_LINK_MSG_CHAR_CLOSE, 0u, d, 2u))
                return;
            pt->close_reason = NO_CLOSE;
        }
        if (pt->owner == NDM_CHAR_LINK && (pt->cfg.caps & NDM_CHAR_CAP_INPUT) != 0u)
        {
            /* Grant room back once a quarter of the ring is free again, or
             * at once when the ring is empty, so a slow typist never waits. */
            uint16_t level = rx_level(pt);
            uint16_t freed = rx_freed(pt);

            if (freed > 0u && (freed >= (uint16_t)(pt->cfg.rx_window / 4u) || level == 0u))
            {
                uint8_t d[3];
                d[0] = n;
                wr16(&d[1], freed);
                if (!ndm_link_msg_put(p, NDM_LINK_MSG_CHAR_CREDIT, 0u, d, 3u))
                    return;
                pt->rx_granted = (uint16_t)(pt->rx_granted + freed);
            }
        }
    }

    /* 4. data, round robin so one busy port cannot starve the others */
    for (i = 0u; i < l->count; i++)
    {
        uint8_t        idx = (uint8_t)((l->rr + i) % l->count);
        ndm_char_port *pt  = &l->port[idx];
        uint8_t        d[NDM_LINK_MSG_MAX_DATA];
        uint16_t       room, want, got;

        if (pt->owner != NDM_CHAR_LINK || pt->tx_credit == 0u ||
            (pt->cfg.caps & NDM_CHAR_CAP_OUTPUT) == 0u || pt->cfg.ops->tx_get == NULL)
            continue;
        if (p->len + NDM_LINK_MSG_HDR_SIZE + 2u > NDM_LINK_MAX_PAYLOAD)
            break;   /* not even one byte fits */
        room = (uint16_t)(NDM_LINK_MAX_PAYLOAD - p->len - NDM_LINK_MSG_HDR_SIZE - 1u);
        want = (pt->tx_credit < room) ? pt->tx_credit : room;
        got  = pt->cfg.ops->tx_get(pt->cfg.ctx, pt->cfg.line, &d[1], want);
        if (got == 0u)
            continue;
        if (got > want)
            got = want;   /* a backend that copies too much is a bug; never send past credit */
        d[0] = (uint8_t)(idx + 1u);
        (void)ndm_link_msg_put(p, NDM_LINK_MSG_CHAR_DATA, 0u, d, (uint16_t)(got + 1u));
        pt->tx_credit = (uint16_t)(pt->tx_credit - got);
        l->stats.tx_bytes += got;
    }
    if (l->count > 0u)
        l->rr = (uint8_t)((l->rr + 1u) % l->count);
}

/* ---- the USB console and resets ------------------------------------------- */

bool ndm_char_console_take(ndm_char_link *l, uint8_t port, bool takeover)
{
    ndm_char_port *pt = port_at(l, port);

    if (pt == NULL)
        return false;
    if (pt->owner == NDM_CHAR_FREE || pt->owner == NDM_CHAR_CONSOLE)
    {
        pt->owner = NDM_CHAR_CONSOLE;
        return true;
    }
    if (pt->owner == NDM_CHAR_LINK && takeover)
    {
        link_drop(pt, NDM_CHAR_CONSOLE);
        pt->close_reason = NDM_CHAR_CLOSE_CONSOLE;
        return true;
    }
    return false;
}

void ndm_char_console_release(ndm_char_link *l, uint8_t port)
{
    ndm_char_port *pt = port_at(l, port);

    if (pt != NULL && pt->owner == NDM_CHAR_CONSOLE)
        pt->owner = NDM_CHAR_FREE;
}

void ndm_char_peer_reset(ndm_char_link *l)
{
    uint8_t i;

    for (i = 0u; i < l->count; i++)
    {
        ndm_char_port *pt = &l->port[i];

        pt->close_reason = NO_CLOSE;
        if (pt->owner == NDM_CHAR_LINK)
            link_drop(pt, NDM_CHAR_FREE);
    }
    l->res_head    = 0u;
    l->res_count   = 0u;
    l->list_active = false;
}

uint8_t ndm_char_owner(const ndm_char_link *l, uint8_t port)
{
    if (port == 0u || port > l->count)
        return NDM_CHAR_UNAVAILABLE;
    return l->port[port - 1u].owner;
}
