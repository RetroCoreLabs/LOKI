/**************************************************************************
** SD CARD over SPI1 - Olimex RP2350-PICO2-BB48R                          **
**                                                                        **
** Pins from the verified pin-reservation table (docs/HARDWARE.md), and  **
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
** This file is now just the HARDWARE TRANSPORT + public API: the protocol **
** state machine (CMD0/CMD8/ACMD41/... + block I/O) lives in the portable, **
** host-tested sd_proto.c, driven through the sd_transport vtable below. So **
** the init/read/write LOGIC is proven on the host; this file only wires   **
** that logic to spi_ / gpio_ / pico-time for the real card.               **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <string.h>

#include "pico/stdlib.h"
#include "hardware/spi.h"
#include "hardware/gpio.h"

#include "sd_spi.h"
#include "sd_proto.h"    /* the portable protocol core + sd_transport vtable */
#include "boards/olimex_rp2350_pico2_bb48r.h"

#define SD_SPI      OLIMEX_BB48R_SD_SPI_PORT
#define PIN_CS      OLIMEX_BB48R_SD_CS_PIN
#define PIN_SCK     OLIMEX_BB48R_SD_SCK_PIN
#define PIN_MOSI    OLIMEX_BB48R_SD_MOSI_PIN
#define PIN_MISO    OLIMEX_BB48R_SD_MISO_PIN

static sd_type_t g_type = SD_TYPE_NONE;
static uint32_t  g_clk_hz;
static uint32_t  g_sectors;
static bool      g_ok;

/* --- the real hardware transport (what sd_proto drives) ----------------- *
 * ctx is unused - there is exactly one SD volume on this board (SD_SPI). */

static uint8_t rt_xchg(void *ctx, uint8_t out)
{
    uint8_t in = 0xFF;
    (void)ctx;
    spi_write_read_blocking(SD_SPI, &out, &in, 1);
    return in;
}

static void rt_read(void *ctx, uint8_t *dst, uint32_t n)
{
    (void)ctx;
    spi_read_blocking(SD_SPI, 0xFF, dst, n);
}

static void rt_write(void *ctx, const uint8_t *src, uint32_t n)
{
    (void)ctx;
    spi_write_blocking(SD_SPI, src, n);
}

/* select=true  -> CS low (assert).
 * select=false -> CS high, then ONE trailing 0xFF clock so the card releases
 *   DO one clock after CS goes high (the classic SD-over-SPI gotcha - without
 *   this byte the next transaction can see a stale bit). */
static void rt_cs(void *ctx, bool select)
{
    (void)ctx;
    if (select)
    {
        gpio_put(PIN_CS, 0);
    }
    else
    {
        uint8_t ff = 0xFF;
        gpio_put(PIN_CS, 1);
        spi_write_blocking(SD_SPI, &ff, 1);
    }
}

static uint32_t rt_ticks_ms(void *ctx)
{
    (void)ctx;
    return to_ms_since_boot(get_absolute_time());
}

static const sd_transport g_transport = {
    rt_xchg, rt_read, rt_write, rt_cs, rt_ticks_ms, NULL
};

/* --- init --------------------------------------------------------------- */

bool sd_init(void)
{
    g_type    = SD_TYPE_NONE;
    g_ok      = false;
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

    /* Let the supply settle, then run the portable init FSM (74 idle clocks,
     * CMD0/CMD8/ACMD41/CMD58/CMD16, CSD read) over the real transport. */
    sleep_ms(1);
    if (!sd_proto_init(&g_transport, &g_type, &g_sectors))
        return false;   /* g_type already SD_TYPE_NONE on failure */

    /* Init done - wind the clock up to run speed. */
    g_clk_hz = spi_set_baudrate(SD_SPI, SD_RUN_CLK_HZ);
    g_ok = true;
    return true;
}

/* --- block I/O (delegated to the portable protocol core) ---------------- */

/* How long the card can keep everybody waiting: for sd_longest(). */
static uint32_t g_longest_read_us, g_longest_write_us;

static void longest(uint32_t *max, uint32_t t0)
{
    const uint32_t took = time_us_32() - t0;

    if (took > *max)
        *max = took;
}

void sd_longest(uint32_t *read_us, uint32_t *write_us)
{
    *read_us           = g_longest_read_us;
    *write_us          = g_longest_write_us;
    g_longest_read_us  = 0;
    g_longest_write_us = 0;
}

bool sd_read_blocks(uint8_t *dst, uint32_t sector, uint32_t count)
{
    const uint32_t t0 = time_us_32();
    bool           ok;

    if (!g_ok)
        return false;
    ok = sd_proto_read_blocks(&g_transport, g_type, dst, sector, count);
    longest(&g_longest_read_us, t0);
    return ok;
}

bool sd_write_blocks(const uint8_t *src, uint32_t sector, uint32_t count)
{
    const uint32_t t0 = time_us_32();
    bool           ok;

    if (!g_ok)
        return false;
    ok = sd_proto_write_blocks(&g_transport, g_type, src, sector, count);
    longest(&g_longest_write_us, t0);
    return ok;
}

bool sd_sync(void)
{
    if (!g_ok)
        return false;
    return sd_proto_sync(&g_transport);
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
