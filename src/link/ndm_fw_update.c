/**************************************************************************
** COMPANION LINK - new firmware for the ESP32-S3. See ndm_fw_update.h.   **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <string.h>

#include "ndm_fw_update.h"

#define FW_DATA_HDR   4u      /* FW_DATA: u32 offset before the bytes          */
#define FW_DATA_MIN  64u      /* not worth a message below this, unless the last */

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* ---- RP2350 end ----------------------------------------------------------- */

static void tx_end(ndm_fw_tx *t, uint8_t status)
{
    t->state     = NDM_FW_TX_ENDED;
    t->status    = status;
    t->begin_due = false;
    t->want_len  = 0u;
    t->chunk     = NULL;
}

void ndm_fw_tx_init(ndm_fw_tx *t)
{
    memset(t, 0, sizeof(*t));
}

bool ndm_fw_tx_begin(ndm_fw_tx *t, uint32_t size, uint32_t crc)
{
    uint8_t tag = (uint8_t)(t->tag + 1u);

    if (t->state == NDM_FW_TX_RUNNING || size == 0u)
        return false;
    memset(t, 0, sizeof(*t));
    t->tag       = (tag == 0u) ? 1u : tag;      /* 0 means "unsolicited" */
    t->state     = NDM_FW_TX_RUNNING;
    t->size      = size;
    t->crc       = crc;
    t->begin_due = true;
    return true;
}

bool ndm_fw_tx_needs(const ndm_fw_tx *t, uint32_t *offset, uint32_t *len)
{
    if (t->state != NDM_FW_TX_RUNNING || t->want_len == 0u || t->chunk != NULL)
        return false;
    *offset = t->want_off;
    *len    = t->want_len;
    return true;
}

bool ndm_fw_tx_supply(ndm_fw_tx *t, uint32_t offset, const uint8_t *data, uint32_t len)
{
    uint32_t off = 0u, n = 0u;

    if (!ndm_fw_tx_needs(t, &off, &n) || off != offset || n != len || data == NULL)
        return false;
    t->chunk = data;
    t->sent  = 0u;
    return true;
}

void ndm_fw_tx_cancel(ndm_fw_tx *t)
{
    if (t->state != NDM_FW_TX_RUNNING)
        return;
    tx_end(t, NDM_FW_CANCELLED);
    t->abort_due = true;
}

void ndm_fw_tx_fill(ndm_fw_tx *t, ndm_link_payload *p)
{
    if (t->abort_due && ndm_link_msg_put(p, NDM_LINK_MSG_FW_ABORT, t->tag, NULL, 0u))
        t->abort_due = false;
    if (t->begin_due)
    {
        uint8_t b[8];

        put_u32(&b[0], t->size);
        put_u32(&b[4], t->crc);
        if (ndm_link_msg_put(p, NDM_LINK_MSG_FW_BEGIN, t->tag, b, sizeof(b)))
            t->begin_due = false;
    }
    if (t->chunk != NULL)
    {
        uint8_t  d[NDM_LINK_MSG_MAX_DATA];
        uint32_t left = t->want_len - t->sent;
        uint32_t room;

        if (p->len + NDM_LINK_MSG_HDR_SIZE + FW_DATA_HDR >= NDM_LINK_MAX_PAYLOAD)
            return;
        room = NDM_LINK_MAX_PAYLOAD - p->len - NDM_LINK_MSG_HDR_SIZE - FW_DATA_HDR;
        if (room < FW_DATA_MIN && room < left)
            return;                             /* wait for an emptier frame */
        if (room > left)
            room = left;
        put_u32(d, t->want_off + t->sent);
        memcpy(&d[FW_DATA_HDR], &t->chunk[t->sent], room);
        if (!ndm_link_msg_put(p, NDM_LINK_MSG_FW_DATA, t->tag, d, (uint16_t)(FW_DATA_HDR + room)))
            return;
        t->sent += room;
        if (t->sent == t->want_len)
        {
            t->chunk    = NULL;                 /* the caller's buffer is free again */
            t->want_len = 0u;
        }
    }
}

bool ndm_fw_tx_handle(ndm_fw_tx *t, const ndm_link_msg *m)
{
    if (m->type != NDM_LINK_MSG_FW_READ && m->type != NDM_LINK_MSG_FW_RESULT)
        return false;
    if (t->state != NDM_FW_TX_RUNNING || m->tag != t->tag)
        return true;                            /* an older update: ignore */
    if (m->type == NDM_LINK_MSG_FW_RESULT)
    {
        tx_end(t, (m->len >= 1u) ? m->data[0] : (uint8_t)NDM_FW_SEQUENCE);
        return true;
    }
    if (m->len >= 8u)
    {
        uint32_t off = get_u32(&m->data[0]);
        uint32_t len = get_u32(&m->data[4]);

        if (t->want_len == 0u && len > 0u && len <= NDM_FW_CHUNK && off < t->size && len <= t->size - off)
        {
            t->want_off = off;
            t->want_len = len;
            return true;
        }
    }
    tx_end(t, NDM_FW_SEQUENCE);                 /* a request that makes no sense */
    t->abort_due = true;
    return true;
}

void ndm_fw_tx_peer_reset(ndm_fw_tx *t)
{
    t->abort_due = false;                       /* nobody left to tell */
    if (t->state == NDM_FW_TX_RUNNING)
        tx_end(t, NDM_FW_LINK_LOST);
}

/* ---- ESP32 end ------------------------------------------------------------ */

void ndm_fw_rx_init(ndm_fw_rx *r, const ndm_fw_ops *ops, void *ctx, uint32_t max_size)
{
    memset(r, 0, sizeof(*r));
    r->ops      = ops;
    r->ctx      = ctx;
    r->max_size = max_size;
}

static void rx_drop(ndm_fw_rx *r)
{
    if (r->active)
        r->ops->abort(r->ctx);
    r->active   = false;
    r->read_due = false;
}

static void rx_fail(ndm_fw_rx *r, uint8_t status)
{
    rx_drop(r);
    r->status     = status;
    r->result_due = true;
}

static void rx_ask(ndm_fw_rx *r)
{
    uint32_t left = r->size - r->next;

    r->asked_end = r->next + ((left > NDM_FW_CHUNK) ? NDM_FW_CHUNK : left);
    r->read_due  = true;
}

static void rx_begin(ndm_fw_rx *r, const ndm_link_msg *m)
{
    rx_drop(r);                                 /* a new update replaces an old one */
    r->tag        = m->tag;
    r->result_due = false;
    if (m->len < 8u)
    {
        rx_fail(r, NDM_FW_SEQUENCE);
        return;
    }
    r->size     = get_u32(&m->data[0]);
    r->crc_want = get_u32(&m->data[4]);
    r->crc      = 0u;
    r->next     = 0u;
    if (r->size == 0u || r->size > r->max_size)
    {
        rx_fail(r, NDM_FW_BAD_SIZE);
        return;
    }
    if (!r->ops->begin(r->ctx, r->size))
    {
        rx_fail(r, NDM_FW_FLASH);
        return;
    }
    r->active = true;
    rx_ask(r);
}

static void rx_data(ndm_fw_rx *r, const ndm_link_msg *m)
{
    uint16_t n;

    if (!r->active || m->tag != r->tag)
        return;                                 /* the rest of an update that ended */
    if (m->len <= FW_DATA_HDR)
    {
        rx_fail(r, NDM_FW_SEQUENCE);
        return;
    }
    n = (uint16_t)(m->len - FW_DATA_HDR);
    if (get_u32(m->data) != r->next || r->read_due || n > r->asked_end - r->next)
    {
        rx_fail(r, NDM_FW_SEQUENCE);
        return;
    }
    if (!r->ops->write(r->ctx, &m->data[FW_DATA_HDR], n))
    {
        rx_fail(r, NDM_FW_FLASH);
        return;
    }
    r->crc   = ndm_link_crc32_add(r->crc, &m->data[FW_DATA_HDR], n);
    r->next += n;
    if (r->next < r->asked_end)
        return;
    if (r->next < r->size)
    {
        rx_ask(r);
        return;
    }
    if (r->crc != r->crc_want)
    {
        rx_fail(r, NDM_FW_BAD_CRC);
        return;
    }
    r->active      = false;                     /* finish() closes the slot itself */
    r->finished_ok = r->ops->finish(r->ctx);
    r->status      = r->finished_ok ? NDM_FW_OK : NDM_FW_BAD_IMAGE;
    r->result_due  = true;
}

bool ndm_fw_rx_handle(ndm_fw_rx *r, const ndm_link_msg *m)
{
    switch (m->type)
    {
    case NDM_LINK_MSG_FW_BEGIN:
        if (!r->finished_ok)                    /* about to restart: too late */
            rx_begin(r, m);
        return true;
    case NDM_LINK_MSG_FW_DATA:
        rx_data(r, m);
        return true;
    case NDM_LINK_MSG_FW_ABORT:
        if (m->tag == r->tag)
            rx_drop(r);
        return true;
    default:
        return false;
    }
}

void ndm_fw_rx_fill(ndm_fw_rx *r, ndm_link_payload *p)
{
    if (r->read_due)
    {
        uint8_t b[8];

        put_u32(&b[0], r->next);
        put_u32(&b[4], r->asked_end - r->next);
        if (ndm_link_msg_put(p, NDM_LINK_MSG_FW_READ, r->tag, b, sizeof(b)))
            r->read_due = false;
    }
    if (r->result_due && ndm_link_msg_put(p, NDM_LINK_MSG_FW_RESULT, r->tag, &r->status, 1u))
        r->result_due = false;
}

void ndm_fw_rx_peer_reset(ndm_fw_rx *r)
{
    rx_drop(r);                                 /* half a program is no program */
    r->result_due = false;
}

bool ndm_fw_rx_restart_ready(const ndm_fw_rx *r)
{
    return r->finished_ok && !r->result_due;
}
