/**************************************************************************
** TELNET - see ndm_telnet.h.                                             **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <string.h>

#include "ndm_telnet.h"

enum { S_DATA = 0, S_IAC, S_OPT, S_SB, S_SB_IAC };

/* Options we take, per side. Index = option number (0..3). */
static bool us_ok(uint8_t opt)
{
    return opt == NDM_TN_OPT_BINARY || opt == NDM_TN_OPT_ECHO || opt == NDM_TN_OPT_SGA;
}

static bool him_ok(uint8_t opt)
{
    return opt == NDM_TN_OPT_BINARY || opt == NDM_TN_OPT_SGA;
}

static void send3(ndm_telnet *t, uint8_t cmd, uint8_t opt)
{
    uint8_t d[3] = { NDM_TN_IAC, cmd, opt };
    if (t->cb != NULL && t->cb->reply != NULL)
        t->cb->reply(t->ctx, d, 3u);
}

void ndm_tn_init(ndm_telnet *t, const ndm_tn_callbacks *cb, void *ctx)
{
    memset(t, 0, sizeof(*t));
    t->cb  = cb;
    t->ctx = ctx;
}

static size_t put3(uint8_t *out, size_t at, size_t cap, uint8_t cmd, uint8_t opt)
{
    if (at + 3u > cap)
        return at;
    out[at]      = NDM_TN_IAC;
    out[at + 1u] = cmd;
    out[at + 2u] = opt;
    return at + 3u;
}

size_t ndm_tn_start(ndm_telnet *t, uint8_t *out, size_t cap)
{
    size_t n = 0u;
    n = put3(out, n, cap, NDM_TN_WILL, NDM_TN_OPT_ECHO);   t->us_asked[NDM_TN_OPT_ECHO]    = true;
    n = put3(out, n, cap, NDM_TN_WILL, NDM_TN_OPT_SGA);    t->us_asked[NDM_TN_OPT_SGA]     = true;
    n = put3(out, n, cap, NDM_TN_WILL, NDM_TN_OPT_BINARY); t->us_asked[NDM_TN_OPT_BINARY]  = true;
    n = put3(out, n, cap, NDM_TN_DO,   NDM_TN_OPT_SGA);    t->him_asked[NDM_TN_OPT_SGA]    = true;
    n = put3(out, n, cap, NDM_TN_DO,   NDM_TN_OPT_BINARY); t->him_asked[NDM_TN_OPT_BINARY] = true;
    return n;
}

/* One complete WILL/WONT/DO/DONT <opt> from the client. Reply only when it
 * changes something, or when it answers nothing we asked (RFC 854). */
static void negotiate(ndm_telnet *t, uint8_t cmd, uint8_t opt)
{
    bool known = opt < 4u;

    switch (cmd)
    {
    case NDM_TN_DO:                      /* the client wants us to do opt */
        if (known && us_ok(opt))
        {
            if (!t->us[opt])
            {
                t->us[opt] = true;
                if (!t->us_asked[opt])
                    send3(t, NDM_TN_WILL, opt);
            }
            t->us_asked[opt] = false;
        }
        else
        {
            send3(t, NDM_TN_WONT, opt);
        }
        break;
    case NDM_TN_DONT:
        if (known && t->us[opt])
        {
            t->us[opt] = false;
            if (!t->us_asked[opt])
                send3(t, NDM_TN_WONT, opt);
        }
        if (known)
            t->us_asked[opt] = false;
        break;
    case NDM_TN_WILL:                    /* the client offers to do opt */
        if (known && him_ok(opt))
        {
            if (!t->him[opt])
            {
                t->him[opt] = true;
                if (!t->him_asked[opt])
                    send3(t, NDM_TN_DO, opt);
            }
            t->him_asked[opt] = false;
        }
        else
        {
            send3(t, NDM_TN_DONT, opt);
        }
        break;
    case NDM_TN_WONT:
        if (known && t->him[opt])
        {
            t->him[opt] = false;
            if (!t->him_asked[opt])
                send3(t, NDM_TN_DONT, opt);
        }
        if (known)
            t->him_asked[opt] = false;
        break;
    default:
        break;
    }
}

static void deliver(ndm_telnet *t, uint8_t b)
{
    /* CR LF and CR NUL from a client in NVT mode are one CR. */
    if (!t->him[NDM_TN_OPT_BINARY])
    {
        if (t->in_cr && (b == 0x0Au || b == 0x00u))
        {
            t->in_cr = false;
            return;
        }
        t->in_cr = (b == 0x0Du);
    }
    if (t->cb != NULL && t->cb->data != NULL)
        t->cb->data(t->ctx, b);
}

void ndm_tn_input(ndm_telnet *t, const uint8_t *in, size_t n)
{
    size_t i;
    for (i = 0u; i < n; i++)
    {
        uint8_t b = in[i];
        switch (t->state)
        {
        case S_DATA:
            if (b == NDM_TN_IAC)
                t->state = S_IAC;
            else
                deliver(t, b);
            break;
        case S_IAC:
            t->state = S_DATA;
            if (b == NDM_TN_IAC)
                deliver(t, b);                       /* IAC IAC = 0xFF */
            else if (b >= NDM_TN_WILL && b <= NDM_TN_DONT)
            {
                t->cmd   = b;
                t->state = S_OPT;
            }
            else if (b == NDM_TN_SB)
                t->state = S_SB;
            else if (b == NDM_TN_BRK)
            {
                if (t->cb != NULL && t->cb->brk != NULL)
                    t->cb->brk(t->ctx);
            }
            /* NOP, GA, AYT, ... : nothing to do */
            break;
        case S_OPT:
            t->state = S_DATA;
            negotiate(t, t->cmd, b);
            break;
        case S_SB:
            if (b == NDM_TN_IAC)
                t->state = S_SB_IAC;
            break;
        case S_SB_IAC:
            t->state = (b == NDM_TN_SE) ? S_DATA : S_SB;   /* IAC IAC inside SB: still SB */
            break;
        default:
            t->state = S_DATA;
            break;
        }
    }
}

size_t ndm_tn_output(ndm_telnet *t, const uint8_t *in, size_t n,
                     uint8_t *out, size_t cap, size_t *taken)
{
    size_t i, o = 0u;
    bool   nvt = !t->us[NDM_TN_OPT_BINARY];

    for (i = 0u; i < n; i++)
    {
        uint8_t b = in[i];
        size_t need = 1u;

        if (b == NDM_TN_IAC)
            need = 2u;
        if (nvt && t->out_cr && b != 0x0Au)
            need++;                                  /* NUL after the CR */
        if (o + need > cap)
            break;
        if (nvt && t->out_cr && b != 0x0Au)
            out[o++] = 0x00u;
        if (b == NDM_TN_IAC)
            out[o++] = NDM_TN_IAC;
        out[o++] = b;
        t->out_cr = nvt && (b == 0x0Du);
    }
    *taken = i;
    return o;
}

bool ndm_tn_us(const ndm_telnet *t, uint8_t opt)
{
    return opt < 4u && t->us[opt];
}

bool ndm_tn_him(const ndm_telnet *t, uint8_t opt)
{
    return opt < 4u && t->him[opt];
}
