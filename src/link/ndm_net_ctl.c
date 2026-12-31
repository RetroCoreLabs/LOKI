/**************************************************************************
** COMPANION LINK - the ESP32-S3's Wi-Fi settings. See ndm_net_ctl.h.     **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <string.h>

#include "ndm_net_ctl.h"

#define STATE_HDR 7u    /* state, reason, rssi, ip[4]; then the name          */
#define FOUND_HDR 2u    /* rssi, flags; then the name                         */
#define FOUND_SECURED 0x01u
#define PONG_LEN  7u    /* answered, ms (u16), ip[4]                          */
#define PROGRESS_LEN 8u /* done, total (u32 each)                             */

static void put_u32(uint8_t *to, uint32_t v)
{
    to[0] = (uint8_t)v;
    to[1] = (uint8_t)(v >> 8);
    to[2] = (uint8_t)(v >> 16);
    to[3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* A name from a message: not zero-ended there. */
static void take_ssid(char *to, const uint8_t *from, uint16_t n)
{
    if (n > NDM_NET_SSID_MAX)
        n = NDM_NET_SSID_MAX;
    memcpy(to, from, n);
    to[n] = '\0';
}

/* ---- RP2350 end ----------------------------------------------------------- */

static void cli_end(ndm_net_cli *c, uint8_t status, uint8_t reason)
{
    c->state  = NDM_NET_CLI_ENDED;
    c->status = status;
    c->reason = reason;
    c->due    = false;
    c->stop_due = false;
    memset(c->req, 0, sizeof(c->req));          /* it may hold a password */
}

void ndm_net_cli_init(ndm_net_cli *c)
{
    memset(c, 0, sizeof(*c));
}

static bool cli_begin(ndm_net_cli *c, uint8_t type)
{
    if (c->state == NDM_NET_CLI_RUNNING)
        return false;
    c->tag     = (uint8_t)(c->tag + 1u);
    if (c->tag == 0u)
        c->tag = 1u;                            /* 0 means "unsolicited" */
    c->type    = type;
    c->state   = NDM_NET_CLI_RUNNING;
    c->status  = NDM_NET_OK;
    c->reason  = 0u;
    c->req_len = 0u;
    c->due     = true;
    return true;
}

bool ndm_net_cli_get(ndm_net_cli *c)
{
    return cli_begin(c, NDM_LINK_MSG_NET_GET);
}

bool ndm_net_cli_scan(ndm_net_cli *c)
{
    if (!cli_begin(c, NDM_LINK_MSG_NET_SCAN))
        return false;
    c->n_found = 0u;
    return true;
}

bool ndm_net_cli_forget(ndm_net_cli *c)
{
    return cli_begin(c, NDM_LINK_MSG_NET_FORGET);
}

bool ndm_net_cli_join(ndm_net_cli *c, const char *ssid, const char *pass)
{
    size_t ns = strlen(ssid), np = strlen(pass);

    if (ns == 0u || ns > NDM_NET_SSID_MAX || np > NDM_NET_PASS_MAX)
        return false;
    if (!cli_begin(c, NDM_LINK_MSG_NET_JOIN))
        return false;
    c->req[0] = (uint8_t)ns;
    memcpy(&c->req[1], ssid, ns);
    memcpy(&c->req[1u + ns], pass, np);
    c->req_len = (uint16_t)(1u + ns + np);
    return true;
}

bool ndm_net_cli_ping(ndm_net_cli *c, const char *host)
{
    size_t n = strlen(host);

    if (n == 0u || n > NDM_NET_HOST_MAX || !cli_begin(c, NDM_LINK_MSG_NET_PING))
        return false;
    memcpy(c->req, host, n);
    c->req_len = (uint16_t)n;
    c->n_pong  = 0u;
    return true;
}

bool ndm_net_cli_fetch(ndm_net_cli *c, const char *url, const char *file)
{
    size_t nu = strlen(url), nf = strlen(file);

    if (nu == 0u || nu > NDM_NET_URL_MAX || nf == 0u || nf > NDM_NET_FILE_MAX ||
        !cli_begin(c, NDM_LINK_MSG_NET_FETCH))
        return false;
    c->req[0] = (uint8_t)nu;
    memcpy(&c->req[1], url, nu);
    memcpy(&c->req[1u + nu], file, nf);
    c->req_len = (uint16_t)(1u + nu + nf);
    c->done    = 0u;
    c->total   = 0u;
    return true;
}

void ndm_net_cli_stop(ndm_net_cli *c)
{
    if (c->state == NDM_NET_CLI_RUNNING && c->type == NDM_LINK_MSG_NET_FETCH)
        c->stop_due = true;
}

void ndm_net_cli_cancel(ndm_net_cli *c)
{
    if (c->state == NDM_NET_CLI_RUNNING)
        cli_end(c, NDM_NET_CANCELLED, 0u);
}

void ndm_net_cli_fill(ndm_net_cli *c, ndm_link_payload *p)
{
    if (c->due && ndm_link_msg_put(p, c->type, c->tag, c->req, c->req_len))
    {
        c->due = false;
        memset(c->req, 0, sizeof(c->req));
    }
    if (c->stop_due && !c->due && ndm_link_msg_put(p, NDM_LINK_MSG_NET_STOP, c->tag, NULL, 0u))
        c->stop_due = false;
}

bool ndm_net_cli_handle(ndm_net_cli *c, const ndm_link_msg *m)
{
    if (m->type != NDM_LINK_MSG_NET_STATE && m->type != NDM_LINK_MSG_NET_FOUND &&
        m->type != NDM_LINK_MSG_NET_PONG && m->type != NDM_LINK_MSG_NET_PROGRESS &&
        m->type != NDM_LINK_MSG_NET_RESULT)
        return false;
    if (c->state != NDM_NET_CLI_RUNNING || m->tag != c->tag)
        return true;                            /* an older request: ignore */
    if (m->type == NDM_LINK_MSG_NET_STATE && m->len >= STATE_HDR)
    {
        c->net.state  = m->data[0];
        c->net.reason = m->data[1];
        c->net.rssi   = (int8_t)m->data[2];
        memcpy(c->net.ip, &m->data[3], 4u);
        take_ssid(c->net.ssid, &m->data[STATE_HDR], (uint16_t)(m->len - STATE_HDR));
        if (c->type == NDM_LINK_MSG_NET_GET)
            cli_end(c, NDM_NET_OK, 0u);
    }
    else if (m->type == NDM_LINK_MSG_NET_FOUND && m->len > FOUND_HDR)
    {
        if (c->n_found < NDM_NET_FOUND_MAX)
        {
            ndm_net_found *f = &c->found[c->n_found++];

            f->rssi    = (int8_t)m->data[0];
            f->secured = (m->data[1] & FOUND_SECURED) != 0u;
            take_ssid(f->ssid, &m->data[FOUND_HDR], (uint16_t)(m->len - FOUND_HDR));
        }
    }
    else if (m->type == NDM_LINK_MSG_NET_PONG && m->len >= PONG_LEN)
    {
        if (c->n_pong < NDM_NET_PINGS)
        {
            ndm_net_pong *g = &c->pong[c->n_pong++];

            g->ok = m->data[0] != 0u;
            g->ms = (uint16_t)(m->data[1] | (m->data[2] << 8));
            memcpy(g->ip, &m->data[3], 4u);
        }
    }
    else if (m->type == NDM_LINK_MSG_NET_PROGRESS && m->len >= PROGRESS_LEN)
    {
        c->done  = get_u32(&m->data[0]);
        c->total = get_u32(&m->data[4]);
    }
    else if (m->type == NDM_LINK_MSG_NET_RESULT && m->len >= 2u)
    {
        cli_end(c, m->data[0], m->data[1]);
    }
    else
    {
        cli_end(c, NDM_NET_BAD_DATA, 0u);       /* an answer that makes no sense */
    }
    return true;
}

void ndm_net_cli_peer_reset(ndm_net_cli *c)
{
    if (c->state == NDM_NET_CLI_RUNNING)
        cli_end(c, NDM_NET_LINK_LOST, 0u);
}

/* ---- ESP32 end ------------------------------------------------------------ */

void ndm_net_srv_init(ndm_net_srv *s, const ndm_net_ops *ops, void *ctx)
{
    memset(s, 0, sizeof(*s));
    s->ops = ops;
    s->ctx = ctx;
}

void ndm_net_srv_found(ndm_net_srv *s, const char *ssid, int rssi, bool secured)
{
    ndm_net_found f;
    unsigned      i;

    if (ssid[0] == '\0' || strlen(ssid) > NDM_NET_SSID_MAX)
        return;                                 /* hidden: nothing to show */
    memset(&f, 0, sizeof(f));
    strcpy(f.ssid, ssid);
    f.rssi    = (int8_t)((rssi < -128) ? -128 : (rssi > 0) ? 0 : rssi);
    f.secured = secured;
    for (i = 0u; i < s->n_found && strcmp(s->found[i].ssid, ssid) != 0; i++)
        ;
    if (i < s->n_found)
    {
        if (s->found[i].rssi >= f.rssi)
            return;
    }
    else if (s->n_found < NDM_NET_FOUND_MAX)
    {
        s->n_found++;
    }
    else
    {
        i = NDM_NET_FOUND_MAX - 1u;             /* full: the weakest gives way */
        if (s->found[i].rssi >= f.rssi)
            return;
    }
    while (i > 0u && s->found[i - 1u].rssi < f.rssi)
    {
        s->found[i] = s->found[i - 1u];
        i--;
    }
    s->found[i] = f;
}

void ndm_net_srv_pong(ndm_net_srv *s, const uint8_t ip[4], bool ok, uint32_t ms)
{
    ndm_net_pong *g;

    if (!s->wanted || s->n_pong >= NDM_NET_PINGS)
        return;
    g     = &s->pong[s->n_pong++];
    g->ok = ok;
    g->ms = (uint16_t)((ms > 0xFFFFu) ? 0xFFFFu : ms);
    memcpy(g->ip, ip, 4u);
}

void ndm_net_srv_progress(ndm_net_srv *s, uint32_t done, uint32_t total)
{
    if (!s->wanted || !s->fetching)
        return;
    s->done         = done;
    s->total        = total;
    s->progress_due = true;
}

void ndm_net_srv_end(ndm_net_srv *s, uint8_t status, uint8_t reason)
{
    s->working  = false;
    s->fetching = false;
    if (!s->wanted)
        return;                                 /* the RP2350 restarted meanwhile */
    s->wanted     = false;
    s->result[0]  = status;
    s->result[1]  = reason;
    s->result_due = true;
}

static void srv_refuse(ndm_net_srv *s, uint8_t tag, uint8_t status)
{
    s->refuse_tag    = tag;
    s->refuse_status = status;
    s->refuse_due    = true;
}

static void srv_start(ndm_net_srv *s, uint8_t tag)
{
    s->tag        = tag;
    s->working    = true;
    s->wanted     = true;
    s->result_due = false;
    s->n_found    = 0u;
    s->n_sent     = 0u;
    s->n_pong      = 0u;
    s->n_pong_sent = 0u;
    s->fetching     = false;
    s->progress_due = false;
}

static void srv_join(ndm_net_srv *s, const ndm_link_msg *m)
{
    char     ssid[NDM_NET_SSID_MAX + 1u];
    char     pass[NDM_NET_PASS_MAX + 1u];
    uint16_t ns = (m->len > 0u) ? m->data[0] : 0u;
    uint16_t np;

    if (ns == 0u || ns > NDM_NET_SSID_MAX || m->len < 1u + ns || m->len - 1u - ns > NDM_NET_PASS_MAX)
    {
        srv_refuse(s, m->tag, NDM_NET_BAD_DATA);
        return;
    }
    np = (uint16_t)(m->len - 1u - ns);
    take_ssid(ssid, &m->data[1], ns);
    memcpy(pass, &m->data[1u + ns], np);
    pass[np] = '\0';
    srv_start(s, m->tag);
    if (!s->ops->join(s->ctx, ssid, pass))
        ndm_net_srv_end(s, NDM_NET_FAILED, 0u);
    memset(pass, 0, sizeof(pass));
}

static void srv_ping(ndm_net_srv *s, const ndm_link_msg *m)
{
    char host[NDM_NET_HOST_MAX + 1u];

    if (m->len == 0u || m->len > NDM_NET_HOST_MAX)
    {
        srv_refuse(s, m->tag, NDM_NET_BAD_DATA);
        return;
    }
    memcpy(host, m->data, m->len);
    host[m->len] = '\0';
    srv_start(s, m->tag);
    if (!s->ops->ping(s->ctx, host))
        ndm_net_srv_end(s, NDM_NET_FAILED, 0u);
}

static void srv_fetch(ndm_net_srv *s, const ndm_link_msg *m)
{
    char     url[NDM_NET_URL_MAX + 1u];
    char     file[NDM_NET_FILE_MAX + 1u];
    uint16_t nu = (m->len > 0u) ? m->data[0] : 0u;
    uint16_t nf;
    uint8_t  rc;

    if (nu == 0u || nu > NDM_NET_URL_MAX || m->len <= 1u + nu || m->len - 1u - nu > NDM_NET_FILE_MAX)
    {
        srv_refuse(s, m->tag, NDM_NET_BAD_DATA);
        return;
    }
    nf = (uint16_t)(m->len - 1u - nu);
    memcpy(url, &m->data[1], nu);
    url[nu] = '\0';
    memcpy(file, &m->data[1u + nu], nf);
    file[nf] = '\0';
    srv_start(s, m->tag);
    s->fetching = true;
    rc = s->ops->fetch(s->ctx, url, file);
    if (rc != NDM_NET_OK)
        ndm_net_srv_end(s, rc, 0u);
}

bool ndm_net_srv_handle(ndm_net_srv *s, const ndm_link_msg *m)
{
    switch (m->type)
    {
    case NDM_LINK_MSG_NET_GET:                  /* always answered, busy or not */
        s->state_tag = m->tag;
        s->state_due = true;
        return true;
    case NDM_LINK_MSG_NET_SCAN:
    case NDM_LINK_MSG_NET_JOIN:
    case NDM_LINK_MSG_NET_FORGET:
    case NDM_LINK_MSG_NET_PING:
    case NDM_LINK_MSG_NET_FETCH:
        break;
    case NDM_LINK_MSG_NET_STOP:                 /* one that comes too late: nothing to do */
        if (s->fetching && s->wanted && m->tag == s->tag)
            s->ops->stop(s->ctx);
        return true;
    default:
        return false;
    }
    if (s->working)
    {
        srv_refuse(s, m->tag, NDM_NET_BUSY);
    }
    else if (m->type == NDM_LINK_MSG_NET_JOIN)
    {
        srv_join(s, m);
    }
    else if (m->type == NDM_LINK_MSG_NET_PING)
    {
        srv_ping(s, m);
    }
    else if (m->type == NDM_LINK_MSG_NET_FETCH)
    {
        srv_fetch(s, m);
    }
    else if (m->type == NDM_LINK_MSG_NET_SCAN)
    {
        srv_start(s, m->tag);
        if (!s->ops->scan(s->ctx))
            ndm_net_srv_end(s, NDM_NET_FAILED, 0u);
    }
    else
    {
        srv_start(s, m->tag);
        ndm_net_srv_end(s, s->ops->forget(s->ctx) ? NDM_NET_OK : NDM_NET_FAILED, 0u);
    }
    return true;
}

void ndm_net_srv_fill(ndm_net_srv *s, ndm_link_payload *p)
{
    uint8_t d[STATE_HDR + NDM_NET_SSID_MAX];
    size_t  n;

    if (s->state_due)
    {
        ndm_net_state st;

        memset(&st, 0, sizeof(st));
        s->ops->state(s->ctx, &st);
        n    = strlen(st.ssid);
        d[0] = st.state;
        d[1] = st.reason;
        d[2] = (uint8_t)st.rssi;
        memcpy(&d[3], st.ip, 4u);
        memcpy(&d[STATE_HDR], st.ssid, n);
        if (ndm_link_msg_put(p, NDM_LINK_MSG_NET_STATE, s->state_tag, d, (uint16_t)(STATE_HDR + n)))
            s->state_due = false;
    }
    if (s->refuse_due)
    {
        d[0] = s->refuse_status;
        d[1] = 0u;
        if (ndm_link_msg_put(p, NDM_LINK_MSG_NET_RESULT, s->refuse_tag, d, 2u))
            s->refuse_due = false;
    }
    while (s->n_pong_sent < s->n_pong)          /* each as soon as it is known */
    {
        const ndm_net_pong *g = &s->pong[s->n_pong_sent];

        d[0] = g->ok ? 1u : 0u;
        d[1] = (uint8_t)g->ms;
        d[2] = (uint8_t)(g->ms >> 8);
        memcpy(&d[3], g->ip, 4u);
        if (!ndm_link_msg_put(p, NDM_LINK_MSG_NET_PONG, s->tag, d, PONG_LEN))
            return;
        s->n_pong_sent++;
    }
    if (s->progress_due)
    {
        put_u32(&d[0], s->done);
        put_u32(&d[4], s->total);
        if (!ndm_link_msg_put(p, NDM_LINK_MSG_NET_PROGRESS, s->tag, d, PROGRESS_LEN))
            return;                             /* before the result, always */
        s->progress_due = false;
    }
    if (!s->result_due)
        return;
    while (s->n_sent < s->n_found)              /* the list before its result */
    {
        const ndm_net_found *f = &s->found[s->n_sent];

        n    = strlen(f->ssid);
        d[0] = (uint8_t)f->rssi;
        d[1] = f->secured ? FOUND_SECURED : 0u;
        memcpy(&d[FOUND_HDR], f->ssid, n);
        if (!ndm_link_msg_put(p, NDM_LINK_MSG_NET_FOUND, s->tag, d, (uint16_t)(FOUND_HDR + n)))
            return;                             /* the rest in the next frame */
        s->n_sent++;
    }
    if (ndm_link_msg_put(p, NDM_LINK_MSG_NET_RESULT, s->tag, s->result, 2u))
        s->result_due = false;
}

void ndm_net_srv_peer_reset(ndm_net_srv *s)
{
    s->wanted     = false;                      /* the work itself runs on to its end */
    s->state_due  = false;
    s->refuse_due = false;
    s->result_due = false;
    s->n_pong_sent  = s->n_pong;                /* what is not sent yet: drop */
    s->progress_due = false;
    if (s->fetching)
        s->ops->stop(s->ctx);                   /* nobody waits for it, and its file is lost */
}
