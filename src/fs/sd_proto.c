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
static bool wait_ready(const sd_transport *t, uint32_t timeout_ms)
{
    uint32_t start = now_ms(t);
    do
    {
        if (xchg(t, 0xFF) == 0xFF)
            return true;
    } while ((now_ms(t) - start) < timeout_ms);
    return false;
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

/** Wait for a data token (0xFE / 0xFC), then read `len` bytes + 2 CRC. */
static bool read_data(const sd_transport *t, uint8_t *dst, uint32_t len)
{
    uint32_t start = now_ms(t);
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

    xchg(t, 0xFF);   /* CRC - not checked: SPI mode CRC is off by default */
    xchg(t, 0xFF);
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
