/**************************************************************************
** HOST TEST - ndm_config.c: LOKI's saved configuration                  **
**                                                                       **
**  1. Every kind's thumbwheel limit equals what the real NDDeviceCore    **
**     init function accepts (highest accepted, next refused), and the    **
**     IOX base shown is the one the core sets.                          **
**  2. Defaults = the device set LOKI has always built.                   **
**  3. Text: write -> parse -> equal; a full example; comments, CRLF.     **
**  4. Bad lines are reported with their line number and skipped.         **
**  5. Two controllers of one kind; same address refused; terminal       **
**     thumbwheels 0 and 1 are the same address.                         **
**  6. Images: per kind + thumbwheel + unit, unit range, unknown          **
**     controller, clearing; removing a device removes its images.       **
**  7. Memory: 16K-word steps, past 16M words refused, off.              **
**  8. The old /ndm.cfg image lines.                                      **
**  9. Restart needed: devices / memory yes, images no.                   **
** 10. Flash record: good, blank, one flipped bit, other version.         **
***************************************************************************/
#include <stdint.h>
#include <string.h>

#include "td_test.h"
#include "ndm_config.h"

#include "nd_terminal.h"
#include "nd_lineprinter.h"
#include "nd_tape400.h"
#include "nd_floppy_dma.h"
#include "nd_smd.h"
#include "nd_scsi.h"
#include "nd_winchester.h"
#include "nd_hdlc.h"

/* Try the real core: does init accept this thumbwheel, and at which base? */
static int no_byte(void *ctx) { (void)ctx; return -1; }

static bool core_init(ndm_kind k, uint8_t tw, uint16_t *base)
{
    static nd_terminal t;  static nd_lineprinter lp;  static nd_tape400 tp;
    static nd_floppy_dma f; static nd_smd s;          static nd_winchester w;
    static nd_scsi sc;
    static nd_hdlc h;
    /* Dummy objects: the cores only refuse NULL pointers; nothing is run. */
    static nd_bus_hal hal; static nd_char_queue cq; static nd_storage st;
    static nd_dma_engine dma; static nd_storage_queue sq;
    bool ok = false;
    nd_device *d = NULL;

    st.get_byte = no_byte;   /* the tape reader wants a byte source */

    switch (k)
    {
    case NDM_KIND_TERMINAL:    ok = nd_terminal_init(&t, tw, &hal, NULL, &cq);     d = &t.base;  break;
    case NDM_KIND_LINEPRINTER: ok = nd_lineprinter_init(&lp, tw, &hal, NULL, &cq); d = &lp.base; break;
    case NDM_KIND_TAPE400:     ok = nd_tape400_init(&tp, tw, &hal, NULL, &st);     d = &tp.base; break;
    case NDM_KIND_FLOPPY:      ok = nd_floppy_dma_init(&f, tw, &hal, NULL, &dma, &sq); d = &f.base; break;
    case NDM_KIND_SMD:         ok = nd_smd_init(&s, tw, &hal, NULL, &dma, &sq);    d = &s.base;  break;
    case NDM_KIND_WINCHESTER:  ok = nd_winchester_init(&w, tw, &hal, NULL, &dma, &sq); d = &w.base; break;
    case NDM_KIND_SCSI:        ok = nd_scsi_init(&sc, tw, &hal, NULL, &dma);        d = &sc.base; break;
    case NDM_KIND_HDLC:        ok = nd_hdlc_init(&h, tw, &hal, NULL, &dma, NULL, NULL); d = &h.base; break;
    default: break;
    }
    if (ok && base != NULL)
        *base = (uint16_t)d->start_address;
    return ok;
}

static unsigned g_errs;
static unsigned g_err_line[16];
static void on_err(void *ctx, unsigned line, const char *why)
{
    (void)ctx;
    printf("    (expected) line %u: %s\n", line, why);
    if (g_errs < 16u)
        g_err_line[g_errs] = line;
    g_errs++;
}

static void roundtrip(const ndm_config *c, const char *what)
{
    static char buf[NDM_CFG_TEXT_MAX];
    static ndm_config back;
    size_t n = ndm_config_write(c, buf, sizeof(buf));

    CHECK(n > 0u, what);
    CHECK_EQ(ndm_config_parse(&back, buf, n, NULL, NULL), 0u, "own text parses clean");
    CHECK(ndm_config_equal(c, &back), what);
}

int main(void)
{
    static ndm_config c, d;
    unsigned k;

    printf("1. thumbwheel limits against the real device cores\n");
    for (k = 1u; k < NDM_KIND_COUNT; k++)
    {
        uint8_t max = ndm_kind_max_tw((ndm_kind)k), tw;
        uint16_t base = 0u;
        for (tw = 0u; tw < ndm_kind_min_tw((ndm_kind)k); tw++)
        {
            CHECK(!core_init((ndm_kind)k, tw, NULL), "core refuses those below the lowest");
            ndm_config_defaults(&c);
            CHECK(ndm_config_add_device(&c, (ndm_kind)k, tw) != NULL, "and so does the configuration");
            CHECK_EQ(ndm_kind_iox((ndm_kind)k, tw), 0u, "no address");
        }
        for (; tw <= max; tw++)
        {
            CHECK(core_init((ndm_kind)k, tw, &base), "core accepts every thumbwheel up to the limit");
            if (ndm_kind_iox((ndm_kind)k, tw) != 0u)
                CHECK_EQ(ndm_kind_iox((ndm_kind)k, tw), base, "IOX base as the core sets it");
        }
        CHECK(!core_init((ndm_kind)k, (uint8_t)(max + 1u), NULL), "core refuses the next one");
    }
    CHECK_EQ(ndm_kind_units(NDM_KIND_FLOPPY), 4u, "floppy: 4 drives");
    CHECK_EQ(ndm_kind_units(NDM_KIND_SMD), ND_SMD_MAX_UNITS, "smd units = ND_SMD_MAX_UNITS");
    CHECK_EQ(ndm_kind_units(NDM_KIND_WINCHESTER), ND_WD_MAX_UNITS, "winchester units = ND_WD_MAX_UNITS");

    printf("2. defaults\n");
    ndm_config_defaults(&c);
    CHECK_EQ(c.dev_count, 7u, "terminals 1-4, printer, floppy, smd");
    CHECK(!c.mem_on, "memory off");
    roundtrip(&c, "defaults round trip");

    printf("3. text\n");
    {
        const char *t =
            "# my LOKI\r\n"
            "device terminal 1\n"
            "device terminal 2   # second line\n"
            "device floppy 0\n"
            "device floppy 1\n"
            "device smd 0\n"
            "memory 010000000 04000000\n"
            "image floppy 0 0 /floppy/SINTRAN.IMG\n"
            "image floppy 1 3 /floppy/CPM.IMG\n"
            "image smd 0 2 /smd/SMD2.IMG\n";
        g_errs = 0u;
        CHECK_EQ(ndm_config_parse(&c, t, strlen(t), on_err, NULL), 0u, "example parses clean");
        CHECK_EQ(c.dev_count, 5u, "5 devices");
        CHECK(c.mem_on && c.mem_start == 010000000u && c.mem_size == 04000000u, "memory start/size octal");
        CHECK_STR_EQ(ndm_config_image(&c, NDM_KIND_FLOPPY, 1u, 3u), "/floppy/CPM.IMG", "second floppy unit 3");
        CHECK(ndm_config_image(&c, NDM_KIND_FLOPPY, 0u, 3u) == NULL, "first floppy unit 3 empty");
        roundtrip(&c, "example round trip");
    }

    printf("4. bad lines\n");
    {
        const char *t =
            "device terminal 1\n"
            "device banana 0\n"           /* 2 */
            "device floppy 2\n"           /* 3: floppy has 0-1 */
            "memory 1 2\n"                /* 4: not 16K steps */
            "image smd 0 0 /smd/A.IMG\n"  /* 5: no smd controller */
            "frobnicate\n"                /* 6 */
            "device floppy 0\n";
        g_errs = 0u;
        CHECK_EQ(ndm_config_parse(&c, t, strlen(t), on_err, NULL), 5u, "5 bad lines");
        CHECK(g_err_line[0] == 2u && g_err_line[1] == 3u && g_err_line[2] == 4u &&
              g_err_line[3] == 5u && g_err_line[4] == 6u, "reported at the right line numbers");
        CHECK_EQ(c.dev_count, 2u, "good lines kept");
    }

    printf("5. several controllers\n");
    memset(&c, 0, sizeof(c));
    CHECK(ndm_config_add_device(&c, NDM_KIND_SMD, 0u) == NULL, "smd 0");
    CHECK(ndm_config_add_device(&c, NDM_KIND_SMD, 3u) == NULL, "smd 3 beside it");
    CHECK(ndm_config_add_device(&c, NDM_KIND_SMD, 3u) != NULL, "smd 3 twice refused");
    CHECK(ndm_config_add_device(&c, NDM_KIND_TERMINAL, 0u) == NULL, "terminal 0");
    CHECK(ndm_config_add_device(&c, NDM_KIND_TERMINAL, 1u) != NULL, "terminal 1 = same address as 0, refused");
    CHECK(ndm_config_add_device(&c, NDM_KIND_TERMINAL, 52u) != NULL, "terminal 52 out of range");

    printf("6. images\n");
    CHECK(ndm_config_set_image(&c, NDM_KIND_SMD, 3u, 1u, "/smd/B.IMG") == NULL, "smd 3 unit 1");
    CHECK(ndm_config_set_image(&c, NDM_KIND_SMD, 3u, 4u, "/smd/B.IMG") != NULL, "unit 4 refused");
    CHECK(ndm_config_set_image(&c, NDM_KIND_SMD, 1u, 0u, "/smd/B.IMG") != NULL, "no smd 1");
    CHECK(ndm_config_set_image(&c, NDM_KIND_TERMINAL, 0u, 0u, "/x") != NULL, "terminal has no discs");
    CHECK(ndm_config_set_image(&c, NDM_KIND_SMD, 3u, 1u, "/smd/C D.IMG") != NULL, "space refused");
    CHECK(ndm_config_set_image(&c, NDM_KIND_SMD, 3u, 1u, "/smd/C.IMG") == NULL, "replace");
    CHECK_STR_EQ(ndm_config_image(&c, NDM_KIND_SMD, 3u, 1u), "/smd/C.IMG", "replaced");
    CHECK_EQ(c.img_count, 1u, "still one entry");
    CHECK(ndm_config_set_image(&c, NDM_KIND_SMD, 3u, 1u, "") == NULL, "clear");
    CHECK_EQ(c.img_count, 0u, "cleared");
    (void)ndm_config_set_image(&c, NDM_KIND_SMD, 3u, 0u, "/smd/A.IMG");
    (void)ndm_config_set_image(&c, NDM_KIND_SMD, 0u, 0u, "/smd/Z.IMG");
    CHECK(ndm_config_remove_device(&c, NDM_KIND_SMD, 3u), "remove smd 3");
    CHECK_EQ(c.img_count, 1u, "its image went with it, smd 0's stayed");

    printf("7. memory\n");
    CHECK(ndm_config_set_memory(&c, true, 0u, 040000u) == NULL, "16K at 0");
    CHECK(ndm_config_set_memory(&c, true, 020000u, 040000u) != NULL, "start not a 16K step");
    CHECK(ndm_config_set_memory(&c, true, 0u, 0u) != NULL, "size 0");
    CHECK(ndm_config_set_memory(&c, true, 077740000u, 040000u) == NULL, "last 16K below 16M words");
    CHECK(ndm_config_set_memory(&c, true, 077740000u, 0100000u) != NULL, "past 16M words");
    CHECK(ndm_config_set_memory(&c, false, 0u, 0u) == NULL && !c.mem_on, "off");

    printf("8. old /ndm.cfg lines\n");
    {
        const char *t = "floppy.1 = /floppy/OLD.IMG\nwd.0=/wd/wd0.img\n";
        CHECK_EQ(ndm_config_parse(&c, t, strlen(t), on_err, NULL), 0u, "old lines parse");
        CHECK_STR_EQ(ndm_config_image(&c, NDM_KIND_FLOPPY, 0u, 1u), "/floppy/OLD.IMG", "floppy 0 unit 1");
        CHECK_STR_EQ(ndm_config_image(&c, NDM_KIND_WINCHESTER, 0u, 0u), "/wd/wd0.img", "wd = winchester 0");
    }

    printf("9. restart needed?\n");
    ndm_config_defaults(&c);
    ndm_config_defaults(&d);
    CHECK(!ndm_config_needs_restart(&c, &d), "same");
    (void)ndm_config_set_image(&d, NDM_KIND_FLOPPY, 0u, 0u, "/floppy/X.IMG");
    CHECK(!ndm_config_needs_restart(&c, &d), "an image change does not");
    CHECK(!ndm_config_equal(&c, &d), "but it is a change");
    (void)ndm_config_set_memory(&d, true, 010000000u, 04000000u);
    CHECK(ndm_config_needs_restart(&c, &d), "memory does");
    ndm_config_defaults(&d);
    (void)ndm_config_remove_device(&d, NDM_KIND_TERMINAL, 4u);
    (void)ndm_config_add_device(&d, NDM_KIND_TERMINAL, 5u);
    CHECK(ndm_config_needs_restart(&c, &d), "a moved thumbwheel does");

    printf("10. flash record\n");
    {
        static uint8_t rec[4096];
        static char txt[NDM_CFG_TEXT_MAX];
        const char *tp; size_t tl, n, r;

        n = ndm_config_write(&d, txt, sizeof(txt));
        r = ndm_config_record_build(rec, sizeof(rec), txt, n);
        CHECK(r == NDM_CFG_REC_HDR + n, "record built");
        CHECK(ndm_config_record_check(rec, sizeof(rec), &tp, &tl), "record good");
        CHECK(tl == n && memcmp(tp, txt, n) == 0, "text back");
        rec[NDM_CFG_REC_HDR + 5u] ^= 0x10u;
        CHECK(!ndm_config_record_check(rec, sizeof(rec), &tp, &tl), "one flipped bit refused");
        memset(rec, 0xFF, sizeof(rec));
        CHECK(!ndm_config_record_check(rec, sizeof(rec), &tp, &tl), "erased flash = no record");
        (void)ndm_config_record_build(rec, sizeof(rec), txt, n);
        rec[4] = 2u;
        CHECK(!ndm_config_record_check(rec, sizeof(rec), &tp, &tl), "other version refused");

        /* Built in place: the text written straight behind the header. */
        memset(rec, 0xFF, sizeof(rec));
        n = ndm_config_write(&d, (char *)&rec[NDM_CFG_REC_HDR], sizeof(rec) - NDM_CFG_REC_HDR);
        r = ndm_config_record_build(rec, sizeof(rec), (const char *)&rec[NDM_CFG_REC_HDR], n);
        CHECK(r == NDM_CFG_REC_HDR + n, "in-place record built");
        CHECK(ndm_config_record_check(rec, sizeof(rec), &tp, &tl), "in-place record good");
        CHECK(tl == n && memcmp(tp, txt, n) == 0, "in-place text same as before");
    }

    TD_DONE();
}
