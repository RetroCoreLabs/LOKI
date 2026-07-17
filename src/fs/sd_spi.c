/**************************************************************************
** SD CARD over SPI1 - Olimex RP2350-PICO2-BB48R                          **
**                                                                        **
** Pins from CONTROLLER-DESIGN.md's verified pin-reservation table, and    **
** cross-checked against Olimex's schematic:                              **
**   GPIO9  SPI1_CSn  SD CS                                               **
**   GPIO10 SPI1_SCK  SD_CLK                                              **
**   GPIO11 SPI1_TX   SD_CMD  (MOSI)                                      **
**   GPIO24 SPI1_RX   SD_DAT0 (MISO)                                      **
**                                                                        **
** CS is driven as a plain GPIO, NOT as the SPI peripheral's hardware CS.  **
** SD demands CS stay asserted across a whole multi-byte transaction; the  **
** PL022 would deassert it between frames and the card would abort.        **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <string.h>

#include "pico/stdlib.h"
#include "hardware/spi.h"
#include "hardware/gpio.h"

#include "sd_spi.h"
#include "boards/olimex_rp2350_pico2_bb48r.h"

#define SD_SPI      OLIMEX_BB48R_SD_SPI_PORT
#define PIN_CS      OLIMEX_BB48R_SD_CS_PIN
#define PIN_SCK     OLIMEX_BB48R_SD_SCK_PIN
#define PIN_MOSI    OLIMEX_BB48R_SD_MOSI_PIN
#define PIN_MISO    OLIMEX_BB48R_SD_MISO_PIN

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

static sd_type_t g_type = SD_TYPE_NONE;
static uint32_t  g_clk_hz;
static uint32_t  g_sectors;
static bool      g_ok;

/* --- low level ---------------------------------------------------------- */

static inline void cs_low(void)  { gpio_put(PIN_CS, 0); }
static inline void cs_high(void)
{
    gpio_put(PIN_CS, 1);
    /* The card releases DO one clock AFTER CS goes high. Without this byte
     * the next transaction can see a stale bit. Classic SD-over-SPI gotcha. */
    uint8_t ff = 0xFF;
    spi_write_blocking(SD_SPI, &ff, 1);
}

static uint8_t xchg(uint8_t out)
{
    uint8_t in = 0xFF;
    spi_write_read_blocking(SD_SPI, &out, &in, 1);
    return in;
}

/** Wait for the card to stop holding DO low (busy). Returns false on timeout. */
static bool wait_ready(uint32_t timeout_ms)
{
    absolute_time_t deadline = make_timeout_time_ms(timeout_ms);
    do
    {
        if (xchg(0xFF) == 0xFF)
            return true;
    } while (!time_reached(deadline));
    return false;
}

/**
 * Send a command, return R1.
 * Note the CRC bytes: SPI mode ignores CRC EXCEPT for CMD0 and CMD8, whose
 * CRCs are fixed constants - so they are hard-coded rather than computed.
 */
static uint8_t send_cmd(uint8_t cmd, uint32_t arg)
{
    uint8_t r1;
    int retry;

    if (!wait_ready(500))
        return 0xFF;

    xchg(0x40 | cmd);
    xchg((uint8_t)(arg >> 24));
    xchg((uint8_t)(arg >> 16));
    xchg((uint8_t)(arg >> 8));
    xchg((uint8_t)arg);

    if (cmd == CMD0)      xchg(0x95);  /* valid CRC for CMD0(0)          */
    else if (cmd == CMD8) xchg(0x87);  /* valid CRC for CMD8(0x1AA)      */
    else                  xchg(0x01);  /* dummy CRC + stop bit           */

    /* CMD12's first response byte is a stuff byte - discard it. */
    if (cmd == CMD12)
        xchg(0xFF);

    /* R1 arrives within 8 bytes; the top bit is 0 when it is real. */
    for (retry = 0; retry < 10; retry++)
    {
        r1 = xchg(0xFF);
        if ((r1 & 0x80u) == 0)
            return r1;
    }
    return 0xFF;
}

/** CMD55 + ACMD<n>. */
static uint8_t send_acmd(uint8_t cmd, uint32_t arg)
{
    uint8_t r1 = send_cmd(CMD55, 0);
    if (r1 > 1)
        return r1;
    return send_cmd(cmd, arg);
}

/** Wait for a data token (0xFE / 0xFC), then read `len` bytes + 2 CRC. */
static bool read_data(uint8_t *dst, size_t len)
{
    absolute_time_t deadline = make_timeout_time_ms(200);
    uint8_t tok;

    do
    {
        tok = xchg(0xFF);
        if (tok != 0xFF)
            break;
    } while (!time_reached(deadline));

    if (tok != TOK_START_BLOCK)
        return false;   /* an error token, or we timed out */

    memset(dst, 0xFF, len);
    spi_read_blocking(SD_SPI, 0xFF, dst, len);

    xchg(0xFF);   /* CRC - not checked: SPI mode CRC is off by default */
    xchg(0xFF);
    return true;
}

static bool write_data(const uint8_t *src, uint8_t token)
{
    uint8_t resp;

    if (!wait_ready(500))
        return false;

    xchg(token);
    if (token == TOK_STOP_MULTI)
        return true;      /* stop token carries no payload */

    spi_write_blocking(SD_SPI, src, 512);
    xchg(0xFF);           /* dummy CRC */
    xchg(0xFF);

    /* Data response: xxx0sss1, sss=010 accepted. */
    resp = xchg(0xFF);
    return ((resp & 0x1Fu) == 0x05u);
}

/* --- init --------------------------------------------------------------- */

/** Read the CSD and derive the sector count. */
static void read_capacity(void)
{
    uint8_t csd[16];

    g_sectors = 0;
    if (send_cmd(CMD9, 0) != 0)
        return;
    if (!read_data(csd, sizeof(csd)))
        return;

    if ((csd[0] >> 6) == 1)
    {
        /* CSD v2 (SDHC/SDXC): capacity = (C_SIZE+1) * 512 KB */
        uint32_t csize = (((uint32_t)csd[7] & 0x3F) << 16) |
                         ((uint32_t)csd[8] << 8) | csd[9];
        g_sectors = (csize + 1) * 1024u;
    }
    else
    {
        /* CSD v1: capacity = (C_SIZE+1) * 2^(C_SIZE_MULT+2) * 2^READ_BL_LEN */
        uint32_t csize = (((uint32_t)csd[6] & 0x03) << 10) |
                         ((uint32_t)csd[7] << 2) | (csd[8] >> 6);
        uint32_t mult  = ((((uint32_t)csd[9] & 0x03) << 1) | (csd[10] >> 7)) + 2;
        uint32_t blen  = csd[5] & 0x0F;
        g_sectors = (csize + 1) << (mult + blen - 9);
    }
}

bool sd_init(void)
{
    uint8_t r1, ocr[4];
    int i;
    absolute_time_t deadline;

    g_type = SD_TYPE_NONE;
    g_ok = false;
    g_sectors = 0;

    /* CS as plain GPIO - see the file header for why not hardware CS. */
    gpio_init(PIN_CS);
    gpio_set_dir(PIN_CS, GPIO_OUT);
    gpio_put(PIN_CS, 1);

    g_clk_hz = spi_init(SD_SPI, SD_INIT_CLK_HZ);
    gpio_set_function(PIN_SCK,  GPIO_FUNC_SPI);
    gpio_set_function(PIN_MOSI, GPIO_FUNC_SPI);
    gpio_set_function(PIN_MISO, GPIO_FUNC_SPI);
    spi_set_format(SD_SPI, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);

    /* MISO needs a pull-up. The BB48R schematic HAS pads for 10k pull-ups
     * (R19-R23) but the only BOM Olimex publishes is the non-R variant, where
     * they are marked NA - so we cannot assume they are fitted. The internal
     * pull-up costs nothing and makes us independent of that question.
     * (An internal pull-UP is unaffected by RP2350-E9: that erratum is
     * pull-DOWN only. See the board header.) */
    gpio_pull_up(PIN_MISO);

    /* >=74 clocks with CS high to put the card into native SPI mode. */
    sleep_ms(1);
    for (i = 0; i < 10; i++)
        xchg(0xFF);

    cs_low();

    /* CMD0: go idle. Retry - some cards need a few goes from cold. */
    for (i = 0; i < 10; i++)
    {
        r1 = send_cmd(CMD0, 0);
        if (r1 == R1_IDLE)
            break;
    }
    if (r1 != R1_IDLE)
    {
        cs_high();
        return false;   /* no card, or it never entered idle */
    }

    /* CMD8: v2 cards answer R7; v1/MMC reject it as an illegal command. */
    r1 = send_cmd(CMD8, 0x1AAu);
    if (r1 == R1_IDLE)
    {
        for (i = 0; i < 4; i++)
            ocr[i] = xchg(0xFF);

        if (ocr[2] != 0x01 || ocr[3] != 0xAA)
        {
            cs_high();
            return false;   /* voltage range not supported */
        }

        /* ACMD41 with HCS=1, until the card leaves idle. Cold cards can take
         * a while; the spec allows up to 1 s. */
        deadline = make_timeout_time_ms(1000);
        do {
            r1 = send_acmd(ACMD41, 0x40000000u);
        } while (r1 != 0 && !time_reached(deadline));

        if (r1 != 0)
        {
            cs_high();
            return false;
        }

        /* CMD58: OCR bit 30 (CCS) distinguishes block- from byte-addressed. */
        if (send_cmd(CMD58, 0) != 0)
        {
            cs_high();
            return false;
        }
        for (i = 0; i < 4; i++)
            ocr[i] = xchg(0xFF);

        g_type = (ocr[0] & 0x40u) ? SD_TYPE_SDHC : SD_TYPE_SD2;
    }
    else
    {
        /* v1 SD or MMC: try ACMD41 first, fall back to CMD1. */
        r1 = send_acmd(ACMD41, 0);
        if (r1 <= 1)
        {
            g_type = SD_TYPE_SD1;
            deadline = make_timeout_time_ms(1000);
            do {
                r1 = send_acmd(ACMD41, 0);
            } while (r1 != 0 && !time_reached(deadline));
        }
        else
        {
            g_type = SD_TYPE_MMC;
            deadline = make_timeout_time_ms(1000);
            do {
                r1 = send_cmd(CMD1, 0);
            } while (r1 != 0 && !time_reached(deadline));
        }

        if (r1 != 0)
        {
            cs_high();
            g_type = SD_TYPE_NONE;
            return false;
        }
    }

    /* Byte-addressed cards need an explicit 512-byte block length.
     * SDHC/SDXC are fixed at 512 and reject CMD16. */
    if (g_type != SD_TYPE_SDHC)
    {
        if (send_cmd(CMD16, 512) != 0)
        {
            cs_high();
            g_type = SD_TYPE_NONE;
            return false;
        }
    }

    read_capacity();
    cs_high();

    /* Init done - wind the clock up to run speed. */
    g_clk_hz = spi_set_baudrate(SD_SPI, SD_RUN_CLK_HZ);
    g_ok = true;
    return true;
}

/* --- block I/O ---------------------------------------------------------- */

/** SDHC/SDXC address in blocks; everything older addresses in bytes. */
static inline uint32_t lba_to_addr(uint32_t sector)
{
    return (g_type == SD_TYPE_SDHC) ? sector : (sector * 512u);
}

bool sd_read_blocks(uint8_t *dst, uint32_t sector, uint32_t count)
{
    bool ok = true;

    if (!g_ok || count == 0)
        return false;

    cs_low();

    if (count == 1)
    {
        ok = (send_cmd(CMD17, lba_to_addr(sector)) == 0) && read_data(dst, 512);
    }
    else
    {
        if (send_cmd(CMD18, lba_to_addr(sector)) == 0)
        {
            while (count--)
            {
                if (!read_data(dst, 512)) { ok = false; break; }
                dst += 512;
            }
            send_cmd(CMD12, 0);   /* stop transmission */
        }
        else
        {
            ok = false;
        }
    }

    cs_high();
    return ok;
}

bool sd_write_blocks(const uint8_t *src, uint32_t sector, uint32_t count)
{
    bool ok = true;

    if (!g_ok || count == 0)
        return false;

    cs_low();

    if (count == 1)
    {
        ok = (send_cmd(CMD24, lba_to_addr(sector)) == 0) &&
             write_data(src, TOK_START_BLOCK);
    }
    else
    {
        /* Pre-erase hint: lets the card erase ahead instead of per-block.
         * Best-effort - a card refusing ACMD23 still writes correctly. */
        if (g_type == SD_TYPE_SD1 || g_type == SD_TYPE_SD2 || g_type == SD_TYPE_SDHC)
            send_acmd(ACMD23, count);

        if (send_cmd(CMD25, lba_to_addr(sector)) == 0)
        {
            while (count--)
            {
                if (!write_data(src, TOK_START_MULTI)) { ok = false; break; }
                src += 512;
            }
            if (ok)
                ok = write_data(NULL, TOK_STOP_MULTI);
        }
        else
        {
            ok = false;
        }
    }

    if (ok)
        ok = wait_ready(500);

    cs_high();
    return ok;
}

bool sd_sync(void)
{
    bool ok;
    if (!g_ok)
        return false;
    cs_low();
    ok = wait_ready(500);
    cs_high();
    return ok;
}

/* --- accessors ---------------------------------------------------------- */

bool      sd_present(void)      { return g_ok; }
sd_type_t sd_get_type(void)     { return g_type; }
uint32_t  sd_sector_count(void) { return g_sectors; }
uint32_t  sd_get_clk_hz(void)   { return g_clk_hz; }

uint32_t sd_set_clk_hz(uint32_t hz)
{
    /* Report what the divisor actually gave us, not what was asked for. */
    g_clk_hz = spi_set_baudrate(SD_SPI, hz);
    return g_clk_hz;
}

const char *sd_type_name(void)
{
    switch (g_type)
    {
    case SD_TYPE_MMC:  return "MMC v3";
    case SD_TYPE_SD1:  return "SD v1";
    case SD_TYPE_SD2:  return "SD v2 (SDSC)";
    case SD_TYPE_SDHC: return "SDHC/SDXC";
    default:           return "none";
    }
}
