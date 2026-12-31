/**************************************************************************
** HOST TEST - the ESP32's Wi-Fi set from LOKI (ndm_net_ctl.c): both ends **
** over the real frame layer, with damaged frames and restarts.           **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdlib.h>
#include <string.h>

#include "td_test.h"
#include "ndm_net_ctl.h"
#include "ndm_esp_link.h"

/* ---- the sketch's part: a radio that does what the test says ---- */
static struct
{
    int  scans, joins, forgets, pings, fetches, stops;
    char url[NDM_NET_URL_MAX + 1u], file[NDM_NET_FILE_MAX + 1u];
    uint8_t fetch_rc;
    char host[NDM_NET_HOST_MAX + 1u];
    bool refuse;
    char ssid[NDM_NET_SSID_MAX + 1u], pass[NDM_NET_PASS_MAX + 1u];
    ndm_net_state st;
} R;

static void r_state(void *c, ndm_net_state *o) { (void)c; *o = R.st; }
static bool r_scan(void *c) { (void)c; R.scans++; return !R.refuse; }
static bool r_join(void *c, const char *s, const char *p)
{
    (void)c; R.joins++; strcpy(R.ssid, s); strcpy(R.pass, p); return !R.refuse;
}
static bool r_forget(void *c) { (void)c; R.forgets++; return !R.refuse; }
static bool r_ping(void *c, const char *h) { (void)c; R.pings++; strcpy(R.host, h); return !R.refuse; }
static uint8_t r_fetch(void *c, const char *u, const char *f)
{
    (void)c; R.fetches++; strcpy(R.url, u); strcpy(R.file, f); return R.fetch_rc;
}
static void r_stop(void *c) { (void)c; R.stops++; }
static const ndm_net_ops OPS = { r_state, r_scan, r_join, r_ping, r_forget, r_fetch, r_stop };

static ndm_link_arq     g_arq;
static ndm_net_cli      g_cli;
static ndm_link_payload g_out;
static bool             g_hello_due;
static ndm_esp_link     g_el;
static ndm_net_srv      g_srv;
static unsigned         g_damage;

static void rp_boot(uint8_t session)
{
    ndm_link_arq_init(&g_arq, session);
    ndm_net_cli_init(&g_cli);
    ndm_link_payload_clear(&g_out);
    g_hello_due = true;
}

static void esp_boot(uint8_t session)
{
    ndm_el_init(&g_el, session, "esp", NULL);
    ndm_net_srv_init(&g_srv, &OPS, NULL);
    ndm_el_set_net(&g_el, &g_srv);
}

static void damage(uint8_t *f)
{
    if (g_damage != 0u && (unsigned)rand() % g_damage == 0u)
        f[(unsigned)rand() % NDM_LINK_FRAME_SIZE] ^= 0x10u;
}

static void exchange(void)
{
    static uint8_t a[NDM_LINK_FRAME_SIZE], b[NDM_LINK_FRAME_SIZE];
    const uint8_t *pl;
    uint16_t len, off = 0u;
    ndm_link_msg m;
    unsigned r;

    if (ndm_link_arq_can_queue(&g_arq))
    {
        if (g_hello_due)
        {
            uint8_t h[6] = { NDM_LINK_VERSION_MAJOR(NDM_LINK_VERSION), 0u, NDM_LINK_ROLE_RP2350, 0u, 0u, 0u };
            g_hello_due = !ndm_link_msg_put(&g_out, NDM_LINK_MSG_HELLO, 0u, h, sizeof(h));
        }
        ndm_net_cli_fill(&g_cli, &g_out);
        if (g_out.len > 0u && ndm_link_arq_queue(&g_arq, g_out.buf, g_out.len))
            ndm_link_payload_clear(&g_out);
    }
    ndm_link_arq_prepare(&g_arq, a);
    ndm_el_prepare(&g_el, b);
    damage(a);
    damage(b);
    ndm_el_receive(&g_el, a);
    r = ndm_link_arq_receive(&g_arq, b, &pl, &len);
    if (r & NDM_LINK_RX_PEER_RESET)
    {
        ndm_net_cli_peer_reset(&g_cli);
        ndm_link_payload_clear(&g_out);
        g_hello_due = true;
    }
    if (r & NDM_LINK_RX_DATA)
        while (ndm_link_msg_next(pl, len, &off, &m))
            (void)ndm_net_cli_handle(&g_cli, &m);
}

static void pump(int n) { while (n-- > 0) exchange(); }

static void fresh(void)
{
    static uint8_t s = 1u;
    memset(&R, 0, sizeof(R));
    g_damage = 0u;
    rp_boot(s++);
    esp_boot(s++);
    pump(8);
    CHECK(g_el.up, "link up");
}

static void ended(uint8_t status, const char *what)
{
    CHECK(g_cli.state == NDM_NET_CLI_ENDED, what);
    CHECK_EQ(g_cli.status, status, what);
}

static bool all_zero(const uint8_t *p, size_t n)
{
    while (n-- > 0u) if (p[n] != 0u) return false;
    return true;
}

static void list(void)
{
    unsigned i;
    char name[NDM_NET_SSID_MAX + 1u];

    ndm_net_srv_found(&g_srv, "", -20, true);           /* hidden */
    ndm_net_srv_found(&g_srv, "Two words", -70, true);
    ndm_net_srv_found(&g_srv, "Cafe", -50, false);
    ndm_net_srv_found(&g_srv, "Two words", -40, true);  /* a nearer access point */
    ndm_net_srv_found(&g_srv, "Two words", -90, true);
    for (i = 0u; i < 40u; i++)                          /* more than fit, long names */
    {
        snprintf(name, sizeof(name), "network-with-a-very-long-name-%02u", i);
        ndm_net_srv_found(&g_srv, name, -100 + (int)i, true);
    }
}

static void list_ok(void)
{
    unsigned i;

    CHECK_EQ(g_cli.n_found, NDM_NET_FOUND_MAX, "a full list");
    CHECK(strcmp(g_cli.found[0].ssid, "Two words") == 0 && g_cli.found[0].rssi == -40, "strongest first, once");
    CHECK(strcmp(g_cli.found[1].ssid, "Cafe") == 0 && !g_cli.found[1].secured, "open network");
    CHECK(g_cli.found[0].secured, "network with a password");
    CHECK_EQ(g_cli.found[2].rssi, -61, "of the rest, the strongest were kept");
    for (i = 1u; i < g_cli.n_found; i++)
        if (g_cli.found[i].rssi > g_cli.found[i - 1u].rssi)
            CHECK(false, "in order");
}

int main(void)
{
    char s33[34], p65[66];

    srand(4711);
    memset(s33, 's', 33u); s33[33] = '\0';
    memset(p65, 'p', 65u); p65[65] = '\0';

    printf("1. the state\n");
    fresh();
    R.st.state = NDM_NET_ST_UP;
    R.st.rssi  = -61;
    R.st.ip[0] = 192u; R.st.ip[3] = 200u;
    memcpy(R.st.ssid, s33, 32u);
    CHECK(ndm_net_cli_get(&g_cli), "asked");
    CHECK(!ndm_net_cli_scan(&g_cli), "one at a time");
    pump(6);
    ended(NDM_NET_OK, "answered");
    CHECK(memcmp(&g_cli.net, &R.st, sizeof(R.st)) == 0, "all of it, a 32-character name too");

    printf("2. a scan\n");
    fresh();
    CHECK(ndm_net_cli_scan(&g_cli), "asked");
    pump(10);
    CHECK(R.scans == 1 && g_cli.state == NDM_NET_CLI_RUNNING, "waits for the radio");
    list();
    ndm_net_srv_end(&g_srv, NDM_NET_OK, 0u);
    pump(20);
    ended(NDM_NET_OK, "done");
    list_ok();
    CHECK(ndm_net_cli_scan(&g_cli), "again");
    pump(10);
    ndm_net_srv_end(&g_srv, NDM_NET_OK, 0u);
    pump(20);
    CHECK_EQ(g_cli.n_found, 0u, "an empty list is empty");

    printf("3. joining\n");
    fresh();
    CHECK(!ndm_net_cli_join(&g_cli, "", "x") && !ndm_net_cli_join(&g_cli, s33, "x") &&
          !ndm_net_cli_join(&g_cli, "x", p65), "impossible ones refused here");
    CHECK(ndm_net_cli_join(&g_cli, "Two words", " pass word "), "asked");
    pump(10);
    CHECK(strcmp(R.ssid, "Two words") == 0 && strcmp(R.pass, " pass word ") == 0, "spaces kept");
    CHECK(all_zero(g_cli.req, sizeof(g_cli.req)), "the password is not kept once sent");
    CHECK(g_cli.state == NDM_NET_CLI_RUNNING, "waits for the join");
    ndm_net_srv_end(&g_srv, NDM_NET_NOT_JOINED, 15u);
    pump(10);
    ended(NDM_NET_NOT_JOINED, "not joined");
    CHECK_EQ(g_cli.reason, 15, "and why");
    p65[64] = '\0'; s33[32] = '\0';
    CHECK(ndm_net_cli_join(&g_cli, s33, p65), "the longest ones");
    pump(10);
    CHECK(strcmp(R.ssid, s33) == 0 && strcmp(R.pass, p65) == 0, "arrive whole");
    ndm_net_srv_end(&g_srv, NDM_NET_OK, 0u);
    pump(10);
    ended(NDM_NET_OK, "joined");
    CHECK(ndm_net_cli_join(&g_cli, "Cafe", ""), "an open network");
    pump(10);
    CHECK(strcmp(R.ssid, "Cafe") == 0 && R.pass[0] == '\0', "no password");

    printf("4. refusals\n");
    ndm_net_cli_cancel(&g_cli);                 /* the join above still runs */
    ended(NDM_NET_CANCELLED, "stopped waiting");
    CHECK(ndm_net_cli_forget(&g_cli), "asked");
    pump(10);
    ended(NDM_NET_BUSY, "busy with the join");
    CHECK(R.forgets == 0, "and nothing was forgotten");
    CHECK(ndm_net_cli_get(&g_cli), "the state is answered meanwhile");
    pump(10);
    ended(NDM_NET_OK, "answered");
    CHECK(ndm_net_cli_get(&g_cli), "asked");
    ndm_net_srv_end(&g_srv, NDM_NET_NOT_JOINED, 1u);
    pump(10);
    ended(NDM_NET_OK, "the old join's late result ends nothing else");
    R.refuse = true;
    CHECK(ndm_net_cli_scan(&g_cli), "asked"); pump(10); ended(NDM_NET_FAILED, "scan did not start");
    CHECK(ndm_net_cli_join(&g_cli, "a", "b"), "asked"); pump(10); ended(NDM_NET_FAILED, "join did not start");
    CHECK(ndm_net_cli_forget(&g_cli), "asked"); pump(10); ended(NDM_NET_FAILED, "store did not take it");
    R.refuse = false;
    CHECK(ndm_net_cli_forget(&g_cli), "asked"); pump(10); ended(NDM_NET_OK, "forgotten");
    {
        /* longer than the message, then a name longer than allowed */
        uint8_t d[40] = { 9u, 'x' };
        ndm_link_msg m = { NDM_LINK_MSG_NET_JOIN, 77u, 2u, d };
        int joins = R.joins;

        CHECK(ndm_net_srv_handle(&g_srv, &m) && g_srv.refuse_due, "bad length refused");
        CHECK_EQ(g_srv.refuse_status, NDM_NET_BAD_DATA, "as bad data");
        g_srv.refuse_due = false;
        d[0] = 33u; m.len = 34u;
        CHECK(ndm_net_srv_handle(&g_srv, &m) && g_srv.refuse_due, "long name refused");
        g_srv.refuse_due = false;
        m.len = 0u;
        CHECK(ndm_net_srv_handle(&g_srv, &m) && g_srv.refuse_due, "empty message refused");
        CHECK_EQ(R.joins, joins, "the radio was left alone");
    }

    printf("5. damaged frames\n");
    fresh();
    g_damage = 4u;
    CHECK(ndm_net_cli_scan(&g_cli), "asked");
    pump(60);
    CHECK_EQ(R.scans, 1, "one scan, however often it was sent");
    list();
    ndm_net_srv_end(&g_srv, NDM_NET_OK, 0u);
    pump(300);
    CHECK(g_el.frames_bad > 5u, "frames were damaged");
    ended(NDM_NET_OK, "done");
    list_ok();

    printf("6. restarts\n");
    fresh();
    CHECK(ndm_net_cli_scan(&g_cli), "asked");
    pump(10);
    esp_boot(201u);
    pump(20);
    ended(NDM_NET_LINK_LOST, "the ESP restarted");
    CHECK(ndm_net_cli_join(&g_cli, "a", "b"), "asked");
    pump(10);
    rp_boot(202u);
    pump(20);
    CHECK(ndm_net_cli_scan(&g_cli), "after the RP2350 restarted");
    pump(10);
    ended(NDM_NET_BUSY, "the join still runs");
    ndm_net_srv_end(&g_srv, NDM_NET_OK, 0u);
    CHECK(!g_srv.result_due, "nobody waits for its result");
    CHECK(ndm_net_cli_scan(&g_cli), "asked");
    pump(10);
    CHECK_EQ(R.scans, 2, "and the next request works");
    CHECK_EQ(g_el.unknown_msgs, 0u, "no unknown message");

    printf("7. ping\n");
    {
        static const uint8_t ip[4] = { 10u, 0u, 200u, 7u };
        char     h64[65];
        unsigned i;

        memset(h64, 'h', 64u); h64[64] = '\0';
        fresh();
        CHECK(!ndm_net_cli_ping(&g_cli, "") && !ndm_net_cli_ping(&g_cli, h64), "impossible ones refused here");
        h64[63] = '\0';
        CHECK(ndm_net_cli_ping(&g_cli, h64), "the longest name");
        pump(10);
        CHECK(strcmp(R.host, h64) == 0, "arrives whole");
        ndm_net_srv_pong(&g_srv, ip, true, 300u);
        pump(6);
        CHECK(g_cli.state == NDM_NET_CLI_RUNNING && g_cli.n_pong == 1u, "the first answer is there before the end");
        CHECK(g_cli.pong[0].ok && g_cli.pong[0].ms == 300u && memcmp(g_cli.pong[0].ip, ip, 4u) == 0, "all of it");
        ndm_net_srv_pong(&g_srv, ip, false, 0u);
        ndm_net_srv_pong(&g_srv, ip, true, 70000u);
        ndm_net_srv_pong(&g_srv, ip, true, 0u);
        ndm_net_srv_pong(&g_srv, ip, true, 1u);         /* one too many */
        ndm_net_srv_end(&g_srv, NDM_NET_OK, 0u);
        pump(10);
        ended(NDM_NET_OK, "done");
        CHECK_EQ(g_cli.n_pong, NDM_NET_PINGS, "as many as were sent");
        CHECK(!g_cli.pong[1].ok, "no answer");
        CHECK_EQ(g_cli.pong[2].ms, 0xFFFF, "a time too long to tell is the longest");
        CHECK(g_cli.pong[3].ok && g_cli.pong[3].ms == 0u, "under a millisecond");

        CHECK(ndm_net_cli_ping(&g_cli, "nobody"), "asked");
        CHECK_EQ(g_cli.n_pong, 0u, "the old answers are gone");
        pump(10);
        ndm_net_srv_end(&g_srv, NDM_NET_NO_HOST, 0u);
        pump(10);
        ended(NDM_NET_NO_HOST, "unknown name");

        CHECK(ndm_net_cli_ping(&g_cli, "a"), "asked");
        pump(10);
        ndm_net_cli_cancel(&g_cli);
        CHECK(ndm_net_cli_ping(&g_cli, "b"), "again at once");
        pump(10);
        ended(NDM_NET_BUSY, "the first still runs");
        ndm_net_srv_pong(&g_srv, ip, true, 1u);
        pump(10);
        CHECK_EQ(g_cli.n_pong, 0u, "and its answers are not the second's");
        ndm_net_srv_end(&g_srv, NDM_NET_OK, 0u);
        pump(10);

        CHECK(ndm_net_cli_ping(&g_cli, "c"), "asked");
        pump(10);
        g_damage = 3u;
        for (i = 0u; i < NDM_NET_PINGS; i++)
        {
            ndm_net_srv_pong(&g_srv, ip, true, i + 1u);
            pump(3);
        }
        ndm_net_srv_end(&g_srv, NDM_NET_OK, 0u);
        pump(200);
        g_damage = 0u;
        ended(NDM_NET_OK, "over damaged frames");
        CHECK_EQ(g_cli.n_pong, NDM_NET_PINGS, "all answers, each once");
        for (i = 0u; i < g_cli.n_pong; i++)
            CHECK_EQ(g_cli.pong[i].ms, i + 1u, "in order");

        CHECK(ndm_net_cli_ping(&g_cli, "d"), "asked");
        pump(10);
        rp_boot(203u);
        pump(20);
        ndm_net_srv_pong(&g_srv, ip, true, 1u);
        ndm_net_srv_end(&g_srv, NDM_NET_OK, 0u);
        CHECK(!g_srv.result_due && g_srv.n_pong_sent == g_srv.n_pong, "nobody waits after a restart");
        R.refuse = true;
        CHECK(ndm_net_cli_ping(&g_cli, "e"), "asked"); pump(10); ended(NDM_NET_FAILED, "did not start");
        CHECK_EQ(g_el.unknown_msgs, 0u, "no unknown message");
    }

    printf("8. fetching a file\n");
    {
        char u201[202], f101[102];
        unsigned i;

        memset(u201, 'u', 201u); u201[201] = '\0';
        memset(f101, 'f', 101u); f101[101] = '\0';
        fresh();
        CHECK(!ndm_net_cli_fetch(&g_cli, "", "/a") && !ndm_net_cli_fetch(&g_cli, "https://a", "") &&
              !ndm_net_cli_fetch(&g_cli, u201, "/a") && !ndm_net_cli_fetch(&g_cli, "https://a", f101),
              "impossible ones refused here");
        u201[200] = '\0'; f101[100] = '\0';
        CHECK(ndm_net_cli_fetch(&g_cli, u201, f101), "the longest ones");
        pump(10);
        CHECK(strcmp(R.url, u201) == 0 && strcmp(R.file, f101) == 0, "arrive whole");
        ndm_net_srv_progress(&g_srv, 70000u, 1337612u);
        pump(6);
        CHECK(g_cli.state == NDM_NET_CLI_RUNNING && g_cli.done == 70000u && g_cli.total == 1337612u, "how far it is");
        CHECK(ndm_net_cli_get(&g_cli) == false, "one at a time");
        ndm_net_srv_progress(&g_srv, 1337612u, 1337612u);
        ndm_net_srv_end(&g_srv, NDM_NET_OK, 0u);
        pump(10);
        ended(NDM_NET_OK, "done");
        CHECK_EQ(g_cli.done, 1337612u, "the last progress comes before the result");

        CHECK(ndm_net_cli_fetch(&g_cli, "https://a", "/b"), "asked");
        CHECK(g_cli.done == 0u && g_cli.total == 0u, "from the start again");
        ndm_net_cli_stop(&g_cli);                       /* before it has even gone out */
        pump(10);
        CHECK_EQ(R.stops, 1, "stopped, after it was started");
        CHECK_EQ(R.fetches, 2, "once");
        CHECK(g_cli.state == NDM_NET_CLI_RUNNING, "waits for the end");
        ndm_net_srv_end(&g_srv, NDM_NET_CANCELLED, 0u);
        pump(10);
        ended(NDM_NET_CANCELLED, "stopped");
        ndm_net_cli_stop(&g_cli);
        pump(10);
        CHECK_EQ(R.stops, 1, "nothing runs: nothing to stop");

        R.fetch_rc = NDM_NET_BUSY;
        CHECK(ndm_net_cli_fetch(&g_cli, "https://a", "/b"), "asked");
        pump(10);
        ended(NDM_NET_BUSY, "the sketch says why not");
        R.fetch_rc = NDM_NET_OK;

        CHECK(ndm_net_cli_ping(&g_cli, "a"), "asked");
        pump(10);
        ndm_net_srv_progress(&g_srv, 1u, 2u);
        CHECK(!g_srv.progress_due, "no progress of something else");
        ndm_net_srv_end(&g_srv, NDM_NET_OK, 0u);
        pump(10);

        g_damage = 3u;
        CHECK(ndm_net_cli_fetch(&g_cli, "https://a", "/b"), "asked");
        for (i = 1u; i <= 50u; i++)
        {
            pump(5);
            ndm_net_srv_progress(&g_srv, i, 50u);
        }
        ndm_net_srv_end(&g_srv, NDM_NET_CARD, NDM_LINK_ERR_FULL);
        pump(200);
        g_damage = 0u;
        ended(NDM_NET_CARD, "over damaged frames");
        CHECK(g_cli.reason == NDM_LINK_ERR_FULL && g_cli.done == 50u, "with its reason");

        i = (unsigned)R.stops;
        CHECK(ndm_net_cli_fetch(&g_cli, "https://a", "/b"), "asked");
        pump(10);
        rp_boot(204u);
        pump(20);
        CHECK_EQ(R.stops, i + 1u, "LOKI restarted: the fetch is given up");
        ndm_net_srv_end(&g_srv, NDM_NET_CANCELLED, 0u);
        CHECK(!g_srv.result_due, "and nobody waits for its result");
        {
            uint8_t d[8] = { 3u, 'u', 'r', 'l' };
            ndm_link_msg m = { NDM_LINK_MSG_NET_FETCH, 9u, 4u, d };
            int n = R.fetches;

            CHECK(ndm_net_srv_handle(&g_srv, &m) && g_srv.refuse_due, "no file name: refused");
            g_srv.refuse_due = false;
            m.len = 0u;
            CHECK(ndm_net_srv_handle(&g_srv, &m) && g_srv.refuse_due, "empty: refused");
            CHECK_EQ(R.fetches, n, "nothing was started");
        }
        CHECK_EQ(g_el.unknown_msgs, 0u, "no unknown message");
    }

    TD_DONE();
}
