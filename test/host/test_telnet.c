/**************************************************************************
** HOST TEST - telnet protocol layer (src/net/ndm_telnet.c)               **
**                                                                        **
**  1. the opening offer, byte for byte;                                  **
**  2. answers to our own offers are not answered again (no loops);       **
**  3. unknown options refused once; a change asked by the client is      **
**     answered once;                                                     **
**  4. IAC IAC, sub-negotiation skipped, BREAK, sequences split over      **
**     calls;                                                             **
**  5. CR LF / CR NUL from an NVT client = one CR; kept in BINARY;        **
**  6. output: IAC doubled, CR NUL in NVT mode, a short buffer.           **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdint.h>
#include <string.h>

#include "td_test.h"
#include "ndm_telnet.h"

static uint8_t g_data[256];
static size_t  g_ndata;
static uint8_t g_reply[256];
static size_t  g_nreply;
static int     g_brk;

static void cb_data(void *ctx, uint8_t b) { (void)ctx; g_data[g_ndata++] = b; }
static void cb_reply(void *ctx, const uint8_t *d, size_t n)
{
    (void)ctx;
    memcpy(&g_reply[g_nreply], d, n);
    g_nreply += n;
}
static void cb_brk(void *ctx) { (void)ctx; g_brk++; }
static const ndm_tn_callbacks g_cb = { cb_data, cb_reply, cb_brk };

static void clear(void) { g_ndata = 0u; g_nreply = 0u; g_brk = 0; }

static void feed(ndm_telnet *t, const uint8_t *d, size_t n) { ndm_tn_input(t, d, n); }

int main(void)
{
    ndm_telnet t;
    uint8_t out[64];
    size_t n, taken;

    printf("1. opening offer\n");
    {
        static const uint8_t want[15] = {
            255, 251, 1,   255, 251, 3,   255, 251, 0,   255, 253, 3,   255, 253, 0 };
        ndm_tn_init(&t, &g_cb, NULL);
        n = ndm_tn_start(&t, out, sizeof(out));
        CHECK_EQ(n, 15u, "five commands");
        CHECK(memcmp(out, want, 15u) == 0, "WILL ECHO, WILL SGA, WILL BINARY, DO SGA, DO BINARY");
    }

    printf("2. the client agrees: nothing more is said\n");
    {
        static const uint8_t agree[15] = {
            255, 253, 1,   255, 253, 3,   255, 253, 0,   255, 251, 3,   255, 251, 0 };
        clear();
        feed(&t, agree, sizeof(agree));
        CHECK_EQ(g_nreply, 0u, "no reply to answers");
        CHECK(ndm_tn_us(&t, NDM_TN_OPT_ECHO) && ndm_tn_us(&t, NDM_TN_OPT_SGA) &&
              ndm_tn_us(&t, NDM_TN_OPT_BINARY), "our ECHO, SGA, BINARY on");
        CHECK(ndm_tn_him(&t, NDM_TN_OPT_SGA) && ndm_tn_him(&t, NDM_TN_OPT_BINARY),
              "client SGA, BINARY on");
        feed(&t, agree, sizeof(agree));
        CHECK_EQ(g_nreply, 0u, "the same again changes nothing: still no reply");
    }

    printf("3. unknown options, changes\n");
    {
        static const uint8_t naws[3]  = { 255, 251, 31 };   /* WILL NAWS   */
        static const uint8_t ttype[3] = { 255, 253, 24 };   /* DO TTYPE    */
        static const uint8_t noecho[3] = { 255, 254, 1 };   /* DONT ECHO   */
        static const uint8_t dont31[3] = { 255, 254, 31 };
        clear();
        feed(&t, naws, 3u);
        CHECK(g_nreply == 3u && g_reply[0] == 255 && g_reply[1] == 254 && g_reply[2] == 31,
              "WILL NAWS -> DONT NAWS");
        clear();
        feed(&t, ttype, 3u);
        CHECK(g_nreply == 3u && g_reply[1] == 252 && g_reply[2] == 24, "DO TTYPE -> WONT TTYPE");
        clear();
        feed(&t, dont31, 3u);
        CHECK_EQ(g_nreply, 0u, "DONT for something off: no reply");
        clear();
        feed(&t, noecho, 3u);
        CHECK(g_nreply == 3u && g_reply[1] == 252 && g_reply[2] == 1, "DONT ECHO -> WONT ECHO");
        CHECK(!ndm_tn_us(&t, NDM_TN_OPT_ECHO), "echo off");
        clear();
        feed(&t, noecho, 3u);
        CHECK_EQ(g_nreply, 0u, "again: no reply (no loop)");
    }

    printf("4. IAC IAC, SB, BREAK, split sequences\n");
    {
        static const uint8_t a[] = { 'A', 'B', 255 };
        static const uint8_t b[] = { 255, 'C', 255, 250, 31, 0, 80, 255, 255, 0, 24, 255, 240, 'D',
                                     255, 243, 'E', 255 };
        static const uint8_t c[] = { 253 };
        static const uint8_t d[] = { 3, 'F' };
        clear();
        feed(&t, a, sizeof(a));
        feed(&t, b, sizeof(b));
        feed(&t, c, sizeof(c));
        feed(&t, d, sizeof(d));
        CHECK_EQ(g_ndata, 7u, "seven data bytes");
        CHECK(g_ndata == 7u && memcmp(g_data, "AB\xff" "CDEF", 7u) == 0, "A B FF C D E F");
        CHECK_EQ(g_brk, 1, "one BREAK");
        CHECK_EQ(g_nreply, 0u, "DO SGA split over calls: already on, no reply");
    }

    printf("5. RETURN from an NVT client; BINARY keeps bytes\n");
    {
        static const uint8_t in[] = { 'x', 13, 10, 'y', 13, 0, 'z', 13, 'q', 13 };
        static const uint8_t in2[] = { 10, 'w' };
        ndm_tn_init(&t, &g_cb, NULL);              /* fresh: nothing agreed */
        clear();
        feed(&t, in, sizeof(in));
        feed(&t, in2, sizeof(in2));                /* CR at the end of a call, LF next */
        CHECK_EQ(g_ndata, 9u, "CR LF and CR NUL each one byte");
        CHECK(g_ndata == 9u && memcmp(g_data, "x\ry\rz\rq\rw", 9u) == 0, "x CR y CR z CR q CR w");
        {
            static const uint8_t will_bin[3] = { 255, 251, 0 };
            static const uint8_t in3[] = { 'a', 13, 10, 'b' };
            feed(&t, will_bin, 3u);
            clear();
            feed(&t, in3, sizeof(in3));
            CHECK(g_ndata == 4u && memcmp(g_data, "a\r\nb", 4u) == 0, "BINARY: CR LF kept");
        }
    }

    printf("6. output\n");
    {
        static const uint8_t s[] = { 'a', 13, 10, 'b', 13, 'c', 255, 13 };
        static const uint8_t want[] = { 'a', 13, 10, 'b', 13, 0, 'c', 255, 255, 13 };
        ndm_tn_init(&t, &g_cb, NULL);              /* NVT: we do not send BINARY */
        n = ndm_tn_output(&t, s, sizeof(s), out, sizeof(out), &taken);
        CHECK_EQ(taken, sizeof(s), "all taken");
        CHECK(n == sizeof(want) && memcmp(out, want, n) == 0, "CR NUL after a lone CR, FF doubled");
        n = ndm_tn_output(&t, (const uint8_t *)"x", 1u, out, sizeof(out), &taken);
        CHECK(n == 2u && out[0] == 0u && out[1] == 'x', "CR at the end of one call, NUL before the next byte");
        n = ndm_tn_output(&t, s, sizeof(s), out, 5u, &taken);
        CHECK(n == 5u && taken == 5u, "short buffer: a CR LF b CR fit, c needs NUL c: stops");
        {
            static const uint8_t bin[3] = { 255, 253, 0 };   /* DO BINARY */
            static const uint8_t s2[] = { 13, 'k', 255 };
            ndm_tn_init(&t, &g_cb, NULL);
            clear();
            feed(&t, bin, 3u);
            n = ndm_tn_output(&t, s2, sizeof(s2), out, sizeof(out), &taken);
            CHECK(n == 4u && out[0] == 13 && out[1] == 'k' && out[2] == 255 && out[3] == 255,
                  "BINARY: lone CR kept, FF still doubled");
        }
    }

    TD_DONE();
}
