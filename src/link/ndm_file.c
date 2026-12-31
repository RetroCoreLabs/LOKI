/**************************************************************************
** COMPANION LINK - files on LOKI's SD card. See ndm_file.h.              **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>
#include <string.h>

#include "ndm_file.h"

#define MASK        (NDM_FILE_RING - 1u)
#define DATA_HDR    4u                          /* u32 stream position */
#define DATA_MIN   64u                          /* no crumbs while more is coming */

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* ---- the ring, the same on both ends ---------------------------------------- */

static void ring_in(uint8_t *ring, uint32_t *head, const uint8_t *from, uint32_t n)
{
    uint32_t at = *head & MASK, first = NDM_FILE_RING - at;

    if (first > n)
        first = n;
    memcpy(&ring[at], from, first);
    memcpy(ring, from + first, n - first);
    *head += n;
}

static void ring_out(const uint8_t *ring, uint32_t *tail, uint8_t *to, uint32_t n)
{
    uint32_t at = *tail & MASK, first = NDM_FILE_RING - at;

    if (first > n)
        first = n;
    memcpy(to, &ring[at], first);
    memcpy(to + first, ring, n - first);
    *tail += n;
}

/* As much waiting data as the other end has room for and the frame holds. */
static void data_fill(const uint8_t *ring, uint32_t head, uint32_t *tail, uint32_t room, uint8_t tag,
                      ndm_link_payload *p)
{
    uint8_t  d[NDM_LINK_MSG_MAX_DATA];
    uint32_t n    = head - *tail;
    uint32_t free = NDM_LINK_MAX_PAYLOAD - p->len;
    uint32_t t    = *tail;

    if (n > room - *tail)
        n = room - *tail;
    if (n == 0u || free < NDM_LINK_MSG_HDR_SIZE + DATA_HDR + ((n < DATA_MIN) ? n : DATA_MIN))
        return;
    free -= NDM_LINK_MSG_HDR_SIZE + DATA_HDR;
    if (n > free)
        n = free;
    put32(d, t);
    ring_out(ring, &t, &d[DATA_HDR], n);
    if (ndm_link_msg_put(p, NDM_LINK_MSG_FILE_DATA, tag, d, (uint16_t)(DATA_HDR + n)))
        *tail = t;
}

/* @return false: not the next piece, or more than was allowed. */
static bool data_take(uint8_t *ring, uint32_t *head, uint32_t room, const ndm_link_msg *m)
{
    uint32_t n;

    if (m->len < DATA_HDR)
        return false;
    n = (uint32_t)m->len - DATA_HDR;
    if (get32(m->data) != *head || n > room - *head)
        return false;
    ring_in(ring, head, &m->data[DATA_HDR], n);
    return true;
}

/* ---- names ------------------------------------------------------------------- */

static char low(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c; }

bool ndm_file_path_same(const char *a, const char *b)
{
    while (*a != '\0' && low(*a) == low(*b))
    {
        a++;
        b++;
    }
    return *a == *b;
}

bool ndm_file_path_in(const char *path, const char *dir)
{
    while (*dir != '\0' && low(*path) == low(*dir))
    {
        path++;
        dir++;
    }
    return *dir == '\0' && (*path == '\0' || *path == '/');
}

/* ---- RP2350 end ---------------------------------------------------------------- */

void ndm_file_srv_init(ndm_file_srv *s, const ndm_file_ops *ops, void *ctx)
{
    memset(s, 0, sizeof(*s));
    s->ops = ops;
    s->ctx = ctx;
}

static bool take_path(char *to, const uint8_t *from, uint32_t n)
{
    if (n == 0u || n > NDM_FILE_PATH_MAX || from[0] != (uint8_t)'/' || memchr(from, 0, n) != NULL)
        return false;
    memcpy(to, from, n);
    to[n] = '\0';
    return true;
}

static void refuse(ndm_file_srv *s, uint8_t tag, uint8_t status)
{
    s->refuse_tag    = tag;
    s->refuse_status = status;
    s->refuse_due    = true;
}

/* A new request: checked here, done in ndm_file_srv_work(). */
static void srv_ask(ndm_file_srv *s, const ndm_link_msg *m)
{
    bool ok;

    if (s->state != NDM_FS_IDLE)
    {
        refuse(s, m->tag, NDM_LINK_ERR_BUSY);
        return;
    }
    switch (m->type)
    {
    case NDM_LINK_MSG_FILE_OPEN:                /* u8 mode, u32 start, path */
        ok = m->len > 5u && m->data[0] >= NDM_FILE_READ && m->data[0] <= NDM_FILE_LIST &&
             take_path(s->path, &m->data[5], (uint32_t)m->len - 5u);
        if (ok)
        {
            s->mode  = m->data[0];
            s->start = get32(&m->data[1]);
        }
        break;
    case NDM_LINK_MSG_FILE_RENAME:              /* u8 length, old, new */
        ok = m->len > 1u && m->data[0] < m->len - 1u && take_path(s->path, &m->data[1], m->data[0]) &&
             take_path(s->path2, &m->data[1u + m->data[0]], (uint32_t)m->len - 1u - m->data[0]);
        break;
    default:                                    /* path */
        ok = take_path(s->path, m->data, m->len);
        break;
    }
    if (!ok)
    {
        refuse(s, m->tag, NDM_LINK_ERR_BAD_DATA);
        return;
    }
    s->type    = m->type;
    s->tag     = m->tag;
    s->drop    = false;
    s->closing = false;
    s->keep    = false;
    s->status  = 0u;
    s->head    = 0u;
    s->tail    = 0u;
    s->room    = 0u;
    s->opened_due = false;
    s->state   = NDM_FS_ASKED;
}

bool ndm_file_srv_handle(ndm_file_srv *s, const ndm_link_msg *m)
{
    /* ENDING too: the file is read to its end, but its last pieces still wait
     * here for room, or for the other end to say it does not want them. */
    bool mine = (s->state == NDM_FS_STREAM || s->state == NDM_FS_ENDING) && m->tag == s->tag && !s->closing;

    switch (m->type)
    {
    case NDM_LINK_MSG_FILE_OPEN:
    case NDM_LINK_MSG_FILE_STAT:
    case NDM_LINK_MSG_FILE_DELETE:
    case NDM_LINK_MSG_FILE_RENAME:
    case NDM_LINK_MSG_FILE_MKDIR:
        srv_ask(s, m);
        return true;
    case NDM_LINK_MSG_FILE_DATA:
        if (mine && s->state == NDM_FS_STREAM && s->mode == NDM_FILE_WRITE &&
            !data_take(s->ring, &s->head, s->room, m))
        {
            s->status  = NDM_LINK_ERR_BAD_DATA; /* a gap: the file cannot be right */
            s->closing = true;
            s->keep    = false;
        }
        return true;
    case NDM_LINK_MSG_FILE_ROOM:
        if (mine && m->len >= 4u && s->mode != NDM_FILE_WRITE)
            s->room = get32(m->data);
        return true;
    case NDM_LINK_MSG_FILE_CLOSE:
        if (mine)
        {
            s->closing = true;
            s->keep    = m->len >= 1u && m->data[0] == 1u;
        }
        return true;
    default:
        return false;
    }
}

void ndm_file_srv_fill(ndm_file_srv *s, ndm_link_payload *p)
{
    uint8_t d[9];

    if (s->refuse_due && ndm_link_msg_put(p, NDM_LINK_MSG_FILE_RESULT, s->refuse_tag, &s->refuse_status, 1u))
        s->refuse_due = false;
    if ((s->state != NDM_FS_STREAM && s->state != NDM_FS_ENDING) || s->drop)
        return;
    if (s->opened_due)
    {
        d[0] = s->info.flags;
        put32(&d[1], s->info.size);
        put32(&d[5], s->info.time);
        if (!ndm_link_msg_put(p, NDM_LINK_MSG_FILE_OPENED, s->tag, d, 9u))
            return;
        s->opened_due = false;
    }
    if (s->type == NDM_LINK_MSG_FILE_OPEN && s->mode != NDM_FILE_WRITE && !s->closing)
        data_fill(s->ring, s->head, &s->tail, s->room, s->tag, p);
    else if (s->state == NDM_FS_STREAM && !s->closing && s->tail + NDM_FILE_RING != s->room)
    {
        put32(d, s->tail + NDM_FILE_RING);
        if (ndm_link_msg_put(p, NDM_LINK_MSG_FILE_ROOM, s->tag, d, 4u))
            s->room = s->tail + NDM_FILE_RING;
    }
    if (s->state == NDM_FS_ENDING && (s->closing || s->mode == NDM_FILE_WRITE || s->head == s->tail) &&
        ndm_link_msg_put(p, NDM_LINK_MSG_FILE_RESULT, s->tag, &s->status, 1u))
        s->state = NDM_FS_IDLE;
}

void ndm_file_srv_peer_reset(ndm_file_srv *s)
{
    s->refuse_due = false;
    if (s->state == NDM_FS_ENDING)
        s->state = NDM_FS_IDLE;
    else if (s->state != NDM_FS_IDLE)
        s->drop = true;                         /* the worker closes the file */
}

/* The worker is done with the card for this operation. */
static void srv_over(ndm_file_srv *s, uint8_t status)
{
    s->ops->lock(s->ctx);
    if (s->status == 0u)
        s->status = status;
    s->state = s->drop ? NDM_FS_IDLE : NDM_FS_ENDING;
    s->ops->unlock(s->ctx);
    s->ops->changed(s->ctx);
}

static void srv_start(ndm_file_srv *s)
{
    uint8_t rc;

    /* The request's fields stay as they are until the state changes. */
    memset(&s->info, 0, sizeof(s->info));
    s->ops->wait_turn(s->ctx);
    switch (s->type)
    {
    case NDM_LINK_MSG_FILE_OPEN:
        rc = s->ops->open(s->ctx, s->mode, s->start, s->path, &s->info);
        if (rc == 0u)
        {
            s->is_open = true;
            s->ops->lock(s->ctx);
            s->opened_due = true;
            s->state      = NDM_FS_STREAM;
            s->ops->unlock(s->ctx);
            s->ops->changed(s->ctx);
            return;
        }
        s->mode = NDM_FILE_READ;                /* nothing open: only the result */
        break;
    case NDM_LINK_MSG_FILE_STAT:
        rc = s->ops->stat(s->ctx, s->path, &s->info);
        s->opened_due = rc == 0u;
        break;
    case NDM_LINK_MSG_FILE_DELETE:
        rc = s->ops->remove(s->ctx, s->path);
        break;
    case NDM_LINK_MSG_FILE_RENAME:
        rc = s->ops->rename(s->ctx, s->path, s->path2);
        break;
    default:
        rc = s->ops->mkdir(s->ctx, s->path);
        break;
    }
    srv_over(s, rc);
}

static void srv_close(ndm_file_srv *s, uint8_t status)
{
    uint8_t rc;
    bool    keep;

    s->ops->lock(s->ctx);
    keep = s->keep && !s->drop && s->status == 0u && status == 0u;
    s->ops->unlock(s->ctx);
    rc = s->ops->close(s->ctx, keep);
    s->is_open = false;
    srv_over(s, (status != 0u) ? status : rc);
}

/* Folder entries into the ring, one card access each. */
static bool work_list(ndm_file_srv *s)
{
    static ndm_file_info e;                     /* one server, one worker */
    uint8_t  h[NDM_FILE_ENTRY_HDR];
    uint32_t n;
    uint8_t  rc;

    s->ops->wait_turn(s->ctx);
    memset(&e, 0, sizeof(e));
    rc = s->ops->next(s->ctx, &e);
    if (rc != 0u || e.name[0] == '\0')
    {
        srv_close(s, rc);
        return true;
    }
    n    = (uint32_t)strlen(e.name);
    h[0] = e.flags;
    put32(&h[1], e.size);
    put32(&h[5], e.time);
    h[9] = (uint8_t)n;
    s->ops->lock(s->ctx);
    ring_in(s->ring, &s->head, h, sizeof(h));
    ring_in(s->ring, &s->head, (const uint8_t *)e.name, n);
    s->ops->unlock(s->ctx);
    s->ops->changed(s->ctx);
    return true;
}

bool ndm_file_srv_work(ndm_file_srv *s)
{
    ndm_file_srv_state st;
    uint32_t           used, at, n = 0u;
    bool               closing, drop;
    uint8_t            rc;

    s->ops->lock(s->ctx);
    st      = s->state;
    used    = s->head - s->tail;
    closing = s->closing;
    drop    = s->drop;
    s->ops->unlock(s->ctx);

    if (st == NDM_FS_ASKED)
    {
        srv_start(s);
        return true;
    }
    if (st != NDM_FS_STREAM)
        return false;
    if (drop || (closing && (s->mode != NDM_FILE_WRITE || !s->keep)))
    {
        srv_close(s, 0u);
        return true;
    }
    if (s->mode == NDM_FILE_LIST)
        return NDM_FILE_RING - used >= NDM_FILE_ENTRY_MAX && work_list(s);

    if (s->mode == NDM_FILE_READ)
    {
        /* Whole chunks only, so each lies in one piece in the ring. */
        if (NDM_FILE_RING - used < NDM_FILE_CHUNK)
            return false;
        s->ops->wait_turn(s->ctx);
        at = s->head & MASK;                    /* only this task moves head */
        rc = s->ops->read(s->ctx, &s->ring[at], NDM_FILE_CHUNK, &n);
        s->ops->lock(s->ctx);
        s->head += n;
        s->ops->unlock(s->ctx);
        s->ops->changed(s->ctx);
        if (rc != 0u || n < NDM_FILE_CHUNK)     /* wrong, or the end of the file */
            srv_close(s, rc);
        return true;
    }

    if (used < NDM_FILE_CHUNK && !closing)
        return false;
    n = (used < NDM_FILE_CHUNK) ? used : NDM_FILE_CHUNK;
    if (n == 0u)
    {
        srv_close(s, 0u);
        return true;
    }
    s->ops->wait_turn(s->ctx);
    at = s->tail & MASK;                        /* only this task moves tail */
    rc = s->ops->write(s->ctx, &s->ring[at], n);
    s->ops->lock(s->ctx);
    s->tail += n;
    s->ops->unlock(s->ctx);
    s->ops->changed(s->ctx);
    if (rc != 0u)
        srv_close(s, rc);
    return true;
}

/* ---- ESP32 end ------------------------------------------------------------------ */

void ndm_file_cli_init(ndm_file_cli *c)
{
    memset(c, 0, sizeof(*c));
}

static bool cli_begin(ndm_file_cli *c, uint8_t type)
{
    if (c->state == NDM_FC_WAIT || c->state == NDM_FC_STREAM)
        return false;
    c->tag = (uint8_t)(c->tag + 1u);
    if (c->tag == 0u)
        c->tag = 1u;
    c->type       = type;
    c->mode       = 0u;
    c->state      = NDM_FC_WAIT;
    c->status     = 0u;
    c->due        = true;
    c->req_len    = 0u;
    c->close_due  = false;
    c->close_sent = false;
    c->head       = 0u;
    c->tail       = 0u;
    c->room       = 0u;
    c->room_sent  = 0u;
    memset(&c->info, 0, sizeof(c->info));
    return true;
}

static bool cli_path(ndm_file_cli *c, const char *path)
{
    size_t n = strlen(path);

    if (n == 0u || n > NDM_FILE_PATH_MAX)
    {
        c->state  = NDM_FC_ENDED;
        c->status = NDM_LINK_ERR_BAD_DATA;
        c->due    = false;
        return true;                            /* started, and over at once */
    }
    memcpy(&c->req[c->req_len], path, n);
    c->req_len = (uint16_t)(c->req_len + n);
    return true;
}

bool ndm_file_cli_open(ndm_file_cli *c, ndm_file_mode mode, uint32_t start, const char *path)
{
    if (!cli_begin(c, NDM_LINK_MSG_FILE_OPEN))
        return false;
    c->mode   = (uint8_t)mode;
    c->req[0] = (uint8_t)mode;
    put32(&c->req[1], start);
    c->req_len = 5u;
    return cli_path(c, path);
}

bool ndm_file_cli_stat(ndm_file_cli *c, const char *path)
{
    return cli_begin(c, NDM_LINK_MSG_FILE_STAT) && cli_path(c, path);
}

bool ndm_file_cli_remove(ndm_file_cli *c, const char *path)
{
    return cli_begin(c, NDM_LINK_MSG_FILE_DELETE) && cli_path(c, path);
}

bool ndm_file_cli_mkdir(ndm_file_cli *c, const char *path)
{
    return cli_begin(c, NDM_LINK_MSG_FILE_MKDIR) && cli_path(c, path);
}

bool ndm_file_cli_rename(ndm_file_cli *c, const char *from, const char *to)
{
    if (!cli_begin(c, NDM_LINK_MSG_FILE_RENAME))
        return false;
    c->req[0]  = (uint8_t)strlen(from);
    c->req_len = 1u;
    (void)cli_path(c, from);
    return c->state == NDM_FC_ENDED || cli_path(c, to);
}

size_t ndm_file_cli_read(ndm_file_cli *c, uint8_t *to, size_t n)
{
    uint32_t have = c->head - c->tail;

    if (c->mode == NDM_FILE_WRITE)
        return 0u;
    if (n > have)
        n = have;
    ring_out(c->ring, &c->tail, to, (uint32_t)n);
    return n;
}

size_t ndm_file_cli_waiting(const ndm_file_cli *c)
{
    return (c->mode == NDM_FILE_WRITE) ? 0u : (size_t)(c->head - c->tail);
}

size_t ndm_file_cli_write(ndm_file_cli *c, const uint8_t *from, size_t n)
{
    uint32_t free = NDM_FILE_RING - (c->head - c->tail);

    if (c->state != NDM_FC_STREAM || c->mode != NDM_FILE_WRITE || c->close_due || c->close_sent)
        return 0u;
    if (n > free)
        n = free;
    ring_in(c->ring, &c->head, from, (uint32_t)n);
    return n;
}

void ndm_file_cli_close(ndm_file_cli *c, bool keep)
{
    if ((c->state != NDM_FC_WAIT && c->state != NDM_FC_STREAM) || c->close_sent)
        return;
    c->close_due  = true;
    c->close_keep = keep;
    if (!keep)
        c->tail = c->head;                      /* what waits here is not wanted */
}

static void cli_end(ndm_file_cli *c, uint8_t status)
{
    c->state     = NDM_FC_ENDED;
    c->status    = status;
    c->due       = false;
    c->close_due = false;
}

bool ndm_file_cli_handle(ndm_file_cli *c, const ndm_link_msg *m)
{
    if (m->type < NDM_LINK_MSG_FILE_OPEN || m->type > NDM_LINK_MSG_FILE_RESULT)
        return false;
    if ((c->state != NDM_FC_WAIT && c->state != NDM_FC_STREAM) || m->tag != c->tag)
        return true;                            /* old */
    switch (m->type)
    {
    case NDM_LINK_MSG_FILE_OPENED:
        if (m->len >= 9u)
        {
            c->info.flags = m->data[0];
            c->info.size  = get32(&m->data[1]);
            c->info.time  = get32(&m->data[5]);
            if (c->type == NDM_LINK_MSG_FILE_OPEN)
                c->state = NDM_FC_STREAM;
        }
        break;
    case NDM_LINK_MSG_FILE_DATA:
        if (c->close_due || c->close_sent)
            break;                              /* given up: not wanted */
        if (!data_take(c->ring, &c->head, c->room_sent, m))
            ndm_file_cli_close(c, false);
        break;
    case NDM_LINK_MSG_FILE_ROOM:
        if (m->len >= 4u)
            c->room = get32(m->data);
        break;
    case NDM_LINK_MSG_FILE_RESULT:
        cli_end(c, (m->len >= 1u) ? m->data[0] : (uint8_t)NDM_LINK_ERR_BAD_DATA);
        break;
    default:
        break;
    }
    return true;
}

void ndm_file_cli_fill(ndm_file_cli *c, ndm_link_payload *p)
{
    uint8_t d[4];

    if (c->due && ndm_link_msg_put(p, c->type, c->tag, c->req, c->req_len))
        c->due = false;
    if (c->state != NDM_FC_STREAM || c->close_sent)
        return;
    if (c->mode == NDM_FILE_WRITE)
        data_fill(c->ring, c->head, &c->tail, c->room, c->tag, p);
    else if (!c->close_due && (c->room_sent == 0u || c->tail + NDM_FILE_RING - c->room_sent >= NDM_FILE_RING / 4u))
    {
        put32(d, c->tail + NDM_FILE_RING);      /* not for every few bytes taken */
        if (ndm_link_msg_put(p, NDM_LINK_MSG_FILE_ROOM, c->tag, d, 4u))
            c->room_sent = c->tail + NDM_FILE_RING;
    }
    if (c->close_due && (c->mode != NDM_FILE_WRITE || c->head == c->tail))
    {
        d[0] = c->close_keep ? 1u : 0u;
        if (ndm_link_msg_put(p, NDM_LINK_MSG_FILE_CLOSE, c->tag, d, 1u))
        {
            c->close_due  = false;
            c->close_sent = true;
        }
    }
}

void ndm_file_cli_peer_reset(ndm_file_cli *c)
{
    if (c->state == NDM_FC_WAIT || c->state == NDM_FC_STREAM)
        cli_end(c, NDM_FC_LINK_LOST);
}

/* ---- for the servers on top of it ------------------------------------------------ */

bool ndm_file_path_make(char *out, const char *cwd, const char *typed)
{
    char   full[2u * NDM_FILE_PATH_MAX + 2u];
    size_t len = 0u, i = 0u, n;

    if (strlen(typed) > NDM_FILE_PATH_MAX)
        return false;
    snprintf(full, sizeof(full), "%s/%s", (typed[0] == '/') ? "" : cwd, typed);
    out[0] = '\0';
    while (full[i] != '\0')
    {
        while (full[i] == '/')
            i++;
        for (n = 0u; full[i + n] != '\0' && full[i + n] != '/'; n++)
            if ((unsigned char)full[i + n] < 32u || full[i + n] == '\\')
                return false;                   /* the card's code takes \ for / */
        if (n == 2u && full[i] == '.' && full[i + 1u] == '.')
        {
            while (len > 0u && out[--len] != '/')
                ;
        }
        else if (n > 0u && !(n == 1u && full[i] == '.'))
        {
            if (len + 1u + n > NDM_FILE_PATH_MAX)
                return false;
            out[len++] = '/';
            memcpy(&out[len], &full[i], n);
            len += n;
        }
        out[len] = '\0';
        i += n;
    }
    if (len == 0u)
        strcpy(out, "/");
    return true;
}

const char *ndm_file_why(uint8_t status)
{
    switch (status)
    {
    case NDM_LINK_ERR_BUSY:      return "the card is busy with something else, try again";
    case NDM_LINK_ERR_IN_USE:    return "in use by LOKI: eject the image first";
    case NDM_LINK_ERR_NOT_FOUND: return "not found";
    case NDM_LINK_ERR_READ_ONLY: return "write protected";
    case NDM_LINK_ERR_FULL:      return "the card is full";
    case NDM_LINK_ERR_EXISTS:    return "exists already, or the folder is not empty";
    case NDM_LINK_ERR_NO_CARD:   return "no SD card in LOKI";
    case NDM_LINK_ERR_BAD_DATA:  return "bad name";
    case NDM_FC_LINK_LOST:       return "LOKI restarted";
    default:                     return "the card gave an error";
    }
}

/* An entry is taken out of the ring only when its last byte is in. */
bool ndm_file_cli_entry(ndm_file_cli *c, ndm_file_info *e)
{
    uint8_t h[NDM_FILE_ENTRY_HDR];
    uint8_t name_len;

    if (ndm_file_cli_waiting(c) < sizeof(h))
        return false;
    name_len = c->ring[(c->tail + 9u) & (NDM_FILE_RING - 1u)];
    if (ndm_file_cli_waiting(c) < sizeof(h) + name_len)
        return false;
    (void)ndm_file_cli_read(c, h, sizeof(h));
    (void)ndm_file_cli_read(c, (uint8_t *)e->name, name_len);
    e->name[name_len] = '\0';
    e->flags = h[0];
    e->size  = get32(&h[1]);
    e->time  = get32(&h[5]);
    return true;
}

int ndm_file_ls_line(char *to, size_t cap, const ndm_file_info *e)
{
    static const char MON[12][4] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                     "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    unsigned month = (unsigned)(e->time >> 21) & 15u;
    unsigned day   = (unsigned)(e->time >> 16) & 31u;

    return snprintf(to, cap, "%s 1 loki loki %10lu %s %2u %5u %s",
                    (e->flags & NDM_FILE_IS_FOLDER) ? "drwxr-xr-x"
                    : (e->flags & (NDM_FILE_IS_RO | NDM_FILE_IS_USED)) ? "-r--r--r--" : "-rw-r--r--",
                    (unsigned long)e->size, MON[(month >= 1u && month <= 12u) ? month - 1u : 0u],
                    (day != 0u) ? day : 1u, 1980u + (unsigned)(e->time >> 25), e->name);
}
