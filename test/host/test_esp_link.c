/**************************************************************************
** HOST TEST - the ESP32's message layer (src/link/ndm_esp_link.c)        **
** against an RP2350 end made of the real frame layer and the real port   **
** side (ndm_link_char).                                                  **
**                                                                        **
**  1. the ESP's HELLO reaches the RP2350: role ESP32, build string       **
**  2. nothing but HELLO/PONG leaves the ESP before the RP2350's HELLO;   **
**     after it, a waiting port list request goes out and is answered    **
**  3. PING -> PONG with the same tag and cookie                          **
**  4. HDLC messages reach the route of their own channel only            **
**  5. an unknown message type is counted                                 **
**     (the first pairing is not a restart: the list asked for before it  **
**     survives)                                                          **
**  6. the RP2350 restarts: link down, HELLO again, sessions told, an     **
**     unanswered list ended as failed, routes lose their credit; up      **
**     again after the new HELLO                                          **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdint.h>
#include <string.h>

#include "td_test.h"
#include "ndm_link_proto.h"
#include "ndm_link_char.h"
#include "ndm_esp_link.h"

/* ---- RP2350 end -------------------------------------------------------------------- */
static ndm_link_arq  g_rp_arq;
static ndm_char_link g_rp_char;
static bool          g_rp_hello_due;
static ndm_link_payload g_rp_extra;          /* test messages to send once */

static struct
{
    int     hellos, char_msgs, pongs;
    uint8_t hello_role;
    char    hello_build[40];
    uint8_t pong_tag, pong[4];
} R;

static bool nop_put(void *c, uint8_t l, uint8_t b) { (void)c; (void)l; (void)b; return true; }
static uint16_t nop_level(void *c, uint8_t l) { (void)c; (void)l; return 0u; }
static uint16_t nop_get(void *c, uint8_t l, uint8_t *b, uint16_t m) { (void)c; (void)l; (void)b; (void)m; return 0u; }
static void nop_owner(void *c, uint8_t l, bool t) { (void)c; (void)l; (void)t; }
static void nop_brk(void *c, uint8_t l) { (void)c; (void)l; }
static const ndm_char_ops g_ops = { nop_put, nop_level, nop_get, nop_owner, nop_brk };

static void rp_boot(uint8_t session)
{
    ndm_char_port_cfg c;
    ndm_link_arq_init(&g_rp_arq, session);
    ndm_char_init(&g_rp_char);
    memset(&c, 0, sizeof(c));
    c.cls = NDM_CHAR_CLASS_TERMINAL;
    c.caps = NDM_CHAR_CAP_INPUT | NDM_CHAR_CAP_OUTPUT;
    c.rx_window = 32u;
    c.iox_base = 0300;
    strcpy(c.name, "TERM 1");
    c.ops = &g_ops;
    (void)ndm_char_add_port(&g_rp_char, &c);
    g_rp_hello_due = false;                  /* the test decides when */
    ndm_link_payload_clear(&g_rp_extra);
}

static void rp_dispatch(const uint8_t *pl, uint16_t len)
{
    uint16_t off = 0u;
    ndm_link_msg m;
    while (ndm_link_msg_next(pl, len, &off, &m))
    {
        if (m.type == NDM_LINK_MSG_HELLO)
        {
            uint16_t n = (uint16_t)(m.len - 6u);
            R.hellos++;
            R.hello_role = m.data[2];
            if (n > 39u) n = 39u;
            memcpy(R.hello_build, &m.data[6], n);
            R.hello_build[n] = '\0';
        }
        else if (m.type == NDM_LINK_MSG_PONG)
        {
            R.pongs++;
            R.pong_tag = m.tag;
            memcpy(R.pong, m.data, 4u);
        }
        else if (m.type >= 0x40u && m.type <= 0x4Fu)
        {
            R.char_msgs++;
            (void)ndm_char_handle(&g_rp_char, &m);
        }
    }
}

/* ---- ESP end ----------------------------------------------------------------------- */
static ndm_esp_link    g_el;
static ndm_char_client g_cc;
static ndm_hdlc_route  g_r0, g_r1;
static int g_list_done, g_closed, g_list_status;

static void cb_list(void *c, uint8_t st, uint8_t n) { (void)c; (void)n; g_list_done++; g_list_status = st; }
static void cb_closed(void *c, uint8_t p, uint8_t r) { (void)c; (void)p; (void)r; g_closed++; }
static void cb_open(void *c, uint8_t p, uint8_t s) { (void)c; (void)p; (void)s; }
static const ndm_cc_callbacks g_cb = { NULL, cb_list, cb_open, NULL, cb_closed };

static void exchange(void)
{
    static uint8_t f_rp[NDM_LINK_FRAME_SIZE], f_esp[NDM_LINK_FRAME_SIZE];
    static ndm_link_payload p;
    const uint8_t *pl;
    uint16_t len;
    unsigned r;

    if (ndm_link_arq_can_queue(&g_rp_arq))
    {
        ndm_link_payload_clear(&p);
        if (g_rp_hello_due)
        {
            uint8_t h[6 + 6] = { NDM_LINK_VERSION_MAJOR(NDM_LINK_VERSION), 0u, NDM_LINK_ROLE_RP2350, 0u,
                                 (uint8_t)(NDM_LINK_MAX_PAYLOAD & 0xFFu), (uint8_t)(NDM_LINK_MAX_PAYLOAD >> 8),
                                 'R', 'P', '-', 'T', 'S', 'T' };
            if (ndm_link_msg_put(&p, NDM_LINK_MSG_HELLO, 0u, h, sizeof(h)))
                g_rp_hello_due = false;
        }
        if (g_rp_extra.len > 0u && p.len + g_rp_extra.len <= NDM_LINK_MAX_PAYLOAD)
        {
            memcpy(&p.buf[p.len], g_rp_extra.buf, g_rp_extra.len);
            p.len = (uint16_t)(p.len + g_rp_extra.len);
            ndm_link_payload_clear(&g_rp_extra);
        }
        ndm_char_fill(&g_rp_char, &p);
        if (p.len > 0u)
            (void)ndm_link_arq_queue(&g_rp_arq, p.buf, p.len);
    }
    ndm_link_arq_prepare(&g_rp_arq, f_rp);
    ndm_el_prepare(&g_el, f_esp);
    ndm_el_receive(&g_el, f_rp);
    r = ndm_link_arq_receive(&g_rp_arq, f_esp, &pl, &len);
    if (r & NDM_LINK_RX_PEER_RESET)
        ndm_char_peer_reset(&g_rp_char);
    if (r & NDM_LINK_RX_DATA)
        rp_dispatch(pl, len);
}

static void pump(int n) { while (n-- > 0) exchange(); }

int main(void)
{
    memset(&R, 0, sizeof(R));
    rp_boot(11u);
    ndm_cc_init(&g_cc, &g_cb, NULL);
    ndm_hr_init(&g_r0, 0u, 0u);
    ndm_hr_init(&g_r1, 1u, 0u);
    ndm_el_init(&g_el, 22u, "esp-test 1.0", &g_cc);
    CHECK(ndm_el_add_route(&g_el, &g_r0) && ndm_el_add_route(&g_el, &g_r1), "two routes");

    printf("1. HELLO to the RP2350\n");
    CHECK(ndm_cc_list(&g_cc), "a list request waits");
    pump(6);
    CHECK(R.hellos >= 1, "HELLO arrived");
    CHECK_EQ(R.hello_role, NDM_LINK_ROLE_ESP32, "role ESP32");
    CHECK(strcmp(R.hello_build, "esp-test 1.0") == 0, "build string");

    printf("2. nothing else before the RP2350's HELLO\n");
    CHECK(!g_el.up, "link not up");
    CHECK_EQ(R.char_msgs, 0, "no CHAR message yet");
    g_rp_hello_due = true;
    pump(8);
    CHECK(g_el.up, "up after the RP2350's HELLO");
    CHECK(strcmp(g_el.peer_build, "RP-TST") == 0, "peer build kept");
    CHECK(R.char_msgs >= 1, "the list request went out");
    CHECK_EQ(g_list_done, 1, "and was answered");

    printf("3. PING\n");
    {
        static const uint8_t cookie[4] = { 1, 2, 3, 4 };
        CHECK(ndm_link_msg_put(&g_rp_extra, NDM_LINK_MSG_PING, 77u, cookie, 4u), "PING queued");
        pump(6);
        CHECK_EQ(R.pongs, 1, "one PONG");
        CHECK(R.pong_tag == 77u && memcmp(R.pong, cookie, 4u) == 0, "same tag and cookie");
    }

    printf("4. HDLC by channel\n");
    {
        uint8_t cr[2] = { 1u, 3u };            /* channel 1, three frames */
        uint8_t before0 = g_r0.credit_up;
        CHECK(ndm_link_msg_put(&g_rp_extra, NDM_LINK_MSG_HDLC_CREDIT, 0u, cr, 2u), "credit queued");
        pump(6);
        CHECK_EQ(g_r1.credit_up, 3u, "route 1 got it");
        CHECK_EQ(g_r0.credit_up, before0, "route 0 did not");
    }

    printf("5. unknown type\n");
    {
        uint8_t x = 0u;
        uint32_t before = g_el.unknown_msgs;
        CHECK(ndm_link_msg_put(&g_rp_extra, 0x3Eu, 0u, &x, 1u), "queued");
        pump(6);
        CHECK_EQ(g_el.unknown_msgs, before + 1u, "counted");
    }

    printf("6. the RP2350 restarts\n");
    {
        int hellos = R.hellos;
        CHECK(ndm_cc_open(&g_cc, 1u, 0u), "open port 1");
        pump(6);
        CHECK(ndm_cc_is_open(&g_cc, 1u), "open");
        CHECK(ndm_cc_list(&g_cc), "a list asked for, not answered before the restart");
        rp_boot(33u);
        pump(6);
        CHECK_EQ(g_el.peer_resets, 1u, "restart seen");
        CHECK(!g_el.up, "link down");
        CHECK(R.hellos > hellos, "HELLO sent again");
        CHECK_EQ(g_closed, 1, "the session was told");
        CHECK_EQ(g_list_done, 2, "the unanswered list was ended too");
        CHECK_EQ(g_list_status, NDM_CC_CLOSED_PEER_RESET, "as failed");
        CHECK_EQ(g_r1.credit_up, 0u, "route credit gone");
        g_rp_hello_due = true;
        pump(6);
        CHECK(g_el.up, "up again");
    }

    /* Seen on the rev1 board, 2026-12-28: the ESP restarted and happened to draw
     * the session number it had before. The RP2350 saw no restart, waited for
     * the next SEQ of the old life, and both ends repeated for ever. */
    printf("7. a restart with the SAME session number\n");
    {
        int hellos = R.hellos;
        uint8_t sess = g_el.arq.session;

        ndm_cc_init(&g_cc, &g_cb, NULL);
        ndm_el_init(&g_el, sess, "esp-test 2.0", &g_cc);
        pump(6);
        g_rp_hello_due = true;             /* the RP2350 greets every new session */
        pump(30);
        CHECK(R.hellos > hellos, "the ESP's HELLO arrived");
        CHECK(strcmp(R.hello_build, "esp-test 2.0") == 0, "from the new life");
        CHECK(g_el.up, "ESP restarted: link up again");

        rp_boot(g_rp_arq.session);
        hellos = R.hellos;
        pump(6);
        g_rp_hello_due = true;
        pump(30);
        CHECK(R.hellos > hellos, "RP2350 restarted: it got a HELLO");
        CHECK(g_el.up, "RP2350 restarted: link up again");
        CHECK(!ndm_link_arq_wants_exchange(&g_rp_arq), "nothing repeated for ever");
    }

    TD_DONE();
}
