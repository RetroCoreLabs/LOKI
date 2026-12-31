/**************************************************************************
** HOST TEST - the ESP32's settings from LOKI (ndm_espcfg.c): both ends  **
** over the real frame layer, with damaged frames and restarts.           **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdlib.h>
#include <string.h>

#include "td_test.h"
#include "ndm_espcfg.h"
#include "ndm_esp_link.h"

/* ---- the sketch's part ---- */
static struct
{
    int      runs;
    unsigned n;
    char     w[NDM_ESPCFG_WORDS_MAX][NDM_ESPCFG_RUN_MAX];
    unsigned answer;        /* so many characters */
    bool     refuse;
} R;

static char answer_char(unsigned i) { return (char)('!' + (i * 7u + i / 90u) % 90u); }

static bool r_run(void *ctx, unsigned n, char **w, char *out, unsigned cap)
{
    unsigned i;

    (void)ctx;
    R.runs++;
    R.n = n;
    for (i = 0u; i < n; i++)
        strcpy(R.w[i], w[i]);
    for (i = 0u; i < R.answer && i < cap - 1u; i++)
        out[i] = answer_char(i);
    out[i] = '\0';
    return !R.refuse;
}

static ndm_link_arq     g_arq;
static ndm_espcfg_cli      g_cli;
static ndm_link_payload g_out;
static bool             g_hello_due;
static ndm_esp_link     g_el;
static ndm_espcfg_srv      g_srv;
static unsigned         g_damage;

static void rp_boot(uint8_t session)
{
    ndm_link_arq_init(&g_arq, session);
    ndm_espcfg_cli_init(&g_cli);
    ndm_link_payload_clear(&g_out);
    g_hello_due = true;
}

static void esp_boot(uint8_t session)
{
    ndm_el_init(&g_el, session, "esp", NULL);
    ndm_espcfg_srv_init(&g_srv, r_run, NULL);
    ndm_el_set_cfg(&g_el, &g_srv);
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
        ndm_espcfg_cli_fill(&g_cli, &g_out);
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
        ndm_espcfg_cli_peer_reset(&g_cli);
        ndm_link_payload_clear(&g_out);
        g_hello_due = true;
    }
    if (r & NDM_LINK_RX_DATA)
        while (ndm_link_msg_next(pl, len, &off, &m))
            (void)ndm_espcfg_cli_handle(&g_cli, &m);
}

static void pump(int n)
{
    while (n-- > 0)
    {
        exchange();
        ndm_espcfg_srv_poll(&g_srv);
    }
}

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
    CHECK(g_cli.state == NDM_ESPCFG_CLI_ENDED, what);
    CHECK_EQ(g_cli.status, status, what);
}

static bool all_zero(const void *b, size_t n)
{
    const uint8_t *p = (const uint8_t *)b;
    while (n-- > 0u) if (p[n] != 0u) return false;
    return true;
}

static bool answer_ok(unsigned n)
{
    unsigned i;
    if (g_cli.text_len != n || g_cli.text[n] != '\0') return false;
    for (i = 0u; i < n; i++) if (g_cli.text[i] != answer_char(i)) return false;
    return true;
}

int main(void)
{
    static const char *const ADD[] = { "USER", "ADD", "kari", " a \"b\"  c ", "ADMIN" };
    static const char *const ST[]  = { "STATUS" };
    static const char *const MANY[] = { "1", "2", "3", "4", "5", "6", "7" };
    char        big[NDM_ESPCFG_RUN_MAX + 1u];
    const char *one[1] = { big };

    srand(4711);

    printf("1. a command and its answer\n");
    fresh();
    R.answer = 20u;
    CHECK(ndm_espcfg_cli_run(&g_cli, 5u, ADD), "asked");
    CHECK(!ndm_espcfg_cli_run(&g_cli, 1u, ST), "one at a time");
    pump(8);
    ended(NDM_ESPCFG_OK, "done");
    CHECK(answer_ok(20u), "the answer");
    CHECK(R.n == 5u && strcmp(R.w[2], "kari") == 0 && strcmp(R.w[4], "ADMIN") == 0, "the words");
    CHECK(strcmp(R.w[3], " a \"b\"  c ") == 0, "spaces and quotes of a password are kept");
    CHECK(all_zero(g_cli.req, sizeof(g_cli.req)) && all_zero(g_srv.req, sizeof(g_srv.req)),
          "neither end keeps the password");

    printf("2. sizes\n");
    CHECK(!ndm_espcfg_cli_run(&g_cli, 0u, ST) && !ndm_espcfg_cli_run(&g_cli, 7u, MANY), "no words, too many words");
    memset(big, 'x', NDM_ESPCFG_RUN_MAX); big[NDM_ESPCFG_RUN_MAX] = '\0';
    CHECK(!ndm_espcfg_cli_run(&g_cli, 1u, one), "one character too many");
    big[NDM_ESPCFG_RUN_MAX - 1u] = '\0';
    R.answer = NDM_ESPCFG_TEXT_MAX;
    CHECK(ndm_espcfg_cli_run(&g_cli, 1u, one), "the longest");
    pump(20);
    ended(NDM_ESPCFG_OK, "done");
    CHECK(strcmp(R.w[0], big) == 0, "arrives whole");
    CHECK(answer_ok(NDM_ESPCFG_TEXT_MAX), "the longest answer too");
    R.answer = 0u;
    CHECK(ndm_espcfg_cli_run(&g_cli, 1u, ST), "asked");
    pump(8);
    ended(NDM_ESPCFG_OK, "an empty answer");
    CHECK(answer_ok(0u), "and the old one is gone");

    printf("3. refusals\n");
    R.refuse = true; R.answer = 10u;
    CHECK(ndm_espcfg_cli_run(&g_cli, 1u, ST), "asked");
    pump(8);
    ended(NDM_ESPCFG_REFUSED, "refused");
    CHECK(answer_ok(10u), "with the reason");
    {
        static const uint8_t NO_END[3] = { 'A', 0u, 'B' };
        static const uint8_t SEVEN[7]  = { 0u };
        ndm_link_msg m = { NDM_LINK_MSG_CFG_RUN, 9u, 3u, NO_END };
        int runs = R.runs;

        CHECK(ndm_espcfg_srv_handle(&g_srv, &m) && g_srv.refuse_status == NDM_ESPCFG_BAD_DATA && g_srv.refuse_due,
              "a last word with no end");
        m.data = SEVEN; m.len = 7u; g_srv.refuse_due = false;
        CHECK(ndm_espcfg_srv_handle(&g_srv, &m) && g_srv.refuse_due, "seven words");
        m.len = 0u; g_srv.refuse_due = false;
        CHECK(ndm_espcfg_srv_handle(&g_srv, &m) && g_srv.refuse_due, "nothing");
        g_srv.refuse_due = false;
        ndm_espcfg_srv_poll(&g_srv);
        CHECK_EQ(R.runs, runs, "none of them ran");
    }
    R.refuse = false; R.answer = NDM_ESPCFG_TEXT_MAX;
    CHECK(ndm_espcfg_cli_run(&g_cli, 1u, ST), "asked");
    pump(3);
    ndm_espcfg_cli_cancel(&g_cli);
    ended(NDM_ESPCFG_CANCELLED, "stopped waiting");
    CHECK(!ndm_espcfg_srv_idle(&g_srv), "the answer still goes out");
    CHECK(ndm_espcfg_cli_run(&g_cli, 1u, ST), "asked");
    pump(20);
    ended(NDM_ESPCFG_BUSY, "busy with the one before");
    CHECK_EQ(g_cli.text_len, 0u, "whose text is not taken for this one's");
    CHECK(ndm_el_cfg_told(&g_el), "all told");

    printf("4. damaged frames\n");
    fresh();
    g_damage = 4u;
    R.answer = 1500u;
    CHECK(ndm_espcfg_cli_run(&g_cli, 5u, ADD), "asked");
    pump(200);
    CHECK(g_el.frames_bad > 5u, "frames were damaged");
    ended(NDM_ESPCFG_OK, "done");
    CHECK_EQ(R.runs, 1, "run once, however often it was sent");
    CHECK(answer_ok(1500u), "the whole answer, once");

    printf("5. restarts\n");
    fresh();
    R.answer = 5u;
    CHECK(ndm_el_cfg_told(&g_el), "nothing to tell");
    CHECK(ndm_espcfg_cli_run(&g_cli, 1u, ST), "asked");
    while (R.runs == 0) pump(1);
    CHECK(!ndm_el_cfg_told(&g_el), "a restart waits for the answer to arrive");
    pump(4);
    CHECK(ndm_el_cfg_told(&g_el), "now it may");
    ended(NDM_ESPCFG_OK, "and it arrived");
    CHECK(ndm_espcfg_cli_run(&g_cli, 1u, ST), "asked");
    esp_boot(201u);
    pump(20);
    ended(NDM_ESPCFG_LINK_LOST, "the ESP restarted");
    CHECK(ndm_espcfg_cli_run(&g_cli, 1u, ST), "asked");
    while (R.runs == 1) exchange(), ndm_espcfg_srv_poll(&g_srv);
    rp_boot(202u);
    pump(20);
    CHECK(ndm_espcfg_srv_idle(&g_srv), "the RP2350 restarted: nobody waits");
    CHECK(ndm_espcfg_cli_run(&g_cli, 1u, ST), "asked");
    pump(8);
    ended(NDM_ESPCFG_OK, "and the next command works");
    CHECK_EQ(g_el.unknown_msgs, 0u, "no unknown message");

    TD_DONE();
}
