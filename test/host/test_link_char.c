/**************************************************************************
** HOST TEST - ndm_link_char.c: character ports over the companion link  **
**                                                                       **
** The test plays the ESP32: it builds CHAR_* messages by hand and reads  **
** the RP2350's replies byte by byte, so the message layouts of           **
** docs/COMPANION-LINK.md section 6.3 are checked, not only round trips.  **
**                                                                       **
**  1. CHAR_LIST: one CHAR_PORT per port (every field), then CHAR_RESULT. **
**  2. CHAR_OPEN: no such port, ok, already open, console-owned with and  **
**     without takeover.                                                  **
**  3. ESP -> ND bytes: the first CHAR_CREDIT is the ring's room, bytes   **
**     past the credit dropped and counted, a slow controller, credit     **
**     given back as the ring drains; the link keeps no copy of its own.  **
**  4. ND -> ESP bytes: never more than the credit, CHAR_CREDIT opens it. **
**  5. Two busy ports share one frame (round robin).                       **
**  6. USB console takes a port: CHAR_CLOSE reason 1, late data dropped.  **
**  7. BREAK, CLOSE from the ESP, ESP reboot, bad and foreign messages.   **
**  8. End to end through the real go-back-N delivery with ~1 frame in 7  **
**     corrupted each way: 3 ports typing and printing at once, every byte**
**     arrives exactly once and in order, and the receive buffer never    **
**     overflows (no rx_overrun) because the ESP model obeys the credit.  **
***************************************************************************/
#include <stdint.h>
#include <string.h>

#include "td_test.h"
#include "ndm_link_proto.h"
#include "ndm_link_char.h"

/* ====================================================================== *
 *  A fake controller: per line, an output stream (the ND printing) and   *
 *  an input sink with a limited speed (the ND reading the keyboard)       *
 * ====================================================================== */
#define LINES 4
#define RING  32u                     /* the controller's receive ring, per line */
typedef struct
{
    uint8_t  ring[RING];              /* bytes the link put in, not taken yet */
    uint32_t r_head, r_count;
    uint32_t out_total, out_next;     /* bytes to print; next running number  */
    uint32_t in_count;                /* bytes received                       */
    uint32_t in_errors;               /* received out of order                */
    uint32_t in_limit;                /* the ND reads at most this many per pass */
    int      owner_link;              /* last owner() call: 1 link, 0 not     */
    int      owner_calls;
    int      breaks;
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

static uint16_t f_rx_level(void *ctx, uint8_t line)
{
    (void)ctx;
    return (uint16_t)g_line[line].r_count;
}

/* The ND reading its receiver: take up to in_limit bytes from each ring. */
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

static uint16_t f_tx_get(void *ctx, uint8_t line, uint8_t *buf, uint16_t max)
{
    fake_line *f = &g_line[line];
    uint16_t n = 0u;
    (void)ctx;
    while (n < max && f->out_next < f->out_total)
        buf[n++] = pattern(line, f->out_next++);
    return n;
}

static void f_owner(void *ctx, uint8_t line, bool to_link)
{
    (void)ctx;
    g_line[line].owner_link = to_link ? 1 : 0;
    g_line[line].owner_calls++;
}

static void f_brk(void *ctx, uint8_t line) { (void)ctx; g_line[line].breaks++; }

static const ndm_char_ops g_ops = { f_rx_put, f_rx_level, f_tx_get, f_owner, f_brk };


static void setup(ndm_char_link *l)
{
    static const char *names[LINES] = { "TERM 0", "TERM 1", "PRINTER", "TAPE" };
    static const uint8_t  cls[LINES]  = { NDM_CHAR_CLASS_TERMINAL, NDM_CHAR_CLASS_TERMINAL,
                                          NDM_CHAR_CLASS_LINEPRINTER, NDM_CHAR_CLASS_PAPERTAPE };
    static const uint8_t  caps[LINES] = {
        NDM_CHAR_CAP_INPUT | NDM_CHAR_CAP_OUTPUT | NDM_CHAR_CAP_BREAK,
        NDM_CHAR_CAP_INPUT | NDM_CHAR_CAP_OUTPUT | NDM_CHAR_CAP_BREAK,
        NDM_CHAR_CAP_OUTPUT,
        NDM_CHAR_CAP_INPUT | NDM_CHAR_CAP_OUTPUT };
    static const uint16_t iox[LINES]  = { 0300, 0310, 0430, 0400 };
    int i;

    memset(g_line, 0, sizeof(g_line));
    ndm_char_init(l);
    for (i = 0; i < LINES; i++)
    {
        ndm_char_port_cfg c;
        memset(&c, 0, sizeof(c));
        c.cls = cls[i]; c.unit = 0; c.line = (uint8_t)i; c.caps = caps[i];
        c.iox_base = iox[i];
        c.rx_window = (caps[i] & NDM_CHAR_CAP_INPUT) ? (uint16_t)RING : 0u;
        strcpy(c.name, names[i]);
        c.ops = &g_ops;
        g_line[i].in_limit = 1000000u;
        CHECK_EQ(ndm_char_add_port(l, &c), i + 1, "port numbers run 1..N");
    }
}

/* ---- the ESP side: send one message, collect the reply payload --------- */
static void esp_send(ndm_char_link *l, uint8_t type, uint8_t tag, const uint8_t *d, uint16_t len)
{
    ndm_link_msg m;
    m.type = type; m.tag = tag; m.len = len; m.data = d;
    CHECK(ndm_char_handle(l, &m), "CHAR message taken");
}

static ndm_link_payload g_out;

static void rp_fill(ndm_char_link *l)
{
    ndm_link_payload_clear(&g_out);
    ndm_char_fill(l, &g_out);
}

/* Find the k-th message of a type in g_out. */
static bool find_msg(uint8_t type, int k, ndm_link_msg *m)
{
    uint16_t off = 0u;
    while (ndm_link_msg_next(g_out.buf, g_out.len, &off, m))
        if (m->type == type && k-- == 0)
            return true;
    return false;
}

static int count_msgs(uint8_t type)
{
    ndm_link_msg m;
    int n = 0;
    while (find_msg(type, n, &m))
        n++;
    return n;
}

static void open_port(ndm_char_link *l, uint8_t port, uint8_t tag, uint8_t flags,
                      uint8_t want_status)
{
    uint8_t d[2] = { port, flags };
    ndm_link_msg m;
    esp_send(l, NDM_LINK_MSG_CHAR_OPEN, tag, d, 2u);
    rp_fill(l);
    CHECK(find_msg(NDM_LINK_MSG_CHAR_RESULT, 0, &m), "OPEN answered");
    CHECK_EQ(m.tag, tag, "OPEN result carries the request's tag");
    CHECK_EQ(m.len, 2u, "CHAR_RESULT is 2 bytes");
    CHECK_EQ(m.data[0], want_status, "OPEN status");
    CHECK_EQ(m.data[1], port, "OPEN result names the port");
}

/* ====================================================================== */

static void test_list(void)
{
    ndm_char_link l;
    ndm_link_msg m;
    setup(&l);
    printf("1. CHAR_LIST\n");

    esp_send(&l, NDM_LINK_MSG_CHAR_LIST, 9u, NULL, 0u);
    rp_fill(&l);
    CHECK_EQ(count_msgs(NDM_LINK_MSG_CHAR_PORT), LINES, "one CHAR_PORT per port");
    CHECK(find_msg(NDM_LINK_MSG_CHAR_PORT, 1, &m), "second entry");
    CHECK_EQ(m.tag, 9u, "entries carry the LIST tag");
    CHECK_EQ(m.len, 8u + 6u, "8 fixed bytes + name");
    CHECK_EQ(m.data[0], 2u, "port number");
    CHECK_EQ(m.data[1], NDM_CHAR_CLASS_TERMINAL, "class");
    CHECK_EQ(m.data[3], 1u, "line");
    CHECK_EQ(m.data[4], NDM_CHAR_FREE, "state free");
    CHECK_EQ(m.data[5], NDM_CHAR_CAP_INPUT | NDM_CHAR_CAP_OUTPUT | NDM_CHAR_CAP_BREAK, "caps");
    CHECK_EQ(m.data[6] | (m.data[7] << 8), 0310, "IOX base, little-endian");
    CHECK(memcmp(&m.data[8], "TERM 1", 6) == 0, "name, no NUL on the wire");
    CHECK(find_msg(NDM_LINK_MSG_CHAR_RESULT, 0, &m), "LIST ends with CHAR_RESULT");
    CHECK_EQ(m.data[0], 0u, "status ok");
    CHECK_EQ(m.data[1], LINES, "count");

    /* A tiny payload: the answer continues over several frames, nothing lost. */
    esp_send(&l, NDM_LINK_MSG_CHAR_LIST, 10u, NULL, 0u);
    {
        int ports = 0, results = 0, rounds = 0;
        while (rounds++ < 20)
        {
            ndm_link_payload_clear(&g_out);
            g_out.len = NDM_LINK_MAX_PAYLOAD - 20u;   /* room for exactly one entry */
            ndm_char_fill(&l, &g_out);
            {
                uint16_t off = NDM_LINK_MAX_PAYLOAD - 20u;
                while (ndm_link_msg_next(g_out.buf, g_out.len, &off, &m))
                {
                    if (m.type == NDM_LINK_MSG_CHAR_PORT) ports++;
                    if (m.type == NDM_LINK_MSG_CHAR_RESULT) results++;
                }
            }
            if (results)
                break;
        }
        CHECK_EQ(ports, LINES, "split LIST: every entry once");
        CHECK_EQ(results, 1, "split LIST: one result");
    }
}

static void test_open(void)
{
    ndm_char_link l;
    setup(&l);
    printf("2. CHAR_OPEN\n");

    open_port(&l, 9u, 1u, 0u, NDM_LINK_ERR_NOT_FOUND);
    open_port(&l, 0u, 2u, 0u, NDM_LINK_ERR_NOT_FOUND);
    open_port(&l, 1u, 3u, 0u, 0u);
    CHECK_EQ(ndm_char_owner(&l, 1u), NDM_CHAR_LINK, "port 1 owned by the link");
    CHECK_EQ(g_line[0].owner_link, 1, "controller told: link");
    open_port(&l, 1u, 4u, 0u, NDM_LINK_ERR_IN_USE);

    CHECK(ndm_char_console_take(&l, 2u, false), "console takes free port 2");
    open_port(&l, 2u, 5u, 0u, NDM_LINK_ERR_IN_USE);
    CHECK_EQ(ndm_char_owner(&l, 2u), NDM_CHAR_CONSOLE, "still the console's");
    open_port(&l, 2u, 6u, NDM_CHAR_OPEN_TAKEOVER, 0u);
    CHECK_EQ(ndm_char_owner(&l, 2u), NDM_CHAR_LINK, "takeover from the console");
    CHECK_EQ(g_line[1].owner_link, 1, "controller told: link");

    {   /* OPEN with no data at all */
        ndm_link_msg m;
        esp_send(&l, NDM_LINK_MSG_CHAR_OPEN, 7u, NULL, 0u);
        rp_fill(&l);
        CHECK(find_msg(NDM_LINK_MSG_CHAR_RESULT, 0, &m), "empty OPEN answered");
        CHECK_EQ(m.data[0], NDM_LINK_ERR_BAD_DATA, "empty OPEN: bad data");
    }
}

static uint32_t credit_in(uint8_t port)
{
    ndm_link_msg m;
    uint32_t sum = 0u;
    int j = 0;
    while (find_msg(NDM_LINK_MSG_CHAR_CREDIT, j++, &m))
    {
        CHECK_EQ(m.len, 3u, "CHAR_CREDIT is 3 bytes");
        if (m.data[0] == port)
            sum += (uint32_t)(m.data[1] | (m.data[2] << 8));
    }
    return sum;
}

static void test_rx(void)
{
    ndm_char_link l;
    uint8_t d[1 + 300];
    uint32_t i, granted, sent;
    setup(&l);
    printf("3. ESP -> ND bytes, credit\n");

    {   /* the OPEN reply, then at once the first credit: the ring's room */
        uint8_t o[2] = { 1u, 0u };
        ndm_link_msg m;
        esp_send(&l, NDM_LINK_MSG_CHAR_OPEN, 1u, o, 2u);
        rp_fill(&l);
        CHECK(find_msg(NDM_LINK_MSG_CHAR_RESULT, 0, &m), "OPEN answered");
        CHECK_EQ(credit_in(1u), RING, "first CHAR_CREDIT = the ring's room");
        rp_fill(&l);
        CHECK_EQ(credit_in(1u), 0u, "and only once");
    }

    d[0] = 1u;
    for (i = 0; i < 300u; i++)
        d[1 + i] = pattern(100u, i);
    esp_send(&l, NDM_LINK_MSG_CHAR_DATA, 0u, d, 301u);
    CHECK_EQ(l.stats.rx_bytes, RING, "the credit's worth taken, straight into the ring");
    CHECK_EQ(l.stats.rx_overrun, 300u - RING, "bytes past the credit dropped and counted");
    CHECK_EQ(g_line[0].r_count, RING, "the ring is full, not overfull");

    g_line[0].in_limit = 3u;           /* the ND reads 3 bytes per pass */
    nd_reads();
    rp_fill(&l);
    CHECK_EQ(credit_in(1u), 0u, "no credit for 3 (a quarter is 8, ring not empty)");
    nd_reads();
    nd_reads();
    rp_fill(&l);
    CHECK_EQ(credit_in(1u), 9u, "a quarter free: 9 granted back");

    /* Now the ESP keeps to its credit; 500 more bytes, all must arrive. */
    granted = 0u;
    sent    = RING;
    {
        uint32_t credit = 9u;
        for (i = 0; i < 2000u && g_line[0].in_count < RING + 500u; i++)
        {
            uint32_t n = 0u;
            while (n < credit && sent < RING + 500u)
            {
                d[1 + n] = pattern(100u, sent);
                n++; sent++;
            }
            if (n > 0u)
                esp_send(&l, NDM_LINK_MSG_CHAR_DATA, 0u, d, (uint16_t)(n + 1u));
            credit -= n;
            nd_reads();
            rp_fill(&l);
            {
                uint32_t c = credit_in(1u);
                credit += c;
                granted += c;
            }
        }
    }
    CHECK_EQ(g_line[0].in_count, RING + 500u, "every byte the ESP was allowed to send arrived");
    CHECK_EQ(g_line[0].in_errors, 0u, "in order");
    CHECK_EQ(l.stats.rx_overrun, 300u - RING, "no new overrun while the ESP keeps to the credit");
    CHECK(granted >= 500u - 9u, "credit kept flowing");
}

static void test_tx(void)
{
    ndm_char_link l;
    ndm_link_msg m;
    uint8_t d[3];
    uint32_t got = 0u, k;
    setup(&l);
    printf("4. ND -> ESP bytes, credit\n");
    open_port(&l, 1u, 1u, 0u, 0u);
    g_line[0].out_total = 1000u;

    for (k = 0; k < 5u; k++)
    {
        int j = 0;
        rp_fill(&l);
        while (find_msg(NDM_LINK_MSG_CHAR_DATA, j++, &m))
        {
            uint16_t b;
            CHECK_EQ(m.data[0], 1u, "data for port 1");
            for (b = 1u; b < m.len; b++, got++)
                if (m.data[b] != pattern(0u, got))
                    CHECK(0, "ND output order");
        }
    }
    CHECK_EQ(got, NDM_CHAR_ESP_WINDOW, "stops at the 256 credit");

    d[0] = 1u; d[1] = 0x00u; d[2] = 0x01u;   /* +256 */
    esp_send(&l, NDM_LINK_MSG_CHAR_CREDIT, 0u, d, 3u);
    for (k = 0; k < 5u; k++)
    {
        int j = 0;
        rp_fill(&l);
        while (find_msg(NDM_LINK_MSG_CHAR_DATA, j++, &m))
            got += (uint32_t)(m.len - 1u);
    }
    CHECK_EQ(got, 512u, "credit of 256 more: 512 in all");
    CHECK_EQ(l.stats.tx_bytes, 512u, "counted");
}

static void test_round_robin(void)
{
    ndm_char_link l;
    ndm_link_msg m;
    uint8_t d[3];
    setup(&l);
    printf("5. two busy ports share a frame\n");
    open_port(&l, 1u, 1u, 0u, 0u);
    open_port(&l, 3u, 2u, 0u, 0u);
    g_line[0].out_total = 100000u;
    g_line[2].out_total = 100000u;
    d[1] = 0xFFu; d[2] = 0xFFu;
    d[0] = 1u; esp_send(&l, NDM_LINK_MSG_CHAR_CREDIT, 0u, d, 3u);
    d[0] = 3u; esp_send(&l, NDM_LINK_MSG_CHAR_CREDIT, 0u, d, 3u);

    {
        uint32_t per[2] = { 0u, 0u };
        int f, j;
        for (f = 0; f < 10; f++)
        {
            rp_fill(&l);
            CHECK(g_out.len <= NDM_LINK_MAX_PAYLOAD, "payload never over size");
            j = 0;
            while (find_msg(NDM_LINK_MSG_CHAR_DATA, j++, &m))
                per[m.data[0] == 1u ? 0 : 1] += (uint32_t)(m.len - 1u);
        }
        CHECK(per[0] > 1000u && per[1] > 1000u, "both ports moved over 10 frames");
        CHECK(per[0] + per[1] >= 10u * (NDM_LINK_MAX_PAYLOAD - 20u), "frames were full");
    }
}

static void test_console(void)
{
    ndm_char_link l;
    ndm_link_msg m;
    uint8_t d[4] = { 1u, 'a', 'b', 'c' };
    setup(&l);
    printf("6. the USB console takes a port\n");
    open_port(&l, 1u, 1u, 0u, 0u);

    CHECK(!ndm_char_console_take(&l, 1u, false), "no take without takeover");
    CHECK(ndm_char_console_take(&l, 1u, true), "take with takeover");
    CHECK_EQ(g_line[0].owner_link, 0, "controller told: not the link");
    rp_fill(&l);
    CHECK(find_msg(NDM_LINK_MSG_CHAR_CLOSE, 0, &m), "CHAR_CLOSE sent");
    CHECK_EQ(m.data[0], 1u, "for port 1");
    CHECK_EQ(m.data[1], NDM_CHAR_CLOSE_CONSOLE, "reason: the console took it");
    rp_fill(&l);
    CHECK_EQ(count_msgs(NDM_LINK_MSG_CHAR_CLOSE), 0, "sent once");

    esp_send(&l, NDM_LINK_MSG_CHAR_DATA, 0u, d, 4u);
    CHECK_EQ(l.stats.rx_not_open, 3u, "data that crossed the CLOSE is dropped and counted");
    CHECK_EQ(l.stats.rx_bytes, 0u, "nothing reached the controller");

    ndm_char_console_release(&l, 1u);
    CHECK_EQ(ndm_char_owner(&l, 1u), NDM_CHAR_FREE, "released");
}

static void test_misc(void)
{
    ndm_char_link l;
    ndm_link_msg m;
    uint8_t d[2];
    setup(&l);
    printf("7. BREAK, CLOSE, ESP reboot, bad messages\n");
    open_port(&l, 1u, 1u, 0u, 0u);
    open_port(&l, 3u, 2u, 0u, 0u);

    d[0] = 1u; esp_send(&l, NDM_LINK_MSG_CHAR_BREAK, 0u, d, 1u);
    d[0] = 3u; esp_send(&l, NDM_LINK_MSG_CHAR_BREAK, 0u, d, 1u);
    d[0] = 2u; esp_send(&l, NDM_LINK_MSG_CHAR_BREAK, 0u, d, 1u);
    CHECK_EQ(g_line[0].breaks, 1, "BREAK reaches a terminal");
    CHECK_EQ(g_line[2].breaks, 0, "no BREAK for a printer (no CAP_BREAK)");
    CHECK_EQ(g_line[1].breaks, 0, "no BREAK for a port the link does not own");

    d[0] = 1u; d[1] = NDM_CHAR_CLOSE_CLIENT_GONE;
    esp_send(&l, NDM_LINK_MSG_CHAR_CLOSE, 0u, d, 2u);
    CHECK_EQ(ndm_char_owner(&l, 1u), NDM_CHAR_FREE, "ESP CLOSE frees the port");
    CHECK_EQ(g_line[0].owner_link, 0, "controller told");
    rp_fill(&l);
    CHECK_EQ(count_msgs(NDM_LINK_MSG_CHAR_CLOSE), 0, "no CLOSE echoed back");

    esp_send(&l, NDM_LINK_MSG_CHAR_LIST, 3u, NULL, 0u);   /* reply pending ... */
    ndm_char_peer_reset(&l);                               /* ... ESP reboots   */
    CHECK_EQ(ndm_char_owner(&l, 3u), NDM_CHAR_FREE, "ESP reboot frees its ports");
    CHECK_EQ(g_line[2].owner_link, 0, "controller told");
    rp_fill(&l);
    CHECK_EQ(g_out.len, 0u, "nothing from the old session is sent");

    {
        uint32_t bad = l.stats.bad_msg;
        esp_send(&l, NDM_LINK_MSG_CHAR_PORT, 4u, d, 2u);
        rp_fill(&l);
        CHECK(find_msg(NDM_LINK_MSG_CHAR_RESULT, 0, &m), "an RP->ESP type from the ESP is refused");
        CHECK_EQ(m.data[0], NDM_LINK_ERR_UNKNOWN_TYPE, "status unknown type");
        CHECK_EQ(l.stats.bad_msg, bad + 1u, "counted");
        esp_send(&l, NDM_LINK_MSG_CHAR_DATA, 0u, NULL, 0u);
        CHECK_EQ(l.stats.bad_msg, bad + 2u, "DATA without a port byte counted");
    }
    {
        ndm_link_msg other;
        other.type = NDM_LINK_MSG_HDLC_FRAME; other.tag = 0u; other.len = 0u; other.data = NULL;
        CHECK(!ndm_char_handle(&l, &other), "an HDLC message is passed on");
    }
}

/* ====================================================================== *
 *  8. End to end over the real delivery layer with corrupted frames       *
 * ====================================================================== */
static uint32_t g_rng = 4242u;
static uint32_t rng(void) { g_rng = g_rng * 1103515245u + 12345u; return g_rng >> 8; }

#define E2E_PORTS 3
#define E2E_BYTES 20000u
/* The three ports with input and output: TERM 0, TERM 1, TAPE (port 3 is
 * the printer, output only). Model index i uses port E2E_PORT[i]. */
static const uint8_t E2E_PORT[E2E_PORTS] = { 1u, 2u, 4u };

static int e2e_index(uint8_t port)
{
    int i;
    for (i = 0; i < E2E_PORTS; i++)
        if (E2E_PORT[i] == port)
            return i;
    return -1;
}

typedef struct
{
    uint16_t credit[E2E_PORTS];       /* what the RP granted us              */
    uint32_t typed[E2E_PORTS];        /* next running number to type         */
    uint32_t got[E2E_PORTS];          /* ND output bytes received            */
    uint32_t got_errors;
    uint32_t to_grant[E2E_PORTS];     /* consumed, to grant back              */
    int      open[E2E_PORTS];
} esp_model;

static void esp_take(esp_model *e, const uint8_t *pl, uint16_t len)
{
    uint16_t off = 0u;
    ndm_link_msg m;
    while (ndm_link_msg_next(pl, len, &off, &m))
    {
        if (m.type == NDM_LINK_MSG_CHAR_RESULT && m.data[0] == 0u && e2e_index(m.data[1]) >= 0)
        {
            int k = e2e_index(m.data[1]);
            e->open[k] = 1;
            e->credit[k] = 0u;   /* the RP's first CHAR_CREDIT follows */
        }
        else if (m.type == NDM_LINK_MSG_CHAR_CREDIT && e2e_index(m.data[0]) >= 0)
        {
            int k = e2e_index(m.data[0]);
            e->credit[k] = (uint16_t)(e->credit[k] + (m.data[1] | (m.data[2] << 8)));
        }
        else if (m.type == NDM_LINK_MSG_CHAR_DATA && e2e_index(m.data[0]) >= 0)
        {
            int      k    = e2e_index(m.data[0]);
            uint8_t  line = (uint8_t)(m.data[0] - 1u);
            uint16_t b;
            for (b = 1u; b < m.len; b++)
            {
                if (m.data[b] != pattern(line, e->got[k]))
                    e->got_errors++;
                e->got[k]++;
                e->to_grant[k]++;   /* the "network" takes it at once */
            }
        }
    }
}

static void esp_build(esp_model *e, ndm_link_payload *p, int opened)
{
    int i;
    ndm_link_payload_clear(p);
    if (!opened)
    {
        for (i = 0; i < E2E_PORTS; i++)
        {
            uint8_t d[2] = { E2E_PORT[i], 0u };
            ndm_link_msg_put(p, NDM_LINK_MSG_CHAR_OPEN, (uint8_t)(i + 1), d, 2u);
        }
        return;
    }
    for (i = 0; i < E2E_PORTS; i++)
    {
        uint8_t d[1 + 120];
        uint16_t n = 0u, want;
        if (!e->open[i])
            continue;
        if (e->to_grant[i] > 0u)
        {
            uint8_t c[3] = { E2E_PORT[i], (uint8_t)e->to_grant[i], (uint8_t)(e->to_grant[i] >> 8) };
            if (ndm_link_msg_put(p, NDM_LINK_MSG_CHAR_CREDIT, 0u, c, 3u))
                e->to_grant[i] = 0u;
        }
        want = (uint16_t)(rng() % 120u + 1u);           /* a typing burst */
        if (want > e->credit[i]) want = e->credit[i];
        while (n < want && e->typed[i] < E2E_BYTES)
        {
            d[1 + n] = pattern((uint8_t)(E2E_PORT[i] - 1u + 100u), e->typed[i]);
            n++; e->typed[i]++;
        }
        if (n == 0u)
            continue;
        d[0] = E2E_PORT[i];
        if (ndm_link_msg_put(p, NDM_LINK_MSG_CHAR_DATA, 0u, d, (uint16_t)(n + 1u)))
            e->credit[i] = (uint16_t)(e->credit[i] - n);
        else
            e->typed[i] -= n;                            /* did not fit: type it later */
    }
}

static void corrupt(uint8_t *f)
{
    if (rng() % 7u == 0u)
        f[rng() % NDM_LINK_FRAME_SIZE] ^= (uint8_t)(1u << (rng() % 8u));
}

static void test_end_to_end(void)
{
    static ndm_link_arq rp, esp;
    static ndm_char_link l;
    static esp_model e;
    static ndm_link_payload p_rp, p_esp;
    static uint8_t f_rp[NDM_LINK_FRAME_SIZE], f_esp[NDM_LINK_FRAME_SIZE];
    int ex, opened = 0, i, done = 0;
    printf("8. end to end, corrupted frames\n");

    setup(&l);
    for (i = 0; i < E2E_PORTS; i++)
    {
        g_line[E2E_PORT[i] - 1u].out_total = E2E_BYTES;
        g_line[E2E_PORT[i] - 1u].in_limit  = 5u;   /* the ND reads slower than the ESP types */
    }
    memset(&e, 0, sizeof(e));
    ndm_link_arq_init(&rp, 11u);
    ndm_link_arq_init(&esp, 22u);

    for (ex = 0; ex < 200000 && !done; ex++)
    {
        const uint8_t *pl; uint16_t len; unsigned r;

        nd_reads();
        if (ndm_link_arq_can_queue(&rp))
        {
            ndm_link_payload_clear(&p_rp);
            ndm_char_fill(&l, &p_rp);
            if (p_rp.len > 0u)
                ndm_link_arq_queue(&rp, p_rp.buf, p_rp.len);
        }
        if (ndm_link_arq_can_queue(&esp))
        {
            esp_build(&e, &p_esp, opened);
            if (p_esp.len > 0u)
            {
                ndm_link_arq_queue(&esp, p_esp.buf, p_esp.len);
                opened = 1;
            }
        }

        ndm_link_arq_prepare(&rp, f_rp);
        ndm_link_arq_prepare(&esp, f_esp);
        corrupt(f_rp);
        corrupt(f_esp);

        r = ndm_link_arq_receive(&esp, f_rp, &pl, &len);
        if (r & NDM_LINK_RX_PEER_RESET)
        {
            /* The RP2350 is new to us (always so at the first exchange): the
             * delivery layer dropped our queue, so the ESP starts its
             * sessions again, as docs/COMPANION-LINK.md section 5 says. */
            memset(e.open, 0, sizeof(e.open));
            opened = 0;
        }
        if (r & NDM_LINK_RX_DATA)
            esp_take(&e, pl, len);
        r = ndm_link_arq_receive(&rp, f_esp, &pl, &len);
        /* A new peer session first, then the data that came with it: the
         * data already belongs to the new session. */
        if (r & NDM_LINK_RX_PEER_RESET)
            ndm_char_peer_reset(&l);
        if (r & NDM_LINK_RX_DATA)
        {
            uint16_t off = 0u; ndm_link_msg m;
            while (ndm_link_msg_next(pl, len, &off, &m))
                ndm_char_handle(&l, &m);
        }

        done = 1;
        for (i = 0; i < E2E_PORTS; i++)
            if (e.got[i] < E2E_BYTES || g_line[E2E_PORT[i] - 1u].in_count < E2E_BYTES)
                done = 0;
    }
    printf("   %d exchanges, %lu frames resent, %lu bad frames\n", ex,
           (unsigned long)(rp.stats.tx_retx + esp.stats.tx_retx),
           (unsigned long)(rp.stats.rx_bad + esp.stats.rx_bad));
    CHECK(done, "all bytes delivered both ways");
    for (i = 0; i < E2E_PORTS; i++)
    {
        CHECK_EQ(e.got[i], E2E_BYTES, "ND -> ESP: every byte once");
        CHECK_EQ(g_line[E2E_PORT[i] - 1u].in_count, E2E_BYTES, "ESP -> ND: every byte once");
        CHECK_EQ(g_line[E2E_PORT[i] - 1u].in_errors, 0u, "ESP -> ND in order");
    }
    CHECK_EQ(e.got_errors, 0u, "ND -> ESP in order");
    CHECK_EQ(l.stats.rx_overrun, 0u, "credit kept the 32-byte rings from overflowing");
    CHECK_EQ(l.stats.rx_not_open + l.stats.bad_msg, 0u, "nothing dropped or refused");
    CHECK((rp.stats.rx_bad + esp.stats.rx_bad) > 0u, "corruption really happened");
}

int main(void)
{
    test_list();
    test_open();
    test_rx();
    test_tx();
    test_round_robin();
    test_console();
    test_misc();
    test_end_to_end();
    TD_DONE();
}
