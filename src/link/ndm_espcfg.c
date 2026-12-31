/**************************************************************************
** COMPANION LINK - the ESP32-S3's settings. See ndm_espcfg.h.           **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <string.h>

#include "ndm_espcfg.h"

#define PIECE 200u      /* of the text in one message: fits beside others in a frame */

/* ---- RP2350 end ----------------------------------------------------------- */

static void cli_end(ndm_espcfg_cli *c, uint8_t status)
{
    c->state  = NDM_ESPCFG_CLI_ENDED;
    c->status = status;
    c->due    = false;
    memset(c->req, 0, sizeof(c->req));          /* it may hold a password */
}

void ndm_espcfg_cli_init(ndm_espcfg_cli *c)
{
    memset(c, 0, sizeof(*c));
}

bool ndm_espcfg_cli_run(ndm_espcfg_cli *c, unsigned n, const char *const *words)
{
    unsigned i;
    size_t   len = 0u;

    if (c->state == NDM_ESPCFG_CLI_RUNNING || n == 0u || n > NDM_ESPCFG_WORDS_MAX)
        return false;
    for (i = 0u; i < n; i++)
        len += strlen(words[i]) + 1u;
    if (len > NDM_ESPCFG_RUN_MAX)
        return false;
    c->req_len = 0u;
    for (i = 0u; i < n; i++)
    {
        size_t w = strlen(words[i]) + 1u;

        memcpy(&c->req[c->req_len], words[i], w);
        c->req_len = (uint16_t)(c->req_len + w);
    }
    c->tag = (uint8_t)(c->tag + 1u);
    if (c->tag == 0u)
        c->tag = 1u;                            /* 0 means "unsolicited" */
    c->state    = NDM_ESPCFG_CLI_RUNNING;
    c->status   = NDM_ESPCFG_OK;
    c->text_len = 0u;
    c->text[0]  = '\0';
    c->due      = true;
    return true;
}

void ndm_espcfg_cli_cancel(ndm_espcfg_cli *c)
{
    if (c->state == NDM_ESPCFG_CLI_RUNNING)
        cli_end(c, NDM_ESPCFG_CANCELLED);
}

void ndm_espcfg_cli_fill(ndm_espcfg_cli *c, ndm_link_payload *p)
{
    if (c->due && ndm_link_msg_put(p, NDM_LINK_MSG_CFG_RUN, c->tag, c->req, c->req_len))
    {
        c->due = false;
        memset(c->req, 0, sizeof(c->req));
    }
}

bool ndm_espcfg_cli_handle(ndm_espcfg_cli *c, const ndm_link_msg *m)
{
    uint16_t n;

    if (m->type != NDM_LINK_MSG_CFG_TEXT && m->type != NDM_LINK_MSG_CFG_RESULT)
        return false;
    if (c->state != NDM_ESPCFG_CLI_RUNNING || m->tag != c->tag)
        return true;                            /* an older command: ignore */
    if (m->type == NDM_LINK_MSG_CFG_TEXT)
    {
        n = (uint16_t)(NDM_ESPCFG_TEXT_MAX - c->text_len);
        if (m->len < n)
            n = m->len;
        memcpy(&c->text[c->text_len], m->data, n);
        c->text_len = (uint16_t)(c->text_len + n);
        c->text[c->text_len] = '\0';
    }
    else
    {
        cli_end(c, (m->len >= 1u) ? m->data[0] : (uint8_t)NDM_ESPCFG_BAD_DATA);
    }
    return true;
}

void ndm_espcfg_cli_peer_reset(ndm_espcfg_cli *c)
{
    if (c->state == NDM_ESPCFG_CLI_RUNNING)
        cli_end(c, NDM_ESPCFG_LINK_LOST);
}

/* ---- ESP32 end ------------------------------------------------------------ */

void ndm_espcfg_srv_init(ndm_espcfg_srv *s, ndm_espcfg_run_fn run, void *ctx)
{
    memset(s, 0, sizeof(*s));
    s->run = run;
    s->ctx = ctx;
}

void ndm_espcfg_srv_poll(ndm_espcfg_srv *s)
{
    char    *w[NDM_ESPCFG_WORDS_MAX];
    unsigned n = 0u;
    uint16_t at = 0u;
    bool     done;

    if (!s->waiting)
        return;
    s->waiting = false;
    while (at < s->req_len)                     /* checked when it arrived */
    {
        w[n++] = &s->req[at];
        at = (uint16_t)(at + strlen(&s->req[at]) + 1u);
    }
    s->text[0] = '\0';
    done = s->run(s->ctx, n, w, s->text, sizeof(s->text));
    memset(s->req, 0, sizeof(s->req));
    s->text_len  = (uint16_t)strlen(s->text);
    s->text_sent = 0u;
    s->status    = done ? NDM_ESPCFG_OK : NDM_ESPCFG_REFUSED;
    s->answering = true;
}

bool ndm_espcfg_srv_idle(const ndm_espcfg_srv *s)
{
    return !s->waiting && !s->answering && !s->refuse_due;
}

/* 1..WORDS_MAX words, each with its zero byte. */
static bool well_formed(const ndm_link_msg *m)
{
    unsigned words = 0u;
    uint16_t i;

    if (m->len == 0u || m->len > NDM_ESPCFG_RUN_MAX || m->data[m->len - 1u] != 0u)
        return false;
    for (i = 0u; i < m->len; i++)
        words += (m->data[i] == 0u) ? 1u : 0u;
    return words <= NDM_ESPCFG_WORDS_MAX;
}

bool ndm_espcfg_srv_handle(ndm_espcfg_srv *s, const ndm_link_msg *m)
{
    if (m->type != NDM_LINK_MSG_CFG_RUN)
        return false;
    if (s->waiting || s->answering || !well_formed(m))
    {
        s->refuse_tag    = m->tag;
        s->refuse_status = (s->waiting || s->answering) ? NDM_ESPCFG_BUSY : NDM_ESPCFG_BAD_DATA;
        s->refuse_due    = true;
        return true;
    }
    memcpy(s->req, m->data, m->len);
    s->req_len = m->len;
    s->tag     = m->tag;
    s->waiting = true;
    return true;
}

void ndm_espcfg_srv_fill(ndm_espcfg_srv *s, ndm_link_payload *p)
{
    if (s->refuse_due &&
        ndm_link_msg_put(p, NDM_LINK_MSG_CFG_RESULT, s->refuse_tag, &s->refuse_status, 1u))
        s->refuse_due = false;
    if (!s->answering)
        return;
    while (s->text_sent < s->text_len)
    {
        uint16_t n = (uint16_t)(s->text_len - s->text_sent);

        if (n > PIECE)
            n = PIECE;
        if (!ndm_link_msg_put(p, NDM_LINK_MSG_CFG_TEXT, s->tag, &s->text[s->text_sent], n))
            return;                             /* the rest in the next frame */
        s->text_sent = (uint16_t)(s->text_sent + n);
    }
    if (ndm_link_msg_put(p, NDM_LINK_MSG_CFG_RESULT, s->tag, &s->status, 1u))
        s->answering = false;
}

void ndm_espcfg_srv_peer_reset(ndm_espcfg_srv *s)
{
    s->answering  = false;                      /* nobody waits any more; a command that */
    s->refuse_due = false;                      /* has arrived is not run either         */
    s->waiting    = false;
    memset(s->req, 0, sizeof(s->req));
}
