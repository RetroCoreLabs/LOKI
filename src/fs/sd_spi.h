/**************************************************************************
** SD CARD over SPI1 - Olimex RP2350-PICO2-BB48R on-board microSD slot    **
**                                                                        **
** 1-BIT SPI MODE ONLY - THIS IS A HARDWARE LIMIT, NOT A CHOICE.          **
** Verified in Olimex's own schematic (docs/olimex/PICO2-BB48_Rev_A.      **
** kicad_sch): the board routes SD_CLK, SD_CMD and SD_DAT0 to the RP2350  **
** and nothing else. SD_DAT1/2/3 DO NOT EXIST on this module, so 4-bit    **
** SD bus mode is physically impossible however much we might want it.    **
** (Contrast: the Tang Nano 20K's own slot IS 4-bit wired, which is what  **
** nd-120's SD-FAT stack uses. Different slot, different board.)          **
**                                                                        **
** Runs on CORE 0 ONLY, under FreeRTOS. Never call this from core 1 -     **
** the bus loop has an 8 us cycle budget and an SD block read can take    **
** MILLISECONDS. Media data reaches the bus via PSRAM caching, never by   **
** a synchronous card read.                                               **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_SD_SPI_H
#define NDM_SD_SPI_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Card type, determined during init. Decides byte vs block addressing. */
typedef enum
{
    SD_TYPE_NONE = 0,
    SD_TYPE_MMC,      /**< MMC v3            - byte addressed */
    SD_TYPE_SD1,      /**< SD v1             - byte addressed */
    SD_TYPE_SD2,      /**< SD v2 (SDSC)      - byte addressed */
    SD_TYPE_SDHC      /**< SD v2 (SDHC/SDXC) - BLOCK addressed */
} sd_type_t;

/* Spec: the card must be clocked at 100-400 kHz until it leaves idle. */
#define SD_INIT_CLK_HZ      400000u
/* SD "default speed" = 25 MHz. Universally supported; ~2-3 MB/s practical
 * over 1-bit SPI. `sd speed <khz>` on the console can push higher, but that
 * is an experiment to MEASURE per card, not an assumption to bake in. */
#define SD_RUN_CLK_HZ       25000000u

/**
 * Initialise SPI1 and bring the card up (CMD0/CMD8/ACMD41/CMD58).
 * RESETS the card every time, so only ndm_fs.c calls it, while nobody has the
 * card mounted; others ask ndm_fs_card_present().
 * @return true if a card was found and initialised.
 */
bool sd_init(void);

/** The longest single read and write of the card since last asked, in us. */
void sd_longest(uint32_t *read_us, uint32_t *write_us);

/** True once sd_init() has succeeded and no error has been latched since. */
bool sd_present(void);

/** Card type, or SD_TYPE_NONE if not initialised. */
sd_type_t sd_get_type(void);

/** Human-readable card type ("SDHC/SDXC", "SDv2", ...). Never NULL. */
const char *sd_type_name(void);

/** Total capacity in 512-byte sectors (from the CSD). 0 if unknown. */
uint32_t sd_sector_count(void);

/** Current SPI clock in Hz (what was actually achieved, not requested). */
uint32_t sd_get_clk_hz(void);

/**
 * Change the run clock. The SDK picks the nearest achievable divisor, so the
 * returned value is what you really got - report that, not what was asked.
 */
uint32_t sd_set_clk_hz(uint32_t hz);

/** Read `count` 512-byte sectors starting at LBA `sector`. */
bool sd_read_blocks(uint8_t *dst, uint32_t sector, uint32_t count);

/** Write `count` 512-byte sectors starting at LBA `sector`. */
bool sd_write_blocks(const uint8_t *src, uint32_t sector, uint32_t count);

/** Flush any pending write and wait for the card to go non-busy. */
bool sd_sync(void);

#ifdef __cplusplus
}
#endif

#endif /* NDM_SD_SPI_H */
