/**************************************************************************
** SD-over-SPI PROTOCOL CORE - see sd_proto.h.                            **
**                                                                        **
** Lifted VERBATIM from sd_spi.c's init + block-I/O logic; the only change **
** is that every hardware/timing call now goes through the sd_transport    **
** vtable (t->xchg / t->read / t->write / t->cs / t->ticks_ms) instead of  **
** spi_ / gpio_ / pico-time. The command bytes on the wire are identical.  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include "sd_proto.h"
#include "sd_csd.h"      /* sd_decode_capacity - pure v1/v2 bit math (host-tested) */

/* SD commands (SPI mode). */
#define CMD0    0   /* GO_IDLE_STATE       */
#define CMD1    1   /* SEND_OP_COND (MMC)  */
#define CMD8    8   /* SEND_IF_COND        */
#define CMD9    9   /* SEND_CSD            */
#define CMD12   12  /* STOP_TRANSMISSION   */
#define CMD16   16  /* SET_BLOCKLEN        */
#define CMD17   17  /* READ_SINGLE_BLOCK   */
#define CMD18   18  /* READ_MULTIPLE_BLOCK */
#define CMD23   23  /* SET_BLOCK_COUNT (MMC) */
#define CMD24   24  /* WRITE_BLOCK         */
#define CMD25   25  /* WRITE_MULTIPLE_BLOCK*/
#define CMD55   55  /* APP_CMD             */
#define CMD58   58  /* READ_OCR            */
#define ACMD23  23  /* SET_WR_BLK_ERASE_COUNT */
#define ACMD41  41  /* SD_SEND_OP_COND     */

/* Data tokens. */
#define TOK_START_BLOCK     0xFEu   /* CMD17/18/24 single-block start   */
#define TOK_START_MULTI     0xFCu   /* CMD25 multi-block start          */
#define TOK_STOP_MULTI      0xFDu   /* CMD25 stop                       */

/* R1 response bits. */
#define R1_IDLE             0x01u
#define R1_ILLEGAL_CMD      0x04u

/* --- transport shorthands ---------------------------------------------- */

static inline uint8_t  xchg(const sd_transport *t, uint8_t out) { return t->xchg(t->ctx, out); }
static inline void     cs_low(const sd_transport *t)  { t->cs(t->ctx, true);  }
static inline void     cs_high(const sd_transport *t) { t->cs(t->ctx, false); }
static inline uint32_t now_ms(const sd_transport *t)  { return t->ticks_ms(t->ctx); }

/* --- low-level protocol ------------------------------------------------- */

/** Wait for the card to stop holding DO low (busy). Returns false on timeout.
 *  Structure matches the old make_timeout_time_ms/time_reached do-while: at
 *  least one exchange, then an elapsed-ms check (unsigned diff, wrap-safe). */
static uint32_t s_longest_busy_ms;

static bool wait_ready(const sd_transport *t, uint32_t timeout_ms)
{
    uint32_t start = now_ms(t);
    uint32_t took;
    bool     ready;

    do
    {
        ready = xchg(t, 0xFF) == 0xFF;
        took  = now_ms(t) - start;
    } while (!ready && took < timeout_ms);

    if (took > s_longest_busy_ms)
        s_longest_busy_ms = took;
    return ready;
}

uint32_t sd_proto_longest_busy(void)
{
    const uint32_t ms = s_longest_busy_ms;

    s_longest_busy_ms = 0;
    return ms;
}

/**
 * Send a command, return R1.
 * Note the CRC bytes: SPI mode ignores CRC EXCEPT for CMD0 and CMD8, whose
 * CRCs are fixed constants - so they are hard-coded rather than computed.
 */
static uint8_t send_cmd(const sd_transport *t, uint8_t cmd, uint32_t arg)
{
    uint8_t r1;
    int retry;

    if (!wait_ready(t, 500))
        return 0xFF;

    xchg(t, 0x40 | cmd);
    xchg(t, (uint8_t)(arg >> 24));
    xchg(t, (uint8_t)(arg >> 16));
    xchg(t, (uint8_t)(arg >> 8));
    xchg(t, (uint8_t)arg);

    if (cmd == CMD0)      xchg(t, 0x95);  /* valid CRC for CMD0(0)          */
    else if (cmd == CMD8) xchg(t, 0x87);  /* valid CRC for CMD8(0x1AA)      */
    else                  xchg(t, 0x01);  /* dummy CRC + stop bit           */

    /* CMD12's first response byte is a stuff byte - discard it. */
    if (cmd == CMD12)
        xchg(t, 0xFF);

    /* R1 arrives within 8 bytes; the top bit is 0 when it is real. */
    for (retry = 0; retry < 10; retry++)
    {
        r1 = xchg(t, 0xFF);
        if ((r1 & 0x80u) == 0)
            return r1;
    }
    return 0xFF;
}

/** CMD55 + ACMD<n>. */
static uint8_t send_acmd(const sd_transport *t, uint8_t cmd, uint32_t arg)
{
    uint8_t r1 = send_cmd(t, CMD55, 0);
    if (r1 > 1)
        return r1;
    return send_cmd(t, cmd, arg);
}

/* CRC-16 of a data block: polynomial 0x1021, start value 0, high bit first
 * (SD Physical Layer spec, "CRC16"). By table: every sector read passes here. */
static const uint16_t CRC16_TAB[256] =
{
    0x0000u, 0x1021u, 0x2042u, 0x3063u, 0x4084u, 0x50A5u, 0x60C6u, 0x70E7u,
    0x8108u, 0x9129u, 0xA14Au, 0xB16Bu, 0xC18Cu, 0xD1ADu, 0xE1CEu, 0xF1EFu,
    0x1231u, 0x0210u, 0x3273u, 0x2252u, 0x52B5u, 0x4294u, 0x72F7u, 0x62D6u,
    0x9339u, 0x8318u, 0xB37Bu, 0xA35Au, 0xD3BDu, 0xC39Cu, 0xF3FFu, 0xE3DEu,
    0x2462u, 0x3443u, 0x0420u, 0x1401u, 0x64E6u, 0x74C7u, 0x44A4u, 0x5485u,
    0xA56Au, 0xB54Bu, 0x8528u, 0x9509u, 0xE5EEu, 0xF5CFu, 0xC5ACu, 0xD58Du,
    0x3653u, 0x2672u, 0x1611u, 0x0630u, 0x76D7u, 0x66F6u, 0x5695u, 0x46B4u,
    0xB75Bu, 0xA77Au, 0x9719u, 0x8738u, 0xF7DFu, 0xE7FEu, 0xD79Du, 0xC7BCu,
    0x48C4u, 0x58E5u, 0x6886u, 0x78A7u, 0x0840u, 0x1861u, 0x2802u, 0x3823u,
    0xC9CCu, 0xD9EDu, 0xE98Eu, 0xF9AFu, 0x8948u, 0x9969u, 0xA90Au, 0xB92Bu,
    0x5AF5u, 0x4AD4u, 0x7AB7u, 0x6A96u, 0x1A71u, 0x0A50u, 0x3A33u, 0x2A12u,
    0xDBFDu, 0xCBDCu, 0xFBBFu, 0xEB9Eu, 0x9B79u, 0x8B58u, 0xBB3Bu, 0xAB1Au,
    0x6CA6u, 0x7C87u, 0x4CE4u, 0x5CC5u, 0x2C22u, 0x3C03u, 0x0C60u, 0x1C41u,
    0xEDAEu, 0xFD8Fu, 0xCDECu, 0xDDCDu, 0xAD2Au, 0xBD0Bu, 0x8D68u, 0x9D49u,
    0x7E97u, 0x6EB6u, 0x5ED5u, 0x4EF4u, 0x3E13u, 0x2E32u, 0x1E51u, 0x0E70u,
    0xFF9Fu, 0xEFBEu, 0xDFDDu, 0xCFFCu, 0xBF1Bu, 0xAF3Au, 0x9F59u, 0x8F78u,
    0x9188u, 0x81A9u, 0xB1CAu, 0xA1EBu, 0xD10Cu, 0xC12Du, 0xF14Eu, 0xE16Fu,
    0x1080u, 0x00A1u, 0x30C2u, 0x20E3u, 0x5004u, 0x4025u, 0x7046u, 0x6067u,
    0x83B9u, 0x9398u, 0xA3FBu, 0xB3DAu, 0xC33Du, 0xD31Cu, 0xE37Fu, 0xF35Eu,
    0x02B1u, 0x1290u, 0x22F3u, 0x32D2u, 0x4235u, 0x5214u, 0x6277u, 0x7256u,
    0xB5EAu, 0xA5CBu, 0x95A8u, 0x8589u, 0xF56Eu, 0xE54Fu, 0xD52Cu, 0xC50Du,
    0x34E2u, 0x24C3u, 0x14A0u, 0x0481u, 0x7466u, 0x6447u, 0x5424u, 0x4405u,
    0xA7DBu, 0xB7FAu, 0x8799u, 0x97B8u, 0xE75Fu, 0xF77Eu, 0xC71Du, 0xD73Cu,
    0x26D3u, 0x36F2u, 0x0691u, 0x16B0u, 0x6657u, 0x7676u, 0x4615u, 0x5634u,
    0xD94Cu, 0xC96Du, 0xF90Eu, 0xE92Fu, 0x99C8u, 0x89E9u, 0xB98Au, 0xA9ABu,
    0x5844u, 0x4865u, 0x7806u, 0x6827u, 0x18C0u, 0x08E1u, 0x3882u, 0x28A3u,
    0xCB7Du, 0xDB5Cu, 0xEB3Fu, 0xFB1Eu, 0x8BF9u, 0x9BD8u, 0xABBBu, 0xBB9Au,
    0x4A75u, 0x5A54u, 0x6A37u, 0x7A16u, 0x0AF1u, 0x1AD0u, 0x2AB3u, 0x3A92u,
    0xFD2Eu, 0xED0Fu, 0xDD6Cu, 0xCD4Du, 0xBDAAu, 0xAD8Bu, 0x9DE8u, 0x8DC9u,
    0x7C26u, 0x6C07u, 0x5C64u, 0x4C45u, 0x3CA2u, 0x2C83u, 0x1CE0u, 0x0CC1u,
    0xEF1Fu, 0xFF3Eu, 0xCF5Du, 0xDF7Cu, 0xAF9Bu, 0xBFBAu, 0x8FD9u, 0x9FF8u,
    0x6E17u, 0x7E36u, 0x4E55u, 0x5E74u, 0x2E93u, 0x3EB2u, 0x0ED1u, 0x1EF0u,
};

static uint16_t crc16(const uint8_t *p, uint32_t len)
{
    uint16_t crc = 0u;

    while (len-- != 0u)
        crc = (uint16_t)((crc << 8) ^ CRC16_TAB[(uint8_t)((crc >> 8) ^ *p++)]);
    return crc;
}

static uint32_t s_crc_errors;

uint32_t sd_proto_crc_errors(void) { return s_crc_errors; }

/** Wait for a data token (0xFE / 0xFC), then read `len` bytes + 2 CRC. */
static bool read_data(const sd_transport *t, uint8_t *dst, uint32_t len)
{
    uint32_t start = now_ms(t);
    uint16_t crc;
    uint8_t  tok;

    do
    {
        tok = xchg(t, 0xFF);
        if (tok != 0xFF)
            break;
    } while ((now_ms(t) - start) < 200u);

    if (tok != TOK_START_BLOCK)
        return false;   /* an error token, or we timed out */

    t->read(t->ctx, dst, len);

    /* The card sends the CRC of every block even with CRC mode off (off only
     * means that IT does not check ours). A wrong one = the bytes were damaged
     * on the way: fail the read, never hand out damaged disk contents. */
    crc  = (uint16_t)(xchg(t, 0xFF) << 8);
    crc |= xchg(t, 0xFF);
    if (crc != crc16(dst, len))
    {
        s_crc_errors++;
        return false;
    }
    return true;
}

static bool write_data(const sd_transport *t, const uint8_t *src, uint8_t token)
{
    uint8_t resp;

    if (!wait_ready(t, 500))
        return false;

    xchg(t, token);
    if (token == TOK_STOP_MULTI)
        return true;      /* stop token carries no payload */

    t->write(t->ctx, src, 512);
    xchg(t, 0xFF);           /* dummy CRC */
    xchg(t, 0xFF);

    /* Data response: xxx0sss1, sss=010 accepted. */
    resp = xchg(t, 0xFF);
    return ((resp & 0x1Fu) == 0x05u);
}

/* --- init --------------------------------------------------------------- */

/** Read the CSD and derive the sector count. */
static uint32_t read_capacity(const sd_transport *t)
{
    uint8_t csd[16];

    if (send_cmd(t, CMD9, 0) != 0)
        return 0;
    if (!read_data(t, csd, sizeof(csd)))
        return 0;

    /* Pure v1/v2 capacity math is host-tested in sd_csd.c. */
    return sd_decode_capacity(csd);
}

bool sd_proto_init(const sd_transport *t, sd_type_t *out_type,
                   uint32_t *out_sectors)
{
    uint8_t   r1, ocr[4];
    int       i;
    uint32_t  start;
    sd_type_t type     = SD_TYPE_NONE;
    uint32_t  sectors  = 0;

    if (out_type)    *out_type    = SD_TYPE_NONE;
    if (out_sectors) *out_sectors = 0;

    /* >=74 clocks with CS high to put the card into native SPI mode. */
    for (i = 0; i < 10; i++)
        xchg(t, 0xFF);

    cs_low(t);

    /* CMD0: go idle. Retry - some cards need a few goes from cold. */
    for (i = 0; i < 10; i++)
    {
        r1 = send_cmd(t, CMD0, 0);
        if (r1 == R1_IDLE)
            break;
    }
    if (r1 != R1_IDLE)
    {
        cs_high(t);
        return false;   /* no card, or it never entered idle */
    }

    /* CMD8: v2 cards answer R7; v1/MMC reject it as an illegal command. */
    r1 = send_cmd(t, CMD8, 0x1AAu);
    if (r1 == R1_IDLE)
    {
        for (i = 0; i < 4; i++)
            ocr[i] = xchg(t, 0xFF);

        if (ocr[2] != 0x01 || ocr[3] != 0xAA)
        {
            cs_high(t);
            return false;   /* voltage range not supported */
        }

        /* ACMD41 with HCS=1, until the card leaves idle. Cold cards can take
         * a while; the spec allows up to 1 s. */
        start = now_ms(t);
        do {
            r1 = send_acmd(t, ACMD41, 0x40000000u);
        } while (r1 != 0 && (now_ms(t) - start) < 1000u);

        if (r1 != 0)
        {
            cs_high(t);
            return false;
        }

        /* CMD58: OCR bit 30 (CCS) distinguishes block- from byte-addressed. */
        if (send_cmd(t, CMD58, 0) != 0)
        {
            cs_high(t);
            return false;
        }
        for (i = 0; i < 4; i++)
            ocr[i] = xchg(t, 0xFF);

        type = (ocr[0] & 0x40u) ? SD_TYPE_SDHC : SD_TYPE_SD2;
    }
    else
    {
        /* v1 SD or MMC: try ACMD41 first, fall back to CMD1. */
        r1 = send_acmd(t, ACMD41, 0);
        if (r1 <= 1)
        {
            type = SD_TYPE_SD1;
            start = now_ms(t);
            do {
                r1 = send_acmd(t, ACMD41, 0);
            } while (r1 != 0 && (now_ms(t) - start) < 1000u);
        }
        else
        {
            type = SD_TYPE_MMC;
            start = now_ms(t);
            do {
                r1 = send_cmd(t, CMD1, 0);
            } while (r1 != 0 && (now_ms(t) - start) < 1000u);
        }

        if (r1 != 0)
        {
            cs_high(t);
            return false;
        }
    }

    /* Byte-addressed cards need an explicit 512-byte block length.
     * SDHC/SDXC are fixed at 512 and reject CMD16. */
    if (type != SD_TYPE_SDHC)
    {
        if (send_cmd(t, CMD16, 512) != 0)
        {
            cs_high(t);
            return false;
        }
    }

    sectors = read_capacity(t);
    cs_high(t);

    if (out_type)    *out_type    = type;
    if (out_sectors) *out_sectors = sectors;
    return true;
}

/* --- block I/O ---------------------------------------------------------- */

/** SDHC/SDXC address in blocks; everything older addresses in bytes. */
static inline uint32_t lba_to_addr(sd_type_t type, uint32_t sector)
{
    return (type == SD_TYPE_SDHC) ? sector : (sector * 512u);
}

bool sd_proto_read_blocks(const sd_transport *t, sd_type_t type,
                          uint8_t *dst, uint32_t sector, uint32_t count)
{
    bool ok = true;

    if (count == 0)
        return false;

    cs_low(t);

    if (count == 1)
    {
        ok = (send_cmd(t, CMD17, lba_to_addr(type, sector)) == 0) &&
             read_data(t, dst, 512);
    }
    else
    {
        if (send_cmd(t, CMD18, lba_to_addr(type, sector)) == 0)
        {
            while (count--)
            {
                if (!read_data(t, dst, 512)) { ok = false; break; }
                dst += 512;
            }
            send_cmd(t, CMD12, 0);   /* stop transmission */
        }
        else
        {
            ok = false;
        }
    }

    cs_high(t);
    return ok;
}

bool sd_proto_write_blocks(const sd_transport *t, sd_type_t type,
                           const uint8_t *src, uint32_t sector, uint32_t count)
{
    bool ok = true;

    if (count == 0)
        return false;

    cs_low(t);

    if (count == 1)
    {
        ok = (send_cmd(t, CMD24, lba_to_addr(type, sector)) == 0) &&
             write_data(t, src, TOK_START_BLOCK);
    }
    else
    {
        /* Pre-erase hint: lets the card erase ahead instead of per-block.
         * Best-effort - a card refusing ACMD23 still writes correctly. */
        if (type == SD_TYPE_SD1 || type == SD_TYPE_SD2 || type == SD_TYPE_SDHC)
            send_acmd(t, ACMD23, count);

        if (send_cmd(t, CMD25, lba_to_addr(type, sector)) == 0)
        {
            while (count--)
            {
                if (!write_data(t, src, TOK_START_MULTI)) { ok = false; break; }
                src += 512;
            }
            if (ok)
                ok = write_data(t, (const uint8_t *)0, TOK_STOP_MULTI);
        }
        else
        {
            ok = false;
        }
    }

    if (ok)
        ok = wait_ready(t, 500);

    cs_high(t);
    return ok;
}

bool sd_proto_sync(const sd_transport *t)
{
    bool ok;
    cs_low(t);
    ok = wait_ready(t, 500);
    cs_high(t);
    return ok;
}
