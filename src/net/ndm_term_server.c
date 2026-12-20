/**************************************************************************
** TERMINAL SERVER - see ndm_term_server.h.                               **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>
#include <string.h>

#include "ndm_term_server.h"

#define WMASK (NDM_TS_WIRE - 1u)

static ndm_ts_session *sess(ndm_term_server *t, int sid)
{
    if (sid < 0 || sid >= (int)NDM_TS_SESSIONS || t->s[sid].state == NDM_TS_FREE)
        return NULL;
    return &t->s[sid];
}

/* ---- the wire ring ----------------------------------------------------------- */

static uint16_t wire_free(const ndm_ts_session *s) { return (uint16_t)(NDM_TS_WIRE - s->w_len); }

static void wire_put(ndm_ts_session *s, const uint8_t *d, size_t n)
{
    size_t i;
    for (i = 0u; i < n; i++)
    {
        if (s->w_len >= NDM_TS_WIRE)
        {
            s->dropped_text += (uint32_t)(n - i);
            return;
        }
        s->wire[(s->w_head + s->w_len) & WMASK] = d[i];
        s->w_len++;
    }
}

/* Menu text: plain ASCII with \r\n line ends, so nothing needs escaping. */
static void say(ndm_ts_session *s, const char *text) { wire_put(s, (const uint8_t *)text, strlen(text)); }

/* ---- telnet callbacks ----------------------------------------------------------- */

static void on_byte(void *ctx, uint8_t b);   /* below */

static void tn_reply(void *ctx, const uint8_t *d, size_t n)
{
    wire_put((ndm_ts_session *)ctx, d, n);
}

/* The server during ndm_ts_input, for the telnet callbacks (they get the
 * session as their context). One task only, see the header. */
static ndm_term_server *g_t;

static void tn_brk(void *ctx)
{
    ndm_ts_session *s = (ndm_ts_session *)ctx;
    if (s->state == NDM_TS_CONNECTED && g_t != NULL)
        ndm_cc_break(&g_t->cc, s->port);
}

static const ndm_tn_callbacks g_tn_cb = { on_byte, tn_reply, tn_brk };

/* ---- prompts ------------------------------------------------------------------- */

static void login_prompt(ndm_ts_session *s)
{
    const char *p = auth_login_prompt(&s->login);
    if (p != NULL)
        say(s, p);
}

static void menu_prompt(ndm_ts_session *s) { say(s, "LOKI> "); }

static void show_note(ndm_ts_session *s)
{
    AuthLoginNote n = auth_login_take_note(&s->login);
    if (n != AUTH_NOTE_NONE)
    {
        say(s, auth_login_note_text(n));
        say(s, "\r\n");
    }
}

/* ---- the port list -------------------------------------------------------------- */

static const char *class_name(uint8_t cls)
{
    switch (cls)
    {
    case NDM_CHAR_CLASS_TERMINAL:     return "terminal";
    case NDM_CHAR_CLASS_LINEPRINTER:  return "printer";
    case NDM_CHAR_CLASS_PAPERTAPE:    return "tape";
    case NDM_CHAR_CLASS_SERIAL:       return "serial";
    case NDM_CHAR_CLASS_LOKI_CONSOLE: return "console";
    default:                          return "?";
    }
}

static void print_list(ndm_term_server *t, ndm_ts_session *s)
{
    unsigned p, shown = 0u;
    char buf[96];
    for (p = 1u; p < 256u; p++)
    {
        const ndm_cc_port_info *i = ndm_cc_info(&t->cc, (uint8_t)p);
        if (i == NULL)
            continue;
        if (i->cls == NDM_CHAR_CLASS_LOKI_CONSOLE)
            continue;                          /* reached with CONSOLE */
        (void)snprintf(buf, sizeof(buf), "%3u) %-16s %-8s IOX %06o  %s\r\n", p, i->name,
                       class_name(i->cls), (unsigned)i->iox,
                       (i->state == NDM_CHAR_FREE) ? "free" : "busy");
        say(s, buf);
        shown++;
    }
    if (shown == 0u)
        say(s, "no ports\r\n");
}

static void cc_port_info(void *ctx, const ndm_cc_port_info *p) { (void)ctx; (void)p; }

static void cc_list_done(void *ctx, uint8_t status, uint8_t count)
{
    ndm_term_server *t = (ndm_term_server *)ctx;
    unsigned i;
    (void)count;
    t->list_busy = false;
    for (i = 0u; i < NDM_TS_SESSIONS; i++)
    {
        ndm_ts_session *s = &t->s[i];
        if (s->state != NDM_TS_MENU || !s->list_wanted)
            continue;
        s->list_wanted = false;
        if (status != 0u)
            say(s, "the port list could not be read\r\n");
        else
            print_list(t, s);
        menu_prompt(s);
    }
}

static ndm_ts_session *by_port(ndm_term_server *t, uint8_t port)
{
    unsigned i;
    for (i = 0u; i < NDM_TS_SESSIONS; i++)
        if ((t->s[i].state == NDM_TS_OPENING || t->s[i].state == NDM_TS_CONNECTED) &&
            t->s[i].port == port)
            return &t->s[i];
    return NULL;
}

/* Credit the RP2350 for what the ring can still hold, leaving room for text.
 * The open itself gave an implied grant of NDM_CHAR_ESP_WINDOW bytes. */
static void give_credit(ndm_term_server *t, ndm_ts_session *s)
{
    uint16_t room, can;
    if (s->state != NDM_TS_CONNECTED)
        return;
    room = wire_free(s);
    room = (room > NDM_TS_TEXT_RESERVE) ? (uint16_t)(room - NDM_TS_TEXT_RESERVE) : 0u;
    can  = (uint16_t)(room / 2u);           /* each ND byte may take two on the wire */
    if (can > s->grant)
    {
        ndm_cc_consumed(&t->cc, s->port, (uint16_t)(can - s->grant));
        s->grant = can;
    }
}

static void cc_open_result(void *ctx, uint8_t port, uint8_t status)
{
    ndm_term_server *t = (ndm_term_server *)ctx;
    ndm_ts_session  *s = by_port(t, port);
    char buf[64];
    if (s == NULL || s->state != NDM_TS_OPENING)
        return;
    if (status == 0u)
    {
        s->state = NDM_TS_CONNECTED;
        s->grant = NDM_CHAR_ESP_WINDOW;     /* the open's own grant */
        (void)snprintf(buf, sizeof(buf), "connected to port %u, Ctrl-] for the menu\r\n",
                       (unsigned)port);
        say(s, buf);
        give_credit(t, s);
        return;
    }
    (void)snprintf(buf, sizeof(buf), "port %u: %s\r\n", (unsigned)port,
                   (status == 5u) ? "in use" : (status == 6u) ? "no such port" : "refused");
    say(s, buf);
    s->port  = 0u;
    s->state = NDM_TS_MENU;
    menu_prompt(s);
}

static void cc_data(void *ctx, uint8_t port, const uint8_t *d, uint16_t n)
{
    ndm_term_server *t = (ndm_term_server *)ctx;
    ndm_ts_session  *s = by_port(t, port);
    uint8_t  enc[2u * 64u];
    size_t   off = 0u;
    if (s == NULL || s->state != NDM_TS_CONNECTED)
        return;                              /* closed meanwhile: nothing to show */
    while (off < n)
    {
        size_t take = n - off, taken = 0u, m;
        if (take > 64u)
            take = 64u;
        m = ndm_tn_output(&s->tn, d + off, take, enc, sizeof(enc), &taken);
        wire_put(s, enc, m);                 /* fits: credit was given for 2 per byte */
        off += taken;
    }
    s->grant = (n > s->grant) ? 0u : (uint16_t)(s->grant - n);
}

static void cc_closed(void *ctx, uint8_t port, uint8_t reason)
{
    ndm_term_server *t = (ndm_term_server *)ctx;
    ndm_ts_session  *s = by_port(t, port);
    if (s == NULL)
        return;
    say(s, (reason == NDM_CC_CLOSED_PEER_RESET) ? "\r\n*** LOKI restarted, port closed ***\r\n"
                                                : "\r\n*** port taken over or closed ***\r\n");
    s->port  = 0u;
    s->grant = 0u;
    s->state = NDM_TS_MENU;
    menu_prompt(s);
}

static const ndm_cc_callbacks g_cc_cb = { cc_port_info, cc_list_done, cc_open_result, cc_data,
                                          cc_closed };

/* ---- menu commands --------------------------------------------------------------- */

static int find_console(const ndm_term_server *t)
{
    unsigned p;
    for (p = 1u; p < 256u; p++)
    {
        const ndm_cc_port_info *i = ndm_cc_info(&t->cc, (uint8_t)p);
        if (i != NULL && i->cls == NDM_CHAR_CLASS_LOKI_CONSOLE)
            return (int)p;
    }
    return -1;
}

static bool word_is(const char *a, const char *w)
{
    while (*w != '\0')
    {
        char c = *a++;
        if (c >= 'a' && c <= 'z')
            c = (char)(c - 'a' + 'A');
        if (c != *w++)
            return false;
    }
    return *a == '\0' || *a == ' ';
}

static void open_port(ndm_term_server *t, ndm_ts_session *s, unsigned port)
{
    const ndm_cc_port_info *i = ndm_cc_info(&t->cc, (uint8_t)port);
    if (port == 0u || port > 255u || i == NULL)
    {
        say(s, "no such port (TERMINALS lists them)\r\n");
        menu_prompt(s);
        return;
    }
    if (i->cls == NDM_CHAR_CLASS_LOKI_CONSOLE && s->level != AUTH_LEVEL_ADMIN)
    {
        say(s, "the console needs an admin user\r\n");
        menu_prompt(s);
        return;
    }
    if (by_port(t, (uint8_t)port) != NULL || !ndm_cc_open(&t->cc, (uint8_t)port, 0u))
    {
        say(s, "port in use here, or busy: try again\r\n");
        menu_prompt(s);
        return;
    }
    s->port  = (uint8_t)port;
    s->state = NDM_TS_OPENING;
}

static void menu_line(ndm_term_server *t, ndm_ts_session *s)
{
    const char *l = s->line;
    while (*l == ' ')
        l++;

    if (s->login.state != AUTH_LOGIN_DONE)
    {
        /* a voluntary password change is under way */
        (void)auth_login_line(&s->login, s->line, t->now);
        show_note(s);
        if (s->login.state == AUTH_LOGIN_DONE)
            menu_prompt(s);
        else
            login_prompt(s);
        return;
    }
    if (*l == '\0')
        menu_prompt(s);
    else if (word_is(l, "TERMINALS") || word_is(l, "LIST"))
    {
        s->list_wanted = true;
        if (!t->list_busy)
        {
            if (ndm_cc_list(&t->cc))
                t->list_busy = true;
            else
            {
                s->list_wanted = false;
                say(s, "busy, try again\r\n");
                menu_prompt(s);
            }
        }
    }
    else if (word_is(l, "CONNECT"))
    {
        unsigned n = 0u;
        l += 7;
        while (*l == ' ')
            l++;
        while (*l >= '0' && *l <= '9')
            n = n * 10u + (unsigned)(*l++ - '0');
        open_port(t, s, n);
    }
    else if (*l >= '0' && *l <= '9')
    {
        unsigned n = 0u;
        while (*l >= '0' && *l <= '9')
            n = n * 10u + (unsigned)(*l++ - '0');
        open_port(t, s, n);
    }
    else if (word_is(l, "CONSOLE"))
    {
        int p = find_console(t);
        if (p < 0)
        {
            say(s, "no console port known (TERMINALS reads the list)\r\n");
            menu_prompt(s);
        }
        else
            open_port(t, s, (unsigned)p);
    }
    else if (word_is(l, "PASSWORD"))
    {
        if (auth_login_change_begin(&s->login) == 0)
            login_prompt(s);
        else
        {
            show_note(s);
            menu_prompt(s);
        }
    }
    else if (word_is(l, "BYE") || word_is(l, "EXIT") || word_is(l, "LOGOUT"))
    {
        say(s, "bye\r\n");
        s->state = NDM_TS_CLOSING;
    }
    else
    {
        say(s, "TERMINALS        list the ports\r\n"
               "CONNECT <n>, <n> connect to port n (Ctrl-] comes back here)\r\n"
               "CONSOLE          LOKI's command shell (admin)\r\n"
               "PASSWORD         change your password\r\n"
               "BYE              disconnect\r\n");
        menu_prompt(s);
    }
}

static void login_line(ndm_term_server *t, ndm_ts_session *s)
{
    AuthLoginState st = auth_login_line(&s->login, s->line, t->now);
    show_note(s);
    if (st == AUTH_LOGIN_DONE)
    {
        const AuthUser *u = auth_login_user(&s->login);
        s->level = auth_login_level(&s->login);
        if (u != NULL)
        {
            memcpy(s->user, u->name, sizeof(s->user));
            s->user[sizeof(s->user) - 1u] = '\0';
        }
        s->state = NDM_TS_MENU;
        say(s, "LOKI terminal server. HELP lists the commands.\r\n");
        menu_prompt(s);
    }
    else if (st == AUTH_LOGIN_REFUSED)
    {
        say(s, "login refused\r\n");
        s->state = NDM_TS_CLOSING;
    }
    else if (st == AUTH_LOGIN_WAIT)
        say(s, "login incorrect\r\n");
    else
        login_prompt(s);
}

/* ---- typed bytes ------------------------------------------------------------------ */

static void on_byte(void *ctx, uint8_t b)
{
    ndm_ts_session  *s = (ndm_ts_session *)ctx;
    ndm_term_server *t = g_t;

    if (s->state == NDM_TS_CONNECTED)
    {
        if (b == NDM_TS_ESCAPE)
        {
            ndm_cc_close(&t->cc, s->port);
            s->port  = 0u;
            s->grant = 0u;
            s->state = NDM_TS_MENU;
            say(s, "\r\n");
            menu_prompt(s);
            return;
        }
        (void)ndm_cc_write(&t->cc, s->port, &b, 1u);   /* room checked by the caller */
        return;
    }
    if (s->state != NDM_TS_LOGIN && s->state != NDM_TS_MENU)
        return;                                       /* opening, closing: ignore */
    if (s->state == NDM_TS_LOGIN && s->login.state == AUTH_LOGIN_WAIT)
        return;                                       /* typed during the wait: thrown away */

    if (b == '\n' && s->line_cr)
    {
        s->line_cr = false;
        return;
    }
    s->line_cr = false;
    if (b == '\r' || b == '\n')
    {
        s->line_cr = (b == '\r');
        s->line[s->line_len] = '\0';
        say(s, "\r\n");
        if (s->state == NDM_TS_LOGIN)
            login_line(t, s);
        else
            menu_line(t, s);
        memset(s->line, 0, sizeof(s->line));          /* passwords do not linger */
        s->line_len = 0u;
        return;
    }
    if (b == 8u || b == 127u)
    {
        if (s->line_len > 0u)
        {
            bool echo = (s->state == NDM_TS_MENU && s->login.state == AUTH_LOGIN_DONE) ||
                        auth_login_echo(&s->login);
            s->line_len--;
            if (echo)
                say(s, "\b \b");
        }
        return;
    }
    if (b < 32u || b > 126u)
        return;
    if (s->line_len < NDM_TS_LINE)
    {
        bool echo = (s->state == NDM_TS_MENU && s->login.state == AUTH_LOGIN_DONE) ||
                    auth_login_echo(&s->login);
        s->line[s->line_len++] = (char)b;
        if (echo)
            wire_put(s, &b, 1u);
    }
}

/* ---- public -------------------------------------------------------------------------- */

void ndm_ts_init(ndm_term_server *t, const AuthUserStore *store, const AuthRandom *rng)
{
    memset(t, 0, sizeof(*t));
    t->store = store;
    t->rng   = rng;
    ndm_cc_init(&t->cc, &g_cc_cb, t);
}

int ndm_ts_accept(ndm_term_server *t, uint32_t now_ms)
{
    unsigned i;
    t->now = now_ms;
    for (i = 0u; i < NDM_TS_SESSIONS; i++)
    {
        ndm_ts_session *s = &t->s[i];
        uint8_t offer[16];
        size_t  n;
        if (s->state != NDM_TS_FREE)
            continue;
        memset(s, 0, sizeof(*s));
        s->state = NDM_TS_LOGIN;
        ndm_tn_init(&s->tn, &g_tn_cb, s);
        n = ndm_tn_start(&s->tn, offer, sizeof(offer));
        wire_put(s, offer, n);
        if (auth_login_init(&s->login, t->store, t->rng, NDM_TS_LOGIN_TRIES,
                            NDM_TS_LOGIN_DELAY) != 0)
        {
            say(s, "no user store\r\n");
            s->state = NDM_TS_CLOSING;
            return (int)i;
        }
        say(s, "\r\nLOKI\r\n");
        login_prompt(s);
        if (t->list_busy == false && ndm_cc_list(&t->cc))
            t->list_busy = true;                         /* have the port list ready */
        return (int)i;
    }
    return -1;
}

size_t ndm_ts_input(ndm_term_server *t, int sid, const uint8_t *in, size_t n, uint32_t now_ms)
{
    ndm_ts_session *s = sess(t, sid);
    size_t i;
    if (s == NULL)
        return n;
    t->now = now_ms;
    g_t = t;
    for (i = 0u; i < n; i++)
    {
        /* Stop while the port cannot take a byte, or while the answer to an
         * open is outstanding (bytes typed then belong to the port). */
        if (s->state == NDM_TS_OPENING)
            break;
        if (s->state == NDM_TS_CONNECTED && ndm_cc_write_room(&t->cc, s->port) == 0u)
            break;
        /* Outside a connection a typed line may print text and may open a
         * port, whose implied grant needs 2 x NDM_CHAR_ESP_WINDOW bytes of
         * ring: take no byte until that much and the text reserve are free. */
        if (s->state != NDM_TS_CONNECTED &&
            wire_free(s) < 2u * NDM_CHAR_ESP_WINDOW + NDM_TS_TEXT_RESERVE)
            break;
        ndm_tn_input(&s->tn, &in[i], 1u);
        if (s->state == NDM_TS_CLOSING)
        {
            i++;
            break;
        }
    }
    g_t = NULL;
    return (s->state == NDM_TS_CLOSING) ? n : i;
}

size_t ndm_ts_output(ndm_term_server *t, int sid, uint8_t *out, size_t cap)
{
    ndm_ts_session *s = sess(t, sid);
    size_t n = 0u;
    if (s == NULL)
        return 0u;
    while (n < cap && s->w_len > 0u)
    {
        out[n++] = s->wire[s->w_head];
        s->w_head = (uint16_t)((s->w_head + 1u) & WMASK);
        s->w_len--;
    }
    give_credit(t, s);
    return n;
}

bool ndm_ts_closing(const ndm_term_server *t, int sid)
{
    return sid >= 0 && sid < (int)NDM_TS_SESSIONS && t->s[sid].state == NDM_TS_CLOSING;
}

void ndm_ts_hangup(ndm_term_server *t, int sid)
{
    ndm_ts_session *s = sess(t, sid);
    if (s == NULL)
        return;
    if ((s->state == NDM_TS_CONNECTED || s->state == NDM_TS_OPENING) && s->port != 0u)
        ndm_cc_close(&t->cc, s->port);
    memset(s, 0, sizeof(*s));     /* also wipes the login record */
}

void ndm_ts_tick(ndm_term_server *t, uint32_t now_ms)
{
    unsigned i;
    t->now = now_ms;
    for (i = 0u; i < NDM_TS_SESSIONS; i++)
    {
        ndm_ts_session *s = &t->s[i];
        if (s->state == NDM_TS_LOGIN && auth_login_tick(&s->login, now_ms))
            login_prompt(s);
    }
}

ndm_ts_state ndm_ts_session_state(const ndm_term_server *t, int sid)
{
    if (sid < 0 || sid >= (int)NDM_TS_SESSIONS)
        return NDM_TS_FREE;
    return t->s[sid].state;
}
