/**************************************************************************
** HOST TEST - the ESP32 terminal server (src/net/ndm_term_server.c)      **
** against the REAL RP2350 port side (ndm_link_char) over the REAL frame  **
** layer, with real libxmsg logins.                                       **
**                                                                        **
**  1. accept: telnet offer, then "login:"                               **
**  2. a wrong password: "login incorrect", the wait, typing in the wait  **
**     thrown away, then the prompt again                                 **
**  3. login: the password is never echoed; the menu prompt              **
**  4. TERMINALS: ports with IOX and state; the console is not listed     **
**  5. CONSOLE refused for a plain user                                   **
**  6. CONNECT 1, a slow client: 4000 bytes of ND output (every byte      **
**     value, so IAC doubling is used) arrive once and in order; 3000     **
**     typed bytes reach the ND line through a 32-byte ring              **
**  7. Ctrl-] back to the menu; the RP2350 frees the port                 **
**  8. two sessions: a port open in one is refused in the other           **
**  9. an admin reaches CONSOLE                                           **
** 10. the USB console takes the port over: back to the menu              **
** 11. the client hangs up while connected: the port is freed             **
** 12. the RP2350 restarts: the session is told, back to the menu         **
** 13. BYE closes                                                         **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdint.h>
#include <string.h>

#include "td_test.h"
#include "ndm_link_proto.h"
#include "ndm_link_char.h"
#include "ndm_term_server.h"
#include "libxmsg/auth/auth_user.h"

/* ---- the RP2350's lines ----------------------------------------------------------- */
#define LINES 4
#define RING  32u
typedef struct
{
    uint8_t  ring[RING];
    uint32_t r_head, r_count;
    uint32_t out_total, out_next;     /* ND output still to give */
    uint32_t in_count, in_errors;     /* typed bytes the ND read  */
} fake_line;
static fake_line g_line[LINES];

/* Every byte value, and mostly FF so that nearly every byte is doubled on
 * the wire (the worst case the credit must allow for). */
static uint8_t nd_byte(uint32_t n) { return (n % 4u != 0u) ? 0xFFu : (uint8_t)(n * 37u + 11u); }
static uint8_t typed(uint32_t n)   { return (uint8_t)('a' + (n % 26u)); }

static bool f_rx_put(void *ctx, uint8_t line, uint8_t b)
{
    fake_line *f = &g_line[line];
    (void)ctx;
    if (f->r_count >= RING)
        return false;
    f->ring[(f->r_head + f->r_count) % RING] = b;
    f->r_count++;
    return true;
}
static uint16_t f_rx_level(void *ctx, uint8_t line) { (void)ctx; return (uint16_t)g_line[line].r_count; }
static uint16_t f_tx_get(void *ctx, uint8_t line, uint8_t *buf, uint16_t max)
{
    fake_line *f = &g_line[line];
    uint16_t n = 0u;
    (void)ctx;
    while (n < max && f->out_next < f->out_total)
        buf[n++] = nd_byte(f->out_next++);
    return n;
}
static void f_owner(void *ctx, uint8_t line, bool to_link) { (void)ctx; (void)line; (void)to_link; }
static void f_brk(void *ctx, uint8_t line) { (void)ctx; (void)line; }
static const ndm_char_ops g_ops = { f_rx_put, f_rx_level, f_tx_get, f_owner, f_brk };

static void nd_reads(void)
{
    int i;
    for (i = 0; i < LINES; i++)
    {
        fake_line *f = &g_line[i];
        while (f->r_count > 0u)
        {
            uint8_t b = f->ring[f->r_head];
            f->r_head = (f->r_head + 1u) % RING;
            f->r_count--;
            if (b != typed(f->in_count))
                f->in_errors++;
            f->in_count++;
        }
    }
}

static ndm_char_link g_rp;

static void rp_setup(void)
{
    static const char *names[LINES] = { "TERM 1", "TERM 2", "PRINTER", "LOKI CONSOLE" };
    static const uint8_t cls[LINES] = { NDM_CHAR_CLASS_TERMINAL, NDM_CHAR_CLASS_TERMINAL,
                                        NDM_CHAR_CLASS_LINEPRINTER, NDM_CHAR_CLASS_LOKI_CONSOLE };
    static const uint16_t iox[LINES] = { 0300, 0310, 0430, 0 };
    int i;
    memset(g_line, 0, sizeof(g_line));
    ndm_char_init(&g_rp);
    for (i = 0; i < LINES; i++)
    {
        ndm_char_port_cfg c;
        memset(&c, 0, sizeof(c));
        c.cls = cls[i];
        c.line = (uint8_t)i;
        c.caps = (i == 2) ? NDM_CHAR_CAP_OUTPUT : (NDM_CHAR_CAP_INPUT | NDM_CHAR_CAP_OUTPUT);
        c.rx_window = (i == 2) ? 0u : (uint16_t)RING;
        c.iox_base = iox[i];
        strcpy(c.name, names[i]);
        c.ops = &g_ops;
        (void)ndm_char_add_port(&g_rp, &c);
    }
}

/* ---- users ------------------------------------------------------------------------ */
static AuthUser g_users[2];
static int st_lookup(void *ctx, const char *name, AuthUser *out)
{
    int i;
    (void)ctx;
    for (i = 0; i < 2; i++)
        if (strcmp(g_users[i].name, name) == 0)
        {
            *out = g_users[i];
            return 0;
        }
    return -1;
}
static int rnd_fill(void *ctx, uint8_t *b, size_t n)
{
    static uint8_t x = 5u;
    (void)ctx;
    while (n-- > 0u)
        *b++ = x = (uint8_t)(x * 13u + 7u);
    return 0;
}
static const AuthUserStore g_store = { NULL, st_lookup, NULL, 50u };
static const AuthRandom    g_rnd   = { NULL, rnd_fill };

/* ---- the server and the wire -------------------------------------------------------- */
static ndm_term_server g_ts;
static ndm_link_arq g_arq_rp, g_arq_esp;
static uint32_t g_now = 1000u;

static void exchange(void)
{
    static ndm_link_payload p;
    static uint8_t f_rp[NDM_LINK_FRAME_SIZE], f_esp[NDM_LINK_FRAME_SIZE];
    const uint8_t *pl;
    uint16_t len, off;
    ndm_link_msg m;
    unsigned r;

    if (ndm_link_arq_can_queue(&g_arq_rp))
    {
        ndm_link_payload_clear(&p);
        ndm_char_fill(&g_rp, &p);
        if (p.len > 0u)
            (void)ndm_link_arq_queue(&g_arq_rp, p.buf, p.len);
    }
    if (ndm_link_arq_can_queue(&g_arq_esp))
    {
        ndm_link_payload_clear(&p);
        ndm_cc_fill(&g_ts.cc, &p);
        if (p.len > 0u)
            (void)ndm_link_arq_queue(&g_arq_esp, p.buf, p.len);
    }
    ndm_link_arq_prepare(&g_arq_rp, f_rp);
    ndm_link_arq_prepare(&g_arq_esp, f_esp);
    r = ndm_link_arq_receive(&g_arq_esp, f_rp, &pl, &len);
    if (r & NDM_LINK_RX_PEER_RESET)
        ndm_cc_peer_reset(&g_ts.cc);
    if (r & NDM_LINK_RX_DATA)
    {
        off = 0u;
        while (ndm_link_msg_next(pl, len, &off, &m))
            (void)ndm_cc_handle(&g_ts.cc, &m);
    }
    r = ndm_link_arq_receive(&g_arq_rp, f_esp, &pl, &len);
    if (r & NDM_LINK_RX_PEER_RESET)
        ndm_char_peer_reset(&g_rp);
    if (r & NDM_LINK_RX_DATA)
    {
        off = 0u;
        while (ndm_link_msg_next(pl, len, &off, &m))
            (void)ndm_char_handle(&g_rp, &m);
    }
    nd_reads();
    g_now += 1u;
    ndm_ts_tick(&g_ts, g_now);
}

/* What each client saw, telnet-decoded (IAC IAC -> FF, commands dropped). */
#define CAP 65536
static struct
{
    uint8_t  buf[CAP];
    uint32_t len;
    uint8_t  iac;          /* 0 none, 1 after IAC, 2 after IAC + verb */
} C[2];

static void drain(int sid, size_t max)
{
    uint8_t out[600];
    size_t n, i;
    if (max > sizeof(out))
        max = sizeof(out);
    n = ndm_ts_output(&g_ts, sid, out, max);
    for (i = 0u; i < n; i++)
    {
        uint8_t b = out[i];
        if (C[sid].iac == 1u)
        {
            if (b == 255u)
            {
                if (C[sid].len < CAP) C[sid].buf[C[sid].len++] = b;
                C[sid].iac = 0u;
            }
            else
                C[sid].iac = (b >= 251u && b <= 254u) ? 2u : 0u;
            continue;
        }
        if (C[sid].iac == 2u) { C[sid].iac = 0u; continue; }
        if (b == 255u) { C[sid].iac = 1u; continue; }
        if (C[sid].len < CAP)
            C[sid].buf[C[sid].len++] = b;
    }
}

static void pump(int n)
{
    int i;
    for (i = 0; i < n; i++)
    {
        exchange();
        drain(0, 600u);
        drain(1, 600u);
    }
}

static void type(int sid, const char *s)
{
    size_t n = strlen(s), off = 0u;
    int guard = 0;
    while (off < n && guard++ < 1000)
    {
        off += ndm_ts_input(&g_ts, sid, (const uint8_t *)s + off, n - off, g_now);
        pump(1);
    }
}

static bool saw_from(int sid, uint32_t from, const char *text)
{
    size_t k = strlen(text);
    uint32_t i;
    for (i = from; i + k <= C[sid].len; i++)
        if (memcmp(&C[sid].buf[i], text, k) == 0)
            return true;
    return false;
}

int main(void)
{
    int a, b;
    uint32_t mark;

    CHECK_EQ(auth_user_make(&g_users[0], "ronny", "pw1", 50u, &g_rnd), 0, "user made");
    CHECK_EQ(auth_user_make(&g_users[1], "admin", "adm", 50u, &g_rnd), 0, "admin made");
    g_users[0].level = AUTH_LEVEL_USER;
    g_users[0].must_change = false;
    g_users[1].level = AUTH_LEVEL_ADMIN;
    g_users[1].must_change = false;
    rp_setup();
    ndm_ts_init(&g_ts, &g_store, &g_rnd);
    ndm_link_arq_init(&g_arq_rp, 11u);
    ndm_link_arq_init(&g_arq_esp, 22u);
    memset(C, 0, sizeof(C));
    pump(4);

    printf("1. accept\n");
    a = ndm_ts_accept(&g_ts, g_now);
    CHECK_EQ(a, 0, "session 0");
    {
        uint8_t first[3];
        CHECK_EQ(ndm_ts_output(&g_ts, a, first, 3u), 3u, "three bytes");
        CHECK(first[0] == 255u && first[1] == 251u && first[2] == 1u, "first: IAC WILL ECHO");
    }
    pump(6);
    CHECK(saw_from(a, 0u, "login: "), "login prompt");

    printf("2. wrong password\n");
    type(a, "ronny\r\n");
    CHECK(saw_from(a, 0u, "password: "), "password prompt");
    mark = C[a].len;
    type(a, "nope\r\n");
    CHECK(saw_from(a, mark, "login incorrect"), "refused");
    type(a, "junk-in-the-wait\r");
    CHECK(!saw_from(a, mark, "junk"), "typing in the wait is neither echoed nor kept");
    g_now += 1500u;
    pump(2);
    CHECK(saw_from(a, mark, "login: "), "asked again after the wait");

    printf("3. login\n");
    mark = C[a].len;
    type(a, "ronny\r");
    type(a, "pw1\r");
    CHECK(!saw_from(a, 0u, "pw1"), "password never echoed");
    CHECK(saw_from(a, mark, "LOKI> "), "menu prompt");
    CHECK_EQ(ndm_ts_session_state(&g_ts, a), NDM_TS_MENU, "in the menu");

    printf("4. TERMINALS\n");
    mark = C[a].len;
    type(a, "terminals\r");
    pump(10);
    CHECK(saw_from(a, mark, "TERM 1") && saw_from(a, mark, "000300"), "TERM 1 at IOX 300");
    CHECK(saw_from(a, mark, "TERM 2") && saw_from(a, mark, "000310"), "TERM 2 at IOX 310");
    CHECK(saw_from(a, mark, "free"), "state shown");
    CHECK(!saw_from(a, mark, "LOKI CONSOLE"), "console not listed");

    printf("5. CONSOLE as a user\n");
    mark = C[a].len;
    type(a, "console\r");
    CHECK(saw_from(a, mark, "admin"), "refused: needs an admin");

    printf("6. CONNECT 1, both ways, slow client\n");
    {
        static const uint8_t do_bin[3] = { 255u, 253u, 0u };
        uint32_t start, typed_n = 0u, i, errors = 0u;
        int ex;
        (void)ndm_ts_input(&g_ts, a, do_bin, 3u, g_now);   /* client agrees to BINARY */
        mark = C[a].len;
        type(a, "connect 1\r");
        pump(6);
        CHECK(saw_from(a, mark, "connected to port 1"), "connected");
        CHECK_EQ(ndm_ts_session_state(&g_ts, a), NDM_TS_CONNECTED, "state");
        CHECK_EQ(ndm_char_owner(&g_rp, 1u) != NDM_CHAR_FREE, 1, "the RP2350 shows it taken");
        start = C[a].len;
        g_line[0].out_total = 4000u;
        for (ex = 0; ex < 20000 && (g_line[0].in_count < 3000u ||
                                    C[a].len - start < 4000u); ex++)
        {
            if (typed_n < 3000u)
            {
                uint8_t chunk[40];
                uint32_t k, n = 1u + (uint32_t)(ex % 40);
                if (n > 3000u - typed_n)
                    n = 3000u - typed_n;
                for (k = 0u; k < n; k++)
                    chunk[k] = typed(typed_n + k);
                typed_n += (uint32_t)ndm_ts_input(&g_ts, a, chunk, n, g_now);
            }
            exchange();
            /* a slow reader that stops reading altogether for a while */
            if (ex % 3 == 0 && (ex < 200 || ex > 600))
                drain(a, 1u + (size_t)(ex % 23));
        }
        pump(20);
        CHECK_EQ(C[a].len - start, 4000u, "4000 ND bytes at the client");
        for (i = 0u; i < 4000u && start + i < C[a].len; i++)
            if (C[a].buf[start + i] != nd_byte(i))
                errors++;
        CHECK_EQ(errors, 0u, "each one right, in order");
        CHECK_EQ(g_line[0].in_count, 3000u, "3000 typed bytes read by the ND");
        CHECK_EQ(g_line[0].in_errors, 0u, "in order");
        CHECK_EQ(g_ts.s[a].dropped_text, 0u, "nothing dropped in the wire ring");
    }

    printf("7. Ctrl-] back to the menu\n");
    {
        const uint8_t esc = NDM_TS_ESCAPE;
        mark = C[a].len;
        (void)ndm_ts_input(&g_ts, a, &esc, 1u, g_now);
        pump(6);
        CHECK(saw_from(a, mark, "LOKI> "), "menu prompt");
        CHECK_EQ(ndm_ts_session_state(&g_ts, a), NDM_TS_MENU, "in the menu");
        CHECK_EQ(ndm_char_owner(&g_rp, 1u), NDM_CHAR_FREE, "port 1 free again");
    }

    printf("8. a second session\n");
    b = ndm_ts_accept(&g_ts, g_now);
    CHECK_EQ(b, 1, "session 1");
    pump(4);
    type(b, "admin\r");
    type(b, "adm\r");
    CHECK(saw_from(b, 0u, "LOKI> "), "admin logged in");
    type(a, "2\r");
    pump(6);
    CHECK_EQ(ndm_ts_session_state(&g_ts, a), NDM_TS_CONNECTED, "session 0 on port 2");
    mark = C[b].len;
    type(b, "connect 2\r");
    pump(6);
    CHECK(saw_from(b, mark, "in use"), "session 1 refused port 2");
    CHECK_EQ(ndm_ts_session_state(&g_ts, b), NDM_TS_MENU, "and stays in the menu");

    printf("9. admin CONSOLE\n");
    mark = C[b].len;
    type(b, "console\r");
    pump(6);
    CHECK(saw_from(b, mark, "connected to port 4"), "console open");

    printf("10. the USB console takes port 2\n");
    mark = C[a].len;
    CHECK(ndm_char_console_take(&g_rp, 2u, true), "taken");
    pump(6);
    CHECK(saw_from(a, mark, "taken over"), "session told");
    CHECK_EQ(ndm_ts_session_state(&g_ts, a), NDM_TS_MENU, "back in the menu");
    ndm_char_console_release(&g_rp, 2u);

    printf("11. hang up while connected\n");
    ndm_ts_hangup(&g_ts, b);
    pump(6);
    CHECK_EQ(ndm_char_owner(&g_rp, 4u), NDM_CHAR_FREE, "console port freed");
    CHECK_EQ(ndm_ts_session_state(&g_ts, b), NDM_TS_FREE, "session freed");

    printf("12. the RP2350 restarts\n");
    type(a, "1\r");
    pump(6);
    CHECK_EQ(ndm_ts_session_state(&g_ts, a), NDM_TS_CONNECTED, "connected again");
    mark = C[a].len;
    rp_setup();
    ndm_link_arq_init(&g_arq_rp, 33u);
    pump(10);
    CHECK(saw_from(a, mark, "restarted"), "session told");
    CHECK_EQ(ndm_ts_session_state(&g_ts, a), NDM_TS_MENU, "back in the menu");

    printf("13. BYE\n");
    type(a, "bye\r");
    CHECK(ndm_ts_closing(&g_ts, a), "closing");
    ndm_ts_hangup(&g_ts, a);
    CHECK_EQ(ndm_ts_session_state(&g_ts, a), NDM_TS_FREE, "freed");

    TD_DONE();
}
