/**************************************************************************
** HOST TEST - sd_proto.c: the SD-over-SPI init FSM + block addressing    **
**                                                                       **
** Drives the REAL sd_proto.c (the portable protocol core lifted out of   **
** sd_spi.c) against a SCRIPTED FAKE CARD that answers the SPI byte stream **
** the way a real SD/MMC card would. This proves the init state machine    **
** end to end on the host - card-type detection (SDHC / SDv2 / SDv1 / MMC),**
** the CMD8 -> ACMD41 -> CMD58 -> CMD16 sequence, the CSD capacity read,   **
** and the block-vs-byte LBA addressing - with no Pico and no real card.   **
**                                                                       **
** The fake parses command frames (0b01cccccc + 4-byte arg + CRC) off the  **
** MOSI stream and queues the matching response bytes for the following    **
** MISO reads, exactly the half-duplex SPI-mode SD contract.               **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "td_test.h"
#include "sd_proto.h"

/* --- scripted fake card ------------------------------------------------- */

typedef enum { PROF_SDHC, PROF_SD2, PROF_SD1, PROF_MMC } card_profile;

/* A v2 CSD (structure=01) with C_SIZE = 0x1DFF -> (7680)*1024 = 7,864,320
 * sectors, the same vector the sd_csd unit test decodes by hand. The fake
 * returns it for every profile, so a good init also proves the CSD read path. */
static const uint8_t FAKE_CSD[16] = {
    0x40, 0,0,0,0, 0,0, 0x00, 0x1D, 0xFF, 0,0,0,0,0,0
};
#define FAKE_SECTORS  7864320u

static card_profile g_prof;
static bool         g_card_present;   /* false -> CMD0 never returns idle      */
static bool         g_bad_voltage;    /* true  -> CMD8 echoes the wrong pattern */
static uint8_t      g_ring[4096];   /* big enough to stream several data blocks */
static uint32_t     g_rhead, g_rtail;
static int          g_arg_left;   /* bytes remaining in the current cmd frame */
static uint8_t      g_cmd;        /* current command index                    */
static uint32_t     g_cmd_arg;    /* arg assembled for the current frame       */
static uint8_t      g_last_cmd;   /* last COMPLETED command index              */
static uint32_t     g_last_arg;   /* its arg (for LBA-addressing checks)       */
static uint8_t      g_block[512]; /* data the fake returns for a block read     */
static uint32_t     g_ticks;      /* monotonically increasing ms counter        */

/* What the card does with checksums and with blocks written to it. */
static bool         g_knows_crc;  /* it has CMD59                               */
static bool         g_ignores_crc;/* it says yes to CMD59 and does nothing      */
static bool         g_crc_on;     /* told to check                              */
static uint8_t      g_frame[6];   /* the command as it arrived                  */
static uint8_t      g_store[64][512];                /* its sectors 0..63        */
static uint8_t      g_wbuf[512];  /* the block coming in                        */
static uint16_t     g_wcrc;
static int          g_wcrc_left;  /* CRC bytes of it still to come              */
static bool         g_multi;      /* in CMD25: until the stop token or CMD12    */
static bool         g_refused;    /* refused a block: deaf until CMD12          */
static uint32_t     g_waddr;
static int          g_stops, g_blocks_in;            /* CMD12 / blocks seen      */
static int          g_hurt_data;  /* damage a bit in so many blocks to the card */
static int          g_hurt_cmd17; /* ... and in so many CMD17/24                */
static bool         g_write_error;/* the card cannot store it: not our wire     */
static bool         g_wrong_frame;/* a command arrived with a wrong CRC, checked
                                   * here whether or not the card would          */

static uint8_t card_crc7(const uint8_t *p, int n)     /* bit by bit from the top */
{
    unsigned reg = 0u;
    int      i, k;

    for (i = 0; i < n; i++)
        for (k = 7; k >= 0; k--)
        {
            const unsigned in = ((unsigned)p[i] >> k) & 1u, top = (reg >> 6) & 1u;

            reg = (reg << 1) & 0x7Fu;
            if (in != top)
                reg ^= 0x09u;
        }
    return (uint8_t)((reg << 1) | 1u);
}

static void rpush(uint8_t b) { g_ring[g_rtail & 4095u] = b; g_rtail++; }
static uint8_t rpop(void)
{
    if (g_rhead == g_rtail) return 0xFFu;      /* empty -> card idle/ready */
    return g_ring[g_rhead++ & 4095u];
}

/* A command frame just completed: queue the card's response bytes. */
/* The card's CRC-16, bit by bit: not the table the code under test uses. */
static bool g_flip_bit;     /* damage one data bit on the way to the host */
static int  g_flip_times;   /* ... in so many blocks only                  */
static void rpush_block(const uint8_t *p, int n)
{
    uint16_t crc = 0;
    int i, k;
    const bool hurt = g_flip_bit || g_flip_times > 0;

    if (g_flip_times > 0)
        g_flip_times--;
    for (i = 0; i < n; i++)
    {
        crc ^= (uint16_t)(p[i] << 8);
        for (k = 0; k < 8; k++)
            crc = (uint16_t)((crc & 0x8000u) ? ((unsigned)crc << 1) ^ 0x1021u : (unsigned)crc << 1);
        rpush((uint8_t)(p[i] ^ ((hurt && i == n / 2) ? 0x08u : 0u)));
    }
    rpush((uint8_t)(crc >> 8));
    rpush((uint8_t)crc);
}

static void complete_command(uint8_t cmd, uint32_t arg)
{
    const bool good = card_crc7(g_frame, 5) == g_frame[5];

    if (g_refused && cmd != 12u)
        return;                                 /* it waits for CMD12 */
    if (!good)
    {
        g_wrong_frame = true;
        if (g_crc_on && !g_ignores_crc)
        {
            rpush(0x08);                        /* CRC error, not carried out */
            return;
        }
    }
    g_last_cmd = cmd;
    g_last_arg = arg;

    switch (cmd)
    {
    case 59:
        g_crc_on = g_knows_crc && (arg & 1u) != 0u;
        rpush(g_knows_crc ? 0x00u : 0x04u);
        break;
    case 12:
        g_stops++;
        g_multi = g_refused = false;
        g_rhead = g_rtail;                      /* stops what it was sending */
        rpush(0xFFu); rpush(0x00);              /* a stuff byte, then R1 */
        break;
    case 24: case 25:
        g_waddr = (g_prof == PROF_SDHC) ? arg : arg / 512u;
        g_multi = cmd == 25u;
        rpush(0x00);
        break;
    case 0:  rpush(g_card_present ? 0x01u : 0xFFu); break;  /* CMD0 -> idle / no card */
    case 8:  /* CMD8: v2 echoes 0x1AA; v1/MMC reject as illegal command */
        if (g_prof == PROF_SDHC || g_prof == PROF_SD2)
        {
            /* R1_IDLE then the 4-byte echo; a bad-voltage card echoes zeros so
             * the ocr[2]==0x01 && ocr[3]==0xAA check fails. */
            rpush(0x01);
            rpush(0x00); rpush(0x00);
            rpush(g_bad_voltage ? 0x00u : 0x01u);
            rpush(g_bad_voltage ? 0x00u : 0xAAu);
        }
        else
        {
            rpush(0x05);                               /* idle + illegal command */
        }
        break;
    case 55: rpush(0x01); break;                       /* APP_CMD accepted        */
    case 41: /* ACMD41: MMC rejects (>1) so init falls back to CMD1 */
        rpush(g_prof == PROF_MMC ? 0x05u : 0x00u);
        break;
    case 1:  rpush(0x00); break;                       /* CMD1 (MMC) ready        */
    case 58: /* CMD58 OCR: OCR[0] bit6 (CCS) set only for SDHC */
        rpush(0x00);
        rpush(g_prof == PROF_SDHC ? 0x40u : 0x00u);
        rpush(0x00); rpush(0x00); rpush(0x00);
        break;
    case 16: rpush(0x00); break;                       /* SET_BLOCKLEN ok         */
    case 9:  /* SEND_CSD: R1, token, 16 CSD bytes, 2 CRC */
        rpush(0x00); rpush(0xFE);
        rpush_block(FAKE_CSD, 16);
        break;
    case 17: /* READ_SINGLE_BLOCK: R1, token, 512 data, 2 CRC */
        rpush(0x00); rpush(0xFE);
        rpush_block(g_block, 512);
        break;
    case 18: /* READ_MULTIPLE_BLOCK: R1, then stream 2 blocks (this test reads 2),
              * each token + 512 data + 2 CRC. The card streams until CMD12. */
        rpush(0x00);
        {
            int b;
            for (b = 0; b < 2; b++)
            {
                rpush(0xFE);
                rpush_block(g_block, 512);
            }
        }
        break;
    default: rpush(0x00); break;                       /* generic OK              */
    }
}

/* A whole block and its CRC are there: take it or not. */
static void block_arrived(void)
{
    uint16_t crc = 0;
    int      i, k;

    for (i = 0; i < 512; i++)
        for (crc ^= (uint16_t)(g_wbuf[i] << 8), k = 0; k < 8; k++)
            crc = (uint16_t)((crc & 0x8000u) ? ((unsigned)crc << 1) ^ 0x1021u : (unsigned)crc << 1);
    g_blocks_in++;
    if (g_refused)
        return;                                 /* deaf: no answer */
    if (g_crc_on && !g_ignores_crc && crc != g_wcrc)
    {
        rpush(0xEB);                            /* CRC error */
        g_refused = g_multi;
        return;
    }
    if (g_write_error)
    {
        rpush(0xED);                            /* write error */
        g_refused = g_multi;
        return;
    }
    memcpy(g_store[g_waddr % 64u], g_wbuf, 512);
    g_waddr++;
    rpush(0xE5);
    rpush(0x00); rpush(0x00);                   /* busy a while */
}

static uint8_t fk_xchg(void *ctx, uint8_t out)
{
    (void)ctx;
    if (g_wcrc_left > 0)                        /* the two after a block */
    {
        g_wcrc = (uint16_t)((g_wcrc << 8) | out);
        if (--g_wcrc_left == 0)
            block_arrived();
        return 0xFFu;
    }
    if (g_arg_left > 0)
    {
        g_frame[6 - g_arg_left] = out;
        if (g_arg_left >= 2)                    /* the 4 arg bytes (not the CRC) */
            g_cmd_arg = (g_cmd_arg << 8) | out;
        if (--g_arg_left == 0)
            complete_command(g_cmd, g_cmd_arg);
        return 0xFFu;
    }
    if (out == 0xFDu)                           /* the stop token */
    {
        CHECK(g_multi && !g_refused, "the stop token only ends a write that goes well");
        g_multi = false;
        return 0xFFu;
    }
    if ((out & 0xC0u) == 0x40u)                 /* command index 0b01cccccc      */
    {
        g_cmd     = out & 0x3Fu;
        g_frame[0] = out;
        if (g_hurt_cmd17 > 0 && (g_cmd == 17u || g_cmd == 24u))
        {
            g_hurt_cmd17--;
            g_frame[0] ^= 0x01u;                /* it hears CMD16 or CMD25 */
            g_cmd ^= 0x01u;
        }
        g_cmd_arg = 0;
        g_arg_left = 5;                          /* 4 arg + 1 CRC                 */
        return 0xFFu;
    }
    return rpop();                               /* a read/wait poll              */
}

static void fk_read(void *ctx, uint8_t *dst, uint32_t n)
{
    uint32_t i;
    (void)ctx;
    for (i = 0; i < n; i++) dst[i] = rpop();
}

static void fk_write(void *ctx, const uint8_t *src, uint32_t n)
{
    (void)ctx;
    CHECK_EQ(n, 512u, "a whole block");
    memcpy(g_wbuf, src, 512);
    if (g_hurt_data > 0)
    {
        g_hurt_data--;
        g_wbuf[300] ^= 0x10u;
    }
    g_wcrc_left = 2;
}

static void fk_cs(void *ctx, bool select)
{
    (void)ctx; (void)select;
    g_arg_left = 0;                              /* CS edge resyncs the parser     */
}

static uint32_t fk_ticks(void *ctx) { (void)ctx; return g_ticks++; }

static const sd_transport FAKE = {
    fk_xchg, fk_read, fk_write, fk_cs, fk_ticks, NULL
};

static void reset_card(card_profile p)
{
    int i;
    g_prof = p;
    g_card_present = true;
    g_bad_voltage  = false;
    g_rhead = g_rtail = 0;
    g_arg_left = 0;
    g_cmd = g_cmd_arg = 0;
    g_last_cmd = 0; g_last_arg = 0;
    g_ticks = 0;
    g_knows_crc   = true;
    g_ignores_crc = g_crc_on = g_multi = g_refused = g_write_error = false;
    g_wcrc_left   = g_hurt_data = g_hurt_cmd17 = g_flip_times = g_stops = g_blocks_in = 0;
    for (i = 0; i < 512; i++) g_block[i] = (uint8_t)(i * 7u + 3u);   /* a pattern */
}

/* Checksums both ways: the card is told to check, damage is sent again. */
static void test_checks(void)
{
    static uint8_t out[4 * 512], in[4 * 512];
    sd_type_t type;
    uint32_t  sectors, before;
    unsigned  k;

    for (k = 0u; k < sizeof out; k++)
        out[k] = (uint8_t)(k * 13u + (k >> 9));

    for (k = 0u; k < 4u; k++)
    {
        reset_card((card_profile)k);
        CHECK(sd_proto_init(&FAKE, &type, &sectors) && g_crc_on && sd_proto_card_checks(),
              "every kind of card is told to check, and found to do it");
        CHECK_EQ(sectors, FAKE_SECTORS, "finding out leaves nothing behind on the wire");
    }
    reset_card(PROF_SDHC);
    g_knows_crc = false;
    CHECK(sd_proto_init(&FAKE, &type, &sectors) && !sd_proto_card_checks(), "a card without CMD59 still works");
    CHECK(sd_proto_write_blocks(&FAKE, type, out, 3u, 2u) && memcmp(g_store[3], out, 1024) == 0, "and is written");
    reset_card(PROF_SDHC);
    g_ignores_crc = true;
    CHECK(sd_proto_init(&FAKE, &type, &sectors) && !sd_proto_card_checks(), "one that only says yes is seen through");
    CHECK_EQ(sectors, FAKE_SECTORS, "its answer is read to the end");

    reset_card(PROF_SDHC);
    CHECK(sd_proto_init(&FAKE, &type, &sectors), "init");
    g_wrong_frame = false;
    CHECK(sd_proto_write_blocks(&FAKE, type, out, 8u, 4u) && memcmp(g_store[8], out, 2048) == 0, "4 blocks arrive");
    CHECK(sd_proto_write_blocks(&FAKE, type, out + 512, 20u, 1u) && memcmp(g_store[20], out + 512, 512) == 0,
          "1 block arrives");
    CHECK(sd_proto_read_blocks(&FAKE, type, in, 5u, 1u) && sd_proto_read_blocks(&FAKE, type, in, 5u, 2u), "reads");
    CHECK(!g_wrong_frame, "every command had the right CRC");

    /* damaged on the way out */
    memset(g_store, 0, sizeof g_store);
    before      = sd_proto_crc_errors();
    g_hurt_data = 1;
    CHECK(sd_proto_write_blocks(&FAKE, type, out, 20u, 1u) && memcmp(g_store[20], out, 512) == 0,
          "1 block, damaged once: sent again, and right");
    g_hurt_data = 2;
    g_stops     = 0;
    CHECK(sd_proto_write_blocks(&FAKE, type, out, 8u, 4u) && memcmp(g_store[8], out, 2048) == 0,
          "4 blocks, damaged twice: right at the third try");
    CHECK_EQ(g_stops, 2, "each stopped with CMD12");
    CHECK_EQ(sd_proto_crc_errors() - before, 3u, "counted");
    memset(g_store, 0, sizeof g_store);
    g_hurt_data = 3;
    g_blocks_in = 0;
    CHECK(!sd_proto_write_blocks(&FAKE, type, out, 20u, 1u), "damaged every time: the write fails");
    CHECK_EQ(g_blocks_in, 3, "after three tries");
    CHECK_EQ(g_store[20][300], 0, "and nothing damaged is stored");
    g_hurt_data = 3;
    CHECK(!sd_proto_write_blocks(&FAKE, type, out, 8u, 4u), "4 blocks the same");
    CHECK(!g_refused && !g_multi && sd_proto_write_blocks(&FAKE, type, out, 8u, 4u) &&
          memcmp(g_store[8], out, 2048) == 0, "the card is not left waiting: the next write works");

    /* the card cannot store it: another try would not help */
    g_write_error = true;
    g_blocks_in   = 0;
    before        = sd_proto_crc_errors();
    CHECK(!sd_proto_write_blocks(&FAKE, type, out, 8u, 4u), "a write error fails");
    CHECK_EQ(g_blocks_in, 1, "at once");
    CHECK(!g_refused && sd_proto_crc_errors() == before, "stopped, and not counted as damage");
    g_write_error = false;

    /* a damaged command: it hears another one, and must not carry it out */
    before       = sd_proto_crc_errors();
    g_hurt_cmd17 = 1;
    CHECK(sd_proto_read_blocks(&FAKE, type, in, 5u, 1u) && memcmp(in, g_block, 512) == 0, "a damaged read command");
    g_hurt_cmd17 = 1;
    CHECK(sd_proto_write_blocks(&FAKE, type, out, 21u, 1u) && memcmp(g_store[21], out, 512) == 0,
          "a damaged write command");
    g_flip_times = 3;                           /* both blocks, then the first */
    CHECK(sd_proto_read_blocks(&FAKE, type, in, 5u, 2u) && memcmp(in + 512, g_block, 512) == 0,
          "damaged on the way in, twice: read again");
    CHECK_EQ(sd_proto_crc_errors() - before, 4u, "all counted");
}

int main(void)
{
    sd_type_t type;
    uint32_t  sectors;
    uint8_t   buf[512];

    /* --- init: SDHC (block-addressed) ---------------------------------- */
    reset_card(PROF_SDHC);
    CHECK(sd_proto_init(&FAKE, &type, &sectors), "SDHC: init succeeds");
    CHECK_EQ(type, SD_TYPE_SDHC, "SDHC: type detected from OCR CCS bit");
    CHECK_EQ(sectors, FAKE_SECTORS, "SDHC: CSD read + decode gives sector count");

    /* --- init: SDv2 (SDSC, byte-addressed) ----------------------------- */
    reset_card(PROF_SD2);
    CHECK(sd_proto_init(&FAKE, &type, &sectors), "SDv2: init succeeds");
    CHECK_EQ(type, SD_TYPE_SD2, "SDv2: CMD8 ok + CCS clear -> SDSC");
    CHECK_EQ(sectors, FAKE_SECTORS, "SDv2: CSD read path works");

    /* --- init: SDv1 (CMD8 rejected, ACMD41 accepted) ------------------- */
    reset_card(PROF_SD1);
    CHECK(sd_proto_init(&FAKE, &type, &sectors), "SDv1: init succeeds");
    CHECK_EQ(type, SD_TYPE_SD1, "SDv1: CMD8 illegal + ACMD41<=1 -> SD v1");

    /* --- init: MMC (CMD8 rejected, ACMD41 rejected -> CMD1) ------------ */
    reset_card(PROF_MMC);
    CHECK(sd_proto_init(&FAKE, &type, &sectors), "MMC: init succeeds");
    CHECK_EQ(type, SD_TYPE_MMC, "MMC: ACMD41>1 -> CMD1 path -> MMC");

    /* --- block addressing: SDHC uses the sector as the block address --- */
    reset_card(PROF_SDHC);
    (void)sd_proto_init(&FAKE, &type, &sectors);
    memset(buf, 0, sizeof buf);
    CHECK(sd_proto_read_blocks(&FAKE, SD_TYPE_SDHC, buf, 5u, 1u),
          "SDHC: single-block read succeeds");
    CHECK_EQ(g_last_cmd, 17u, "SDHC read: issued CMD17");
    CHECK_EQ(g_last_arg, 5u, "SDHC read: LBA passed as a BLOCK address (=sector)");
    CHECK(memcmp(buf, g_block, 512) == 0, "SDHC read: 512 data bytes round-trip");

    /* --- block addressing: byte-addressed cards multiply by 512 -------- */
    reset_card(PROF_SD2);
    (void)sd_proto_init(&FAKE, &type, &sectors);
    CHECK(sd_proto_read_blocks(&FAKE, SD_TYPE_SD2, buf, 5u, 1u),
          "SDv2: single-block read succeeds");
    CHECK_EQ(g_last_arg, 5u * 512u, "SDv2 read: LBA passed as a BYTE address (sector*512)");

    /* --- write path: single block (CMD24 + data-response accepted) ----- */
    reset_card(PROF_SDHC);
    (void)sd_proto_init(&FAKE, &type, &sectors);
    memset(buf, 0xA5, sizeof buf);
    CHECK(sd_proto_write_blocks(&FAKE, SD_TYPE_SDHC, buf, 9u, 1u),
          "SDHC: single-block write accepted (data-response 0b***0_0101)");
    CHECK_EQ(g_last_cmd, 24u, "SDHC write: issued CMD24");
    CHECK_EQ(g_last_arg, 9u, "SDHC write: LBA passed as a BLOCK address");

    /* --- error path: no card (CMD0 never leaves idle) ------------------ */
    reset_card(PROF_SDHC);
    g_card_present = false;
    type = SD_TYPE_SDHC; sectors = 12345u;
    CHECK(!sd_proto_init(&FAKE, &type, &sectors), "no card: init fails");
    CHECK_EQ(type, SD_TYPE_NONE, "no card: type reset to NONE");
    CHECK_EQ(sectors, 0u, "no card: sector count reset to 0");

    /* --- error path: CMD8 voltage-range mismatch ---------------------- */
    reset_card(PROF_SDHC);
    g_bad_voltage = true;
    CHECK(!sd_proto_init(&FAKE, &type, &sectors),
          "bad voltage: CMD8 echo mismatch -> init fails");

    /* --- multi-block read: CMD18 streams N blocks, then CMD12 stops ---- */
    reset_card(PROF_SDHC);
    (void)sd_proto_init(&FAKE, &type, &sectors);
    {
        uint8_t two[1024];
        memset(two, 0, sizeof two);
        CHECK(sd_proto_read_blocks(&FAKE, SD_TYPE_SDHC, two, 20u, 2u),
              "SDHC: 2-block read succeeds (CMD18 stream)");
        /* CMD12 completing last (not two CMD17s) proves the multi-block path. */
        CHECK_EQ(g_last_cmd, 12u, "multi read: STOP_TRANSMISSION (CMD12) issued");
        CHECK(memcmp(two, g_block, 512) == 0, "multi read: block 0 data correct");
        CHECK(memcmp(two + 512, g_block, 512) == 0, "multi read: block 1 data correct");
    }

    /* --- a data bit damaged between card and host: the read must fail --- */
    reset_card(PROF_SDHC);
    (void)sd_proto_init(&FAKE, &type, &sectors);
    {
        uint8_t  two[1024];
        uint32_t before = sd_proto_crc_errors();
        g_flip_bit = true;
        CHECK(!sd_proto_read_blocks(&FAKE, SD_TYPE_SDHC, buf, 5u, 1u), "damaged bit: single read fails");
        CHECK(!sd_proto_read_blocks(&FAKE, SD_TYPE_SDHC, two, 5u, 2u), "damaged bit: 2-block read fails");
        g_flip_bit = false;
        CHECK_EQ(sd_proto_crc_errors() - before, 6u, "damaged bit: three tries each, all counted");
    }

    /* --- multi-block write: ACMD23 pre-erase + CMD25 + STOP token ------ */
    reset_card(PROF_SDHC);
    (void)sd_proto_init(&FAKE, &type, &sectors);
    {
        uint8_t two[1024];
        memset(two, 0x5A, sizeof two);
        CHECK(sd_proto_write_blocks(&FAKE, SD_TYPE_SDHC, two, 30u, 2u),
              "SDHC: 2-block write succeeds (CMD25 + STOP token)");
        CHECK_EQ(g_last_cmd, 25u, "multi write: WRITE_MULTIPLE_BLOCK (CMD25) issued");
    }

    test_checks();
    TD_DONE();
}
