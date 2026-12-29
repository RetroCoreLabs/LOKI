/**************************************************************************
** HOST TEST - nd_devices.c registry + dispatch (the integration layer)   **
**                                                                       **
** THIS is the gap the analysis flagged: the device cores are unit-tested  **
** in isolation, but nothing proved the REGISTRY wires their addresses /   **
** idents / interrupt levels correctly, nor that nd_devices_dispatch()     **
** routes a decoded bus_cycle to the right core and tags the response.     **
** That logic previously ran only on the Pico, validated by hand at the    **
** console.                                                               **
**                                                                       **
** Here the REAL nd_devices.c runs on the host (FAT/DEBUG off, watchpoint  **
** + core1-bridge stubbed - see host_stubs.c), driving the REAL            **
** NDDeviceCore line printer + terminal cores through the same transaction **
** seam (bus_cycle/bus_response) the virtual harness uses. No pins, fully  **
** deterministic.                                                         **
**                                                                       **
** Device map (nd_lineprinter.c / nd_terminal.c, thumbwheel 0/1):          **
**   line printer  base 0430 (0430-0433), ident 03, level 10               **
**   terminal ch0  base 0300 (tw 1),      ident 01, level 10/12            **
** Class tags with DEBUG off (nd_devices.c fallbacks): LP = 5, TERM = 4.   **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "td_test.h"
#include "nd_bus_transport.h"
#include "nd_devices.h"
#include "ndm_config.h"
#if NDM_ENABLE_FAT
#include "nd_ndmem.h"
#include "ndm_scsi_host.h"
#include "fixture_floppy_head.h"
#endif

void host_config_set(const ndm_config *c);   /* host_stubs.c */

#define LP_DEVCLASS    5u   /* mirrors nd_devices.c's DEBUG-off fallback */
#define TERM_DEVCLASS  4u
#define LP_LEVEL       10u
#define LP_IDENT       003u

/* Build a decoded cycle inline - what the transport's sample() would hand us. */
static bus_cycle make_iox(bus_op op, uint32_t addr, uint16_t wdata)
{
    bus_cycle c;
    memset(&c, 0, sizeof c);
    c.op      = op;
    c.address = addr;
    c.wdata   = wdata;
    return c;
}

/* An IOX read must route to the claiming core and tag the response class. */
static void test_read_routing(void)
{
    bus_cycle    c;
    bus_response r;

    c = make_iox(BUS_IOX_READ, 0430, 0);     /* line printer status region */
    nd_devices_dispatch(&c, &r);
    CHECK(r.drove_data, "line printer claims its base 0430");
    CHECK_EQ(r.dev_type, LP_DEVCLASS, "response tagged as line printer");

    c = make_iox(BUS_IOX_READ, 0300, 0);     /* terminal channel 0 */
    nd_devices_dispatch(&c, &r);
    CHECK(r.drove_data, "terminal claims its base 0300");
    CHECK_EQ(r.dev_type, TERM_DEVCLASS, "response tagged as terminal");
}

/* An address no device owns must produce no data (daisy chain passes on). */
static void test_unclaimed_address(void)
{
    bus_cycle    c = make_iox(BUS_IOX_READ, 0100, 0);   /* nobody's register */
    bus_response r;

    nd_devices_dispatch(&c, &r);
    CHECK(!r.drove_data, "unclaimed address drives no data");
    CHECK_EQ(r.ident_code, 0, "unclaimed read leaves ident 0");
}

/* Full interrupt flow through the registry: enabling the printer's ready
 * interrupt (it is ready after init) must raise level 10 in the aggregate,
 * and an IDENT on level 10 must be answered by the printer's ident code. */
static void test_interrupt_and_ident(void)
{
    bus_cycle    c;
    bus_response r;

    /* No interrupt is pending straight after init. */
    CHECK_EQ(nd_devices_int_bits() & (1u << LP_LEVEL), 0, "no L10 pending at init");

    /* Write the control register (base+3 = 0433) with the ready-interrupt
     * enable bit (CT_INT_ENABLE = bit 0). */
    c = make_iox(BUS_IOX_WRITE, 0433, (uint16_t)(1u << 0));
    nd_devices_dispatch(&c, &r);
    CHECK_EQ(r.dev_type, LP_DEVCLASS, "control write routed to the printer");

    nd_devices_tick();   /* advance devices, as the real bus loop does */

    CHECK((nd_devices_int_bits() & (1u << LP_LEVEL)) != 0,
          "printer raises level 10 once its ready interrupt is enabled");

    /* IDENT on level 10 - the printer has a pending interrupt, so it answers. */
    memset(&c, 0, sizeof c);
    c.op    = BUS_IDENT;
    c.level = LP_LEVEL;
    nd_devices_dispatch(&c, &r);
    CHECK_EQ(r.ident_code, LP_IDENT, "printer answers IDENT 10 with ident 03");
    CHECK_EQ(r.dev_type, LP_DEVCLASS, "IDENT answer tagged as line printer");

    /* IDENT on a level nobody has pending - no answer, chain passes on. */
    memset(&c, 0, sizeof c);
    c.op    = BUS_IDENT;
    c.level = 13u;
    nd_devices_dispatch(&c, &r);
    CHECK_EQ(r.ident_code, 0, "IDENT on an idle level is unanswered");
}

/* The bus loop does the round in pieces, with a look at the bus between them:
 * the printer's interrupt comes up inside one round, and the round ends. */
static void test_round_in_pieces(void)
{
    bus_cycle    c;
    bus_response r;
    int          n = 1, raised_at = 0;

    c = make_iox(BUS_IOX_WRITE, 0433, (uint16_t)(1u << 0));
    nd_devices_dispatch(&c, &r);
    while (!nd_devices_tick_step() && n < 100)
    {
        if (raised_at == 0 && (nd_devices_int_bits() & (1u << LP_LEVEL)) != 0)
            raised_at = n;
        n++;
    }
    CHECK(n > 5 && n < 100, "a round is a limited number of pieces");
    CHECK(raised_at > 0 && raised_at < n, "the printer interrupts before the round is over");
    n = 1;
    while (!nd_devices_tick_step() && n < 100)
        n++;
    CHECK(n > 5 && n < 100, "the next round is complete again");
}

/* The factory configuration puts terminals on thumbwheels 1-4: each answers
 * its own base, on its own line, in configuration order. */
static void test_factory_terminals(void)
{
    static const uint32_t base[4] = { 0300, 0310, 0320, 0330 };
    bus_cycle    c;
    bus_response r;
    int i;

    for (i = 0; i < 4; i++)
    {
        c = make_iox(BUS_IOX_READ, base[i], 0);
        nd_devices_dispatch(&c, &r);
        CHECK(r.drove_data, "factory terminal answers its base");
        CHECK_EQ(r.dev_type, TERM_DEVCLASS, "tagged as terminal");
        CHECK_EQ(nd_devices_term_tw((uint8_t)i), i + 1, "line i carries thumbwheel i+1");
        CHECK_EQ(nd_devices_term_iox((uint8_t)i), base[i], "line reports the core's base");
    }
    CHECK_EQ(nd_devices_term_tw(4u), -1, "line 5 unused");
}

/* Another configuration builds another device set: terminals on thumbwheels
 * 5 and 2 only (in that order), no line printer. */
static void test_other_configuration(void)
{
    ndm_config   cfg;
    bus_cycle    c;
    bus_response r;

    ndm_config_defaults(&cfg);
    CHECK(ndm_config_remove_device(&cfg, NDM_KIND_LINEPRINTER, 0u), "lp removed");
    CHECK(ndm_config_remove_device(&cfg, NDM_KIND_TERMINAL, 1u), "tw1 removed");
    CHECK(ndm_config_remove_device(&cfg, NDM_KIND_TERMINAL, 3u), "tw3 removed");
    CHECK(ndm_config_remove_device(&cfg, NDM_KIND_TERMINAL, 4u), "tw4 removed");
    CHECK(ndm_config_remove_device(&cfg, NDM_KIND_TERMINAL, 2u), "tw2 removed");
    CHECK(ndm_config_add_device(&cfg, NDM_KIND_TERMINAL, 5u) == NULL, "tw5 added");
    CHECK(ndm_config_add_device(&cfg, NDM_KIND_TERMINAL, 2u) == NULL, "tw2 added");
    host_config_set(&cfg);
    nd_devices_init();

    c = make_iox(BUS_IOX_READ, 0430, 0);
    nd_devices_dispatch(&c, &r);
    CHECK(!r.drove_data, "no line printer: 0430 unanswered");
    c = make_iox(BUS_IOX_READ, 0300, 0);
    nd_devices_dispatch(&c, &r);
    CHECK(!r.drove_data, "no terminal on tw 1: 0300 unanswered");
    c = make_iox(BUS_IOX_READ, 0340, 0);        /* nd_terminal.c: tw 5 = 0340 */
    nd_devices_dispatch(&c, &r);
    CHECK(r.drove_data, "terminal on tw 5 answers 0340");
    c = make_iox(BUS_IOX_READ, 0310, 0);
    nd_devices_dispatch(&c, &r);
    CHECK(r.drove_data, "terminal on tw 2 answers 0310");
    CHECK_EQ(nd_devices_term_tw(0u), 5, "line 1 = first configured (tw 5)");
    CHECK_EQ(nd_devices_term_tw(1u), 2, "line 2 = tw 2");
    CHECK_EQ(nd_devices_term_tw(2u), -1, "line 3 unused");
    CHECK_EQ(nd_devices_term_iox(0u), 0340u, "line 1 at 0340");
}

/* Any of the eight IOX addresses of a controller answered with data? */
static bool block_answers(uint16_t base)
{
    unsigned k;
    for (k = 0u; k < 8u; k++)
    {
        bus_cycle    c = make_iox(BUS_IOX_READ, (uint16_t)(base + k), 0);
        bus_response r;
        nd_devices_dispatch(&c, &r);
        if (r.drove_data)
            return true;
    }
    return false;
}

#if NDM_ENABLE_FAT
/* Room for one SMD controller (nd_devices.c NDM_SMD_MAX): a second one in the
 * configuration is reported before the build and left out of it. The storage
 * stub has a slot for SMD at every thumbwheel, so "left out" here is the room
 * limit, not a missing slot. */
static void test_smd_room(void)
{
    ndm_config  cfg;
    const char *why;

    printf("SMD room (SD card build)\n");
    ndm_config_defaults(&cfg);
    why = nd_devices_can_build(&cfg);
    CHECK(why == NULL, "the factory set fits");
    CHECK(ndm_config_add_device(&cfg, NDM_KIND_HDLC, 1u) == NULL &&
          ndm_config_add_device(&cfg, NDM_KIND_HDLC, 2u) == NULL, "two HDLC added");
    CHECK(nd_devices_can_build(&cfg) == NULL, "two HDLC fit");
    CHECK(ndm_config_add_device(&cfg, NDM_KIND_HDLC, 5u) == NULL, "a third");
    why = nd_devices_can_build(&cfg);
    CHECK(why != NULL && strstr(why, "HDLC") != NULL, "a third HDLC is reported");
    CHECK(ndm_config_add_device(&cfg, NDM_KIND_SMD, 1u) == NULL, "smd tw 1 added");
    why = nd_devices_can_build(&cfg);
    CHECK(why != NULL && strstr(why, "SMD") != NULL, "a second SMD is reported");
    host_config_set(&cfg);
    nd_devices_init();
    CHECK(block_answers(01540), "the first SMD (tw 0, 01540) is built");
    CHECK(!block_answers(01550), "the second (tw 1, 01550) is left out");
    CHECK(block_answers(01640) && block_answers(01660), "both HDLC are built");
    CHECK(!block_answers(01740), "the third is left out");
}

/* The Winchester: room for one, and a block through it with the seek before. */
extern bool host_storage_all_units;

static uint16_t wd_io(bool write, uint32_t reg, uint16_t v)
{
    bus_cycle    c = make_iox(write ? BUS_IOX_WRITE : BUS_IOX_READ, 0500u + reg, v);
    bus_response r;

    nd_devices_dispatch(&c, &r);
    return r.rdata;
}

static uint16_t wd_go(uint16_t control, uint16_t block, uint16_t count)
{
    unsigned n;

    (void)wd_io(false, 4u, 0u);
    (void)wd_io(true, 1u, 0u);
    (void)wd_io(true, 1u, 02000u);
    (void)wd_io(true, 3u, block);
    (void)wd_io(true, 7u, count);
    (void)wd_io(true, 5u, control);
    CHECK((wd_io(false, 4u, 0u) & 0014u) == 0004u, "winchester: active right after the GO");
    CHECK(nd_devices_work_left(), "winchester: the disc side has work");
    for (n = 0u; n < 1000000u && (wd_io(false, 4u, 0u) & 0004u) != 0u; n++)
        nd_devices_tick();
    return wd_io(false, 4u, 0u);
}

static void test_winchester(void)
{
    ndm_config  cfg;
    const char *why;

    printf("winchester (SD card build)\n");
    ndm_config_defaults(&cfg);
    CHECK(ndm_config_add_device(&cfg, NDM_KIND_WINCHESTER, 0u) == NULL, "added");
    CHECK(nd_devices_can_build(&cfg) == NULL, "it fits beside the SMD");
    CHECK(ndm_config_add_device(&cfg, NDM_KIND_WINCHESTER, 1u) == NULL, "a second");
    why = nd_devices_can_build(&cfg);
    CHECK(why != NULL && strstr(why, "winchester") != NULL, "is reported");
    host_config_set(&cfg);
    host_storage_all_units = true;
    nd_devices_init();
    CHECK(block_answers(0500) && !block_answers(0510), "the first is built, the second left out");

    CHECK_EQ(wd_io(false, 4u, 0u), 070000u, "winchester: on cylinder 0");
    CHECK_EQ(wd_go(0060004u, 0u, 3u), 0060010u, "M4: three cylinders out, off cylinder 0");
    CHECK_EQ(wd_go(0000004u, 0u, 512u), 0060430u, "M0 on cylinder 0: address mismatch");
    CHECK_EQ(wd_go(0034004u, 0u, 0u), 0070010u, "M7: home");
    nd_ndmem_write(02000u, 0u);
    CHECK_EQ(wd_go(0000005u, 0u, 1024u), 0070011u, "M0: read two sectors");
    CHECK(nd_ndmem_read(02000u) == (uint16_t)((FLOPPY_IMG_HEAD[0] << 8) | FLOPPY_IMG_HEAD[1]) &&
          nd_ndmem_read(03777u) == (uint16_t)((FLOPPY_IMG_HEAD[2046] << 8) | FLOPPY_IMG_HEAD[2047]),
          "the disc's words");
    CHECK((nd_devices_int_bits() & (1u << 11)) != 0u, "interrupt on level 11");
    host_storage_all_units = false;
}

/* The SCSI controller behind the registry: drives where the configuration names
 * an image, and a whole command through them. */

static uint16_t scsi_rd(uint32_t a)
{
    bus_cycle    c = make_iox(BUS_IOX_READ, a, 0);
    bus_response r;

    nd_devices_dispatch(&c, &r);
    return r.rdata;
}

static void scsi_wr(uint32_t a, uint16_t v)
{
    bus_cycle    c = make_iox(BUS_IOX_WRITE, a, v);
    bus_response r;

    nd_devices_dispatch(&c, &r);
}

static unsigned g_waits;

static bool scsi_wait(void)
{
    nd_devices_tick();
    return ++g_waits < 10000000u;
}

static void test_scsi(void)
{
    static const ndm_scsi_host h = { 0144300u, 0100u, scsi_rd, scsi_wr, nd_ndmem_write, scsi_wait };
    static const uint8_t sense[6] = { 3, 0, 0, 0, 4, 0 }, inquiry[6] = { 0x12, 0, 0, 0, 36, 0 };
    static const uint8_t ready[6] = { 0 }, read2[6] = { 8, 0, 0, 0, 2, 0 };
    ndm_config  cfg;
    const char *why;
    uint32_t    left;
    unsigned    i;

    printf("SCSI controller and discs\n");
    ndm_config_defaults(&cfg);
    CHECK(ndm_config_add_device(&cfg, NDM_KIND_SCSI, 0u) == NULL, "added");
    CHECK(ndm_config_set_image(&cfg, NDM_KIND_SCSI, 0u, 0u, "/scsi/A.IMG") == NULL &&
          ndm_config_set_image(&cfg, NDM_KIND_SCSI, 0u, 3u, "/scsi/B.IMG") == NULL &&
          ndm_config_set_image(&cfg, NDM_KIND_SCSI, 0u, 5u, "/scsi/T.Tap") == NULL, "three images");
    CHECK(nd_devices_can_build(&cfg) == NULL, "it fits");
    host_config_set(&cfg);
    host_storage_all_units = true;
    nd_devices_init();
    CHECK(nd_devices_scsi_drive(0u, 0u) == ND_SCSI_DRIVE_DISC &&
          nd_devices_scsi_drive(0u, 3u) == ND_SCSI_DRIVE_DISC &&
          nd_devices_scsi_drive(0u, 5u) == ND_SCSI_DRIVE_TAPE &&
          nd_devices_scsi_drive(0u, 1u) == ND_SCSI_DRIVE_NONE, "discs at ID 0 and 3, a tape at 5");

    CHECK_EQ(ndm_scsi_command(&h, 1u, ready, 6u, 0u, 0u, &left), -1, "nobody at ID 1");
    CHECK_EQ(ndm_scsi_command(&h, 3u, inquiry, 6u, 02000u, 36u, &left), 0, "INQUIRY at ID 3");
    CHECK_EQ(left, 0u, "36 bytes");
    CHECK_EQ(nd_ndmem_read(02004u), ('N' << 8) | 'D', "from the disc");
    CHECK_EQ(ndm_scsi_command(&h, 3u, sense, 6u, 02000u, 4u, &left), 0, "REQUEST SENSE");
    CHECK_EQ(ndm_scsi_command(&h, 5u, inquiry, 6u, 02000u, 36u, &left), 0, "INQUIRY at ID 5");
    CHECK_EQ(nd_ndmem_read(02000u), 0x0180u, "a tape");
    CHECK_EQ(nd_ndmem_read(02004u), ('T' << 8) | 'A', "from Tandberg");
    CHECK_EQ(ndm_scsi_command(&h, 5u, ready, 6u, 0u, 0u, &left), 2, "no tape in it");
    /* The storage stub has an image for ID 0 only. */
    CHECK_EQ(ndm_scsi_command(&h, 3u, ready, 6u, 0u, 0u, &left), 2, "no image at ID 3: not ready");
    (void)ndm_scsi_command(&h, 0u, sense, 6u, 02000u, 4u, &left);
    CHECK_EQ(ndm_scsi_command(&h, 0u, ready, 6u, 0u, 0u, &left), 0, "ID 0 is ready");
    CHECK_EQ(ndm_scsi_command(&h, 0u, read2, 6u, 02000u, 2048u, &left), 0, "read two blocks");
    CHECK_EQ(left, 0u, "all of them");
    for (i = 0u; i < 1024u && nd_ndmem_read(02000u + i) ==
                              ((FLOPPY_IMG_HEAD[2u * i] << 8) | FLOPPY_IMG_HEAD[2u * i + 1u]); i++)
        ;
    CHECK_EQ(i, 1024u, "word for word");

    /* A tape's image in the disc drive: it is empty, and the disc comes back. */
    nd_devices_scsi_image(0u, 0u, "/scsi/T.TAP");
    CHECK_EQ(ndm_scsi_command(&h, 0u, ready, 6u, 0u, 0u, &left), 2, "a tape is no disc");
    nd_devices_scsi_image(0u, 0u, "/scsi/A.IMG");
    CHECK_EQ(ndm_scsi_command(&h, 0u, ready, 6u, 0u, 0u, &left), 0, "the disc is back");

    /* The interrupt goes through the registry too. */
    scsi_wr(0144305u, 1u);
    CHECK((nd_devices_int_bits() & (1u << 11)) != 0u, "level 11");
    {
        bus_cycle    c = make_iox(BUS_IDENT, 0u, 0u);
        bus_response r;

        c.level = 11u;
        nd_devices_dispatch(&c, &r);
        CHECK_EQ(r.ident_code, 0140440u, "ident code");
    }
    CHECK((nd_devices_int_bits() & (1u << 11)) == 0u, "and gone");

    for (i = 1u; i < 7u; i++)
        (void)ndm_config_set_image(&cfg, NDM_KIND_SCSI, 0u, (uint8_t)i, "/scsi/C.IMG");
    why = nd_devices_can_build(&cfg);
    CHECK(why != NULL && strstr(why, "on SCSI") != NULL, "too many drives are told");
    CHECK(ndm_config_add_device(&cfg, NDM_KIND_SCSI, 1u) == NULL, "a second controller");
    why = nd_devices_can_build(&cfg);
    CHECK(why != NULL && strstr(why, "SCSI") != NULL, "is told");
}
#else
/* Without SD card support there are no disc controllers at all, and the
 * factory set (floppy 0, SMD 0) is reported as not fitting. */
static void test_smd_room(void)
{
    ndm_config  cfg;
    const char *why;

    printf("no disc controllers (build without SD card)\n");
    ndm_config_defaults(&cfg);
    why = nd_devices_can_build(&cfg);
    CHECK(why != NULL && strstr(why, "no disc controllers") != NULL, "reported");
    host_config_set(&cfg);
    nd_devices_init();
    CHECK(!block_answers(01540), "no SMD built");
    CHECK(!block_answers(01560), "no floppy built");
}
#endif

int main(void)
{
    nd_devices_init();     /* construct + register the factory set */

    test_read_routing();
    test_unclaimed_address();
    test_interrupt_and_ident();
    test_round_in_pieces();
    test_factory_terminals();
    test_other_configuration();     /* these two rebuild the device set: last */
    test_smd_room();
#if NDM_ENABLE_FAT
    test_winchester();
#endif
#if NDM_ENABLE_FAT
    test_scsi();
#endif

    TD_DONE();
}
