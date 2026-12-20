/**************************************************************************
** HOST TEST - the ESP32 side of the character link (ndm_char_client)    **
** against the REAL RP2350 side (ndm_link_char) over the REAL frame layer **
** (ndm_link_arq), with corrupted frames.                                 **
**                                                                        **
**  1. LIST: every port arrives with its class, IOX and name.             **
**  2. OPEN: ok, refused locally when already open, "not found" from the  **
**     RP2350 for a port it does not have.                                **
**  3. Bytes both ways on three ports with a slow network client: the     **
**     client's own credit keeps the RP2350 within 256 bytes, the RP2350's **
**     credit keeps the 32-byte receive rings from overflowing; every byte **
**     arrives once and in order.                                         **
**  4. The session closes: the RP2350 frees the port.                     **
**  5. The USB console takes a port: the session is told (reason 1).      **
**  6. The RP2350 restarts: every session ends.                           **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdint.h>
#include <string.h>

#include "td_test.h"
#include "ndm_link_proto.h"
#include "ndm_link_char.h"
#include "ndm_char_client.h"

/* ---- the RP2350's controller (as in test_link_char.c) ------------------------ */
#define LINES 4
#define RING  32u
typedef struct
{
    uint8_t  ring[RING];
    uint32_t r_head, r_count;
    uint32_t out_total, out_next;
    uint32_t in_count, in_errors, in_limit;
} fake_line;

static fake_line g_line[LINES];

static uint8_t pattern(uint8_t line, uint32_t n) { return (uint8_t)(n * 7u + line * 31u); }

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
        buf[n++] = pattern(line, f->out_next++);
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
        uint32_t n = 0u;
        while (f->r_count > 0u && n < f->in_limit)
        {
            uint8_t b = f->ring[f->r_head];
            f->r_head = (f->r_head + 1u) % RING;
            f->r_count--;
            if (b != pattern((uint8_t)(i + 100), f->in_count))
                f->in_errors++;
            f->in_count++;
            n++;
        }
    }
}

static ndm_char_link g_rp;

static void rp_setup(void)
{
    static const char *names[LINES] = { "TERM 1", "TERM 2", "PRINTER", "TAPE" };
    static const uint8_t cls[LINES] = { NDM_CHAR_CLASS_TERMINAL, NDM_CHAR_CLASS_TERMINAL,
                                        NDM_CHAR_CLASS_LINEPRINTER, NDM_CHAR_CLASS_PAPERTAPE };
    static const uint16_t iox[LINES] = { 0300, 0310, 0430, 0400 };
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
        g_line[i].in_limit = 1000000u;
        (void)ndm_char_add_port(&g_rp, &c);
    }
}

/* ---- the ESP32's sessions ------------------------------------------------------- */
static ndm_char_client g_cc;

static struct
{
    int      infos, list_done, list_count;
    uint8_t  iox_ok, names_ok;
    int      open_status[NDM_CHAR_MAX_PORTS + 1];
    int      closed_reason[NDM_CHAR_MAX_PORTS + 1];
    uint32_t got[NDM_CHAR_MAX_PORTS + 1];       /* ND output bytes received      */
    uint32_t got_errors;
    uint32_t unconsumed[NDM_CHAR_MAX_PORTS + 1]; /* received, not yet to the socket */
    uint32_t sent[NDM_CHAR_MAX_PORTS + 1];      /* typed bytes taken by ndm_cc_write */
} S;

static void cb_info(void *ctx, const ndm_cc_port_info *p)
{
    static const uint16_t iox[LINES] = { 0300, 0310, 0430, 0400 };
    static const char *names[LINES] = { "TERM 1", "TERM 2", "PRINTER", "TAPE" };
    (void)ctx;
    S.infos++;
    if (p->port >= 1u && p->port <= LINES)
    {
        if (p->iox == iox[p->port - 1u]) S.iox_ok++;
        if (strcmp(p->name, names[p->port - 1u]) == 0) S.names_ok++;
    }
}
static void cb_list(void *ctx, uint8_t st, uint8_t n) { (void)ctx; S.list_done++; S.list_count = (st == 0u) ? n : -1; }
static void cb_open(void *ctx, uint8_t port, uint8_t st) { (void)ctx; S.open_status[port] = st; }
static void cb_data(void *ctx, uint8_t port, const uint8_t *d, uint16_t n)
{
    uint16_t i;
    (void)ctx;
    for (i = 0u; i < n; i++)
    {
        if (d[i] != pattern((uint8_t)(port - 1u), S.got[port]))
            S.got_errors++;
        S.got[port]++;
    }
    S.unconsumed[port] += n;
}
static void cb_closed(void *ctx, uint8_t port, uint8_t reason) { (void)ctx; S.closed_reason[port] = reason; }

static const ndm_cc_callbacks g_cb = { cb_info, cb_list, cb_open, cb_data, cb_closed };

/* ---- the wire ---------------------------------------------------------------------- */
static ndm_link_arq g_arq_rp, g_arq_esp;
static uint32_t g_rng = 12345u;
static int      g_corrupt = 0;
static uint32_t rng(void) { g_rng = g_rng * 1103515245u + 12345u; return g_rng >> 8; }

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
        ndm_cc_fill(&g_cc, &p);
        if (p.len > 0u)
            (void)ndm_link_arq_queue(&g_arq_esp, p.buf, p.len);
    }
    ndm_link_arq_prepare(&g_arq_rp, f_rp);
    ndm_link_arq_prepare(&g_arq_esp, f_esp);
    if (g_corrupt && rng() % 7u == 0u)
        f_rp[rng() % NDM_LINK_FRAME_SIZE] ^= (uint8_t)(1u << (rng() % 8u));
    if (g_corrupt && rng() % 7u == 0u)
        f_esp[rng() % NDM_LINK_FRAME_SIZE] ^= (uint8_t)(1u << (rng() % 8u));

    r = ndm_link_arq_receive(&g_arq_esp, f_rp, &pl, &len);
    if (r & NDM_LINK_RX_PEER_RESET)
        ndm_cc_peer_reset(&g_cc);
    if (r & NDM_LINK_RX_DATA)
    {
        off = 0u;
        while (ndm_link_msg_next(pl, len, &off, &m))
            (void)ndm_cc_handle(&g_cc, &m);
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
}

static void pump(int n)
{
    int i;
    for (i = 0; i < n; i++)
        exchange();
}

int main(void)
{
    static const uint8_t PORTS[3] = { 1u, 2u, 4u };
    const uint32_t BYTES = 3000u;
    int i, ex, done;

    memset(&S, 0, sizeof(S));
    rp_setup();
    ndm_cc_init(&g_cc, &g_cb, NULL);
    ndm_link_arq_init(&g_arq_rp, 11u);
    ndm_link_arq_init(&g_arq_esp, 22u);
    pump(4);                                   /* both sides see each other's session */

    printf("1. list\n");
    CHECK(ndm_cc_list(&g_cc), "LIST queued");
    pump(6);
    CHECK_EQ(S.list_done, 1, "list finished once");
    CHECK_EQ(S.list_count, LINES, "four ports");
    CHECK_EQ(S.infos, LINES, "a CHAR_PORT each");
    CHECK_EQ(S.iox_ok, LINES, "IOX addresses");
    CHECK_EQ(S.names_ok, LINES, "names");
    CHECK(ndm_cc_info(&g_cc, 3u) != NULL && ndm_cc_info(&g_cc, 3u)->cls == NDM_CHAR_CLASS_LINEPRINTER,
          "port 3 is the printer");

    printf("2. open\n");
    for (i = 0; i <= (int)NDM_CHAR_MAX_PORTS; i++)
        S.open_status[i] = -1;
    CHECK(ndm_cc_open(&g_cc, 1u, 0u), "open 1 queued");
    CHECK(!ndm_cc_open(&g_cc, 1u, 0u), "a second open of 1 refused here");
    CHECK(!ndm_cc_open(&g_cc, 0u, 0u), "port 0 refused here");
    CHECK(ndm_cc_open(&g_cc, 9u, 0u), "open 9 queued");
    pump(6);
    CHECK_EQ(S.open_status[1], 0, "port 1 open");
    CHECK_EQ(S.open_status[9], 6, "port 9: not found");
    CHECK(ndm_cc_is_open(&g_cc, 1u) && !ndm_cc_is_open(&g_cc, 9u), "open state");
    CHECK_EQ(ndm_char_owner(&g_rp, 1u), NDM_CHAR_LINK, "the RP2350 gave port 1 to the link");

    printf("3. bytes both ways, slow client, corrupted frames\n");
    CHECK(ndm_cc_open(&g_cc, 2u, 0u) && ndm_cc_open(&g_cc, 4u, 0u), "open 2 and 4");
    pump(6);
    for (i = 0; i < 3; i++)
    {
        g_line[PORTS[i] - 1u].out_total = BYTES;
        g_line[PORTS[i] - 1u].in_limit  = 5u;      /* the ND reads slowly */
    }
    g_corrupt = 1;
    done = 0;
    for (ex = 0; ex < 200000 && !done; ex++)
    {
        nd_reads();
        for (i = 0; i < 3; i++)
        {
            uint8_t  pt = PORTS[i];
            uint8_t  buf[64];
            uint16_t n = 0u, took;
            uint32_t give;
            /* the user types: offer up to 64 bytes, keep what is not taken */
            while (n < sizeof(buf) && S.sent[pt] + n < BYTES)
            {
                buf[n] = pattern((uint8_t)(pt - 1u + 100u), S.sent[pt] + n);
                n++;
            }
            took = ndm_cc_write(&g_cc, pt, buf, n);
            S.sent[pt] += took;
            /* the socket takes at most 7 bytes of output per pass */
            give = (S.unconsumed[pt] < 7u) ? S.unconsumed[pt] : 7u;
            ndm_cc_consumed(&g_cc, pt, (uint16_t)give);
            S.unconsumed[pt] -= give;
        }
        exchange();
        done = 1;
        for (i = 0; i < 3; i++)
            if (S.got[PORTS[i]] < BYTES || g_line[PORTS[i] - 1u].in_count < BYTES)
                done = 0;
    }
    g_corrupt = 0;
    printf("   %d exchanges, %lu bad frames\n", ex,
           (unsigned long)(g_arq_rp.stats.rx_bad + g_arq_esp.stats.rx_bad));
    CHECK(done, "everything delivered both ways");
    for (i = 0; i < 3; i++)
    {
        CHECK_EQ(S.got[PORTS[i]], BYTES, "ND -> network: every byte once");
        CHECK_EQ(g_line[PORTS[i] - 1u].in_count, BYTES, "network -> ND: every byte once");
        CHECK_EQ(g_line[PORTS[i] - 1u].in_errors, 0u, "network -> ND in order");
    }
    CHECK_EQ(S.got_errors, 0u, "ND -> network in order");
    CHECK_EQ(g_cc.stats.rx_overrun, 0u, "the RP2350 kept within the client's credit");
    CHECK_EQ(g_rp.stats.rx_overrun, 0u, "the client kept within the RP2350's credit");
    CHECK_EQ(g_cc.stats.bad_msg + g_rp.stats.bad_msg, 0u, "no bad messages");
    CHECK((g_arq_rp.stats.rx_bad + g_arq_esp.stats.rx_bad) > 0u, "corruption really happened");

    printf("4. the session closes\n");
    ndm_cc_close(&g_cc, 2u);
    CHECK(!ndm_cc_is_open(&g_cc, 2u), "closed here at once");
    CHECK_EQ(ndm_cc_write(&g_cc, 2u, (const uint8_t *)"x", 1u), 0u, "no writes after close");
    pump(6);
    CHECK_EQ(ndm_char_owner(&g_rp, 2u), NDM_CHAR_FREE, "the RP2350 freed port 2");

    printf("5. the USB console takes port 1\n");
    S.closed_reason[1] = -1;
    CHECK(ndm_char_console_take(&g_rp, 1u, true), "console takes port 1");
    pump(6);
    CHECK_EQ(S.closed_reason[1], NDM_CHAR_CLOSE_CONSOLE, "the session is told: console");
    CHECK(!ndm_cc_is_open(&g_cc, 1u), "port 1 closed here");

    printf("6. the RP2350 restarts\n");
    S.closed_reason[4] = -1;
    ndm_link_arq_init(&g_arq_rp, 12u);         /* a new session id = a restart */
    rp_setup();
    pump(6);
    CHECK_EQ(S.closed_reason[4], NDM_CC_CLOSED_PEER_RESET, "port 4 session ended");
    CHECK(ndm_cc_info(&g_cc, 1u) == NULL, "the port list is forgotten");

    TD_DONE();
}
