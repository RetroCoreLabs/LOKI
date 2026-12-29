/**************************************************************************
** SD-over-SPI PROTOCOL CORE - portable, host-testable                    **
**                                                                        **
** The CMD0/CMD8/ACMD41/CMD58/CMD16 init state machine and the block-I/O   **
** command sequences, lifted OUT of sd_spi.c so they can run on the host    **
** with a scripted fake transport (test/host/test_sd_proto.c) - the same   **
** "extract the pure logic behind a thin seam" discipline as sd_csd.c and   **
** ndm_media_parse.c (docs/TESTING.md 7.4, item 2).                      **
**                                                                        **
** DEPENDENCY-FREE: stdint/stdbool/stddef + sd_spi.h (for sd_type_t) +      **
** sd_csd.h (capacity decode). NO pico-sdk, NO spi_ / gpio_ / time - every  **
** hardware or timing touch goes through the sd_transport vtable, so the    **
** on-device code (sd_spi.c passing the real transport) and the host test   **
** (passing a fake) run the IDENTICAL protocol bytes.                       **
**                                                                        **
** Same command order, retry counts, 1 s ACMD41/CMD1 windows and SDHC-vs-   **
** byte addressing as the old in-line sd_spi.c. New since then: every       **
** command and block carries its CRC, the card is told to check them        **
** (CMD59), and what was damaged on the way is sent again.                  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_SD_PROTO_H
#define NDM_SD_PROTO_H

#include <stdint.h>
#include <stdbool.h>

#include "sd_spi.h"   /* sd_type_t */

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The byte-level transport the protocol drives. ALL hardware and timing lives
 * behind this vtable, so everything below is pure logic:
 *   - xchg     : exchange ONE byte (MOSI out, MISO in), like a single SPI frame.
 *   - read     : clock `n` bytes IN (transmitting 0xFF), for a data block.
 *   - write    : clock `n` bytes OUT, for a data block.
 *   - cs       : chip-select. true = ASSERT (drive CS low); false = RELEASE (CS
 *                high) AND clock one extra 0xFF byte - the SD "release DO one
 *                clock after CS high" gotcha, kept inside the transport so the
 *                real and fake implementations both honour it.
 *   - ticks_ms : a free-running millisecond counter, ONLY differenced (never an
 *                absolute epoch), used to bound wait_ready / ACMD41 / CMD1.
 */
typedef struct sd_transport
{
    uint8_t  (*xchg)(void *ctx, uint8_t out);
    void     (*read)(void *ctx, uint8_t *dst, uint32_t n);
    void     (*write)(void *ctx, const uint8_t *src, uint32_t n);
    void     (*cs)(void *ctx, bool select);
    uint32_t (*ticks_ms)(void *ctx);
    void      *ctx;
} sd_transport;

/**
 * Run the init handshake: the 74-idle-clock wake-up, CMD0 (go idle), CMD8
 * (v2 probe), ACMD41/CMD1 (leave idle), CMD58 (CCS), CMD16 (block length on
 * byte-addressed cards) and the CSD capacity read. On success fills *out_type
 * and *out_sectors and returns true. CS is left RELEASED either way. The caller
 * (sd_spi.c) owns SPI clock setup before and the run-speed switch after.
 */
bool sd_proto_init(const sd_transport *t, sd_type_t *out_type,
                   uint32_t *out_sectors);

/** The longest the card has said "busy" in one go since last asked, in ms. */
uint32_t sd_proto_longest_busy(void);

/** Read `count` 512-byte sectors from LBA `sector`. `type` selects byte- vs
 *  block-addressing. CS is asserted/released internally. */
bool sd_proto_read_blocks(const sd_transport *t, sd_type_t type,
                          uint8_t *dst, uint32_t sector, uint32_t count);

/** Write `count` 512-byte sectors to LBA `sector`. */
bool sd_proto_write_blocks(const sd_transport *t, sd_type_t type,
                           const uint8_t *src, uint32_t sector, uint32_t count);

/** Commands and blocks damaged on the way so far, to or from the card. Each was
 *  tried again; three times in a row fails the read or write. */
uint32_t sd_proto_crc_errors(void);

/** Does this card check what we send? Found out at init. */
bool sd_proto_card_checks(void);

/** Flush: assert CS, wait for non-busy, release. */
bool sd_proto_sync(const sd_transport *t);

#ifdef __cplusplus
}
#endif

#endif /* NDM_SD_PROTO_H */
