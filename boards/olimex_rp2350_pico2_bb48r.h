/**************************************************************************
** Olimex RP2350-PICO2-BB48R board definition                            **
**                                                                       **
** The pico-sdk ships no Olimex board header (checked: src/boards/       **
** include/boards/ has gen4/ilabs/pimoroni/seeed/sparkfun/... but no     **
** olimex). Modelled on pimoroni_pico_plus2_rp2350.h - the closest       **
** shipped board: also RP2350B + 16 MB flash + 8 MB PSRAM.               **
**                                                                       **
** DO NOT use PICO_BOARD=pico2 for this board. pico2.h sets              **
** PICO_RP2350A=1 (the RP2350A, only 30 GPIO) and PICO_FLASH_SIZE_BYTES  **
** = 4 MB. The BB48R is an RP2350B with 48 GPIO and 16 MB - the card's   **
** pin map reaches GPIO47, so pico2.h would silently truncate it.        **
**                                                                       **
** Sources:                                                              **
**   docs/olimex/RP2350-PICO2-BB48-user-manual.pdf                       **
**   docs/olimex/PICO2-BB48_Rev_A.kicad_sch  (one schematic covers BB48  **
**                                            and BB48R)                 **
** docs/HARDWARE.md "Pin Reservation Analysis"                           **
***************************************************************************/

#ifndef _BOARDS_OLIMEX_RP2350_PICO2_BB48R_H
#define _BOARDS_OLIMEX_RP2350_PICO2_BB48R_H

// For board detection
#define OLIMEX_RP2350_PICO2_BB48R

// pico_cmake_set PICO_PLATFORM=rp2350

/* --- Chip variant -------------------------------------------------------
 * RP2350B (QFN-80, 48 GPIO) - BOM confirms "U3 ... RP2350B(QFN-80...)".
 *
 * platform_defs.h:48 does `#if PICO_RP2350A` -> 30 GPIO when 1, 48 when 0.
 * An UNDEFINED macro also evaluates to 0 there, which is how the Pimoroni
 * header gets away with omitting it - but relying on undefined-is-zero for
 * something this load-bearing is asking for trouble. Be explicit.
 */
#define PICO_RP2350A 0

/* --- Flash --------------------------------------------------------------
 * BB48R = 16 MB (U4, W25Q128JVSIQ).
 *
 * CAUTION: the Olimex OSHW repo's PICO2-BB48_Rev_A_BOM.csv is the BASE BB48,
 * not the BB48R - it fits U1 (W25Q16, 2 MB) and marks U4 (W25Q128, 16 MB),
 * U5 (APS6404L, 8 MB PSRAM) and R19-R23 (SD pull-ups) as "NA" = not
 * assembled. One schematic, two variants, and no BB48R BOM is published.
 * If a board ever reports 2 MB here, it is a plain BB48, not an R.
 */
// pico_cmake_set_default PICO_FLASH_SIZE_BYTES = (16 * 1024 * 1024)
#ifndef PICO_FLASH_SIZE_BYTES
#define PICO_FLASH_SIZE_BYTES (16 * 1024 * 1024)
#endif

/* --- On-board LED -------------------------------------------------------
 * GPIO25 "User_Led" per the BB48R user manual. Same pin as pico2/Pimoroni.
 */
#ifndef PICO_DEFAULT_LED_PIN
#define PICO_DEFAULT_LED_PIN 25
#endif

/* --- PSRAM --------------------------------------------------------------
 * 8 MB QSPI PSRAM (U5, APS6404L-3SQR-SN), chip select on GPIO8.
 *
 * VERIFIED (schematic PICO2-BB48_Rev_A.kicad_sch, 18-JUL-2026): the RP2350
 * pin GPIO8's alternate function is QMI_CS1n (the QSPI Memory Interface's
 * second chip-select - flash is CS0, PSRAM is CS1). The board's Main-BUS
 * alias lists "GPIO8\QMI_CS1n", and the PSRAM sheet (U5 = APS6404L) carries
 * that net. So CS = GPIO8. This matches pico-sdk's identical Pimoroni Pico
 * Plus 2 board (same RP2350B + 8 MB APS6404), which enables PSRAM by defining
 * BOTH PICO_PSRAM_CS_PIN and PICO_PSRAM_SIZE_BYTES - done below.
 */
#define OLIMEX_BB48R_PSRAM_CS_PIN 8

/* Enable the SDK's PSRAM support (hardware_psram, pico-sdk >= 2.3.0). #ifndef
 * so a build can still override from the command line. */
#ifndef PICO_PSRAM_CS_PIN
#define PICO_PSRAM_CS_PIN OLIMEX_BB48R_PSRAM_CS_PIN
#endif
#ifndef PICO_PSRAM_SIZE_BYTES
#define PICO_PSRAM_SIZE_BYTES (8 * 1024 * 1024)
#endif

/* --- microSD (on-board slot, SPI1) --------------------------------------
 * From the verified pin reservation table (docs/HARDWARE.md):
 *   GPIO9  SPI1_CSn   / SD CS
 *   GPIO10 SPI1_SCK   / SD_CLK
 *   GPIO11 SPI1_TX    / SD_CMD  (MOSI)
 *   GPIO24 SPI1_RX    / SD_DAT0 (MISO)
 *
 * CAUTION: docs/STORAGE-AND-MEDIA.md ("SD Card Support") claims 10k pull-ups
 * R19-R23 are "already populated" on the BB48R. The only BOM published says NA (not assembled)
 * - but that BOM is the non-R variant, so this is UNVERIFIED either way.
 * Check the actual board before relying on internal-pull-free SD operation.
 */
#define OLIMEX_BB48R_SD_SPI_PORT   spi1
#define OLIMEX_BB48R_SD_CS_PIN     9
#define OLIMEX_BB48R_SD_SCK_PIN    10
#define OLIMEX_BB48R_SD_MOSI_PIN   11
#define OLIMEX_BB48R_SD_MISO_PIN   24

/* --- Reserved GPIO ------------------------------------------------------
 * 6 of 48 are consumed by the module itself: 8 (PSRAM CS), 9/10/11/24 (SD),
 * 25 (LED). This fragments the LOW bank and is WHY the card cannot have a
 * 24-bit contiguous BD bus - see docs/HARDWARE.md "Critical Finding".
 * USB, RESET, BOOTSEL and the QSPI flash use dedicated pins: zero GPIO cost.
 */
#define OLIMEX_BB48R_RESERVED_GPIO_MASK \
    ((1u << 8) | (1u << 9) | (1u << 10) | (1u << 11) | (1u << 24) | (1u << 25))

/* --- UART ---------------------------------------------------------------
 * The console runs over USB CDC, not UART - GPIO0/1 carry the Pi Pico W
 * INT lines on the card. Default the UART off so nothing claims those pins.
 */
#ifndef PICO_DEFAULT_UART
#define PICO_DEFAULT_UART 0
#endif
#ifndef PICO_DEFAULT_UART_TX_PIN
#define PICO_DEFAULT_UART_TX_PIN 0
#endif
#ifndef PICO_DEFAULT_UART_RX_PIN
#define PICO_DEFAULT_UART_RX_PIN 1
#endif

/* --- Silicon stepping ---------------------------------------------------
 * MEASURED 17-JUL-2026 on the bench BB48R (board id 8C15A713EC7AED4E):
 *   SYSINFO_CHIP_ID revision = 2  ->  stepping A2  ->  RP2350-E9 IS PRESENT.
 *
 * The board was NEWLY BOUGHT. "New" therefore does NOT imply A3/A4 - Olimex
 * is shipping A2 stock. DESIGN FOR A2; do not gamble the BOM on stepping.
 *
 * E9: a GPIO input with a pull-down can latch at ~2.0-2.2 V instead of 0 V.
 * No software workaround exists - pico-sdk issue #1914 was closed with "We
 * won't be providing a software workaround in the SDK as it isn't clear what
 * you'd do. The user can use an external resistor." Fixed only in A3/A4.
 * Mitigation: external pull-downs <= 8.2k. The old controller design had 10k
 * on the fail-safe pull-downs - too weak. DONE in LOKI rev1: every pull-down on
 * an RP2350 safety line is 4.7k (R1/R2 /OE_DAISY_*, R4-R6 LE_OUT_0..2;
 * checked in the rev1 netlist). R10 on LE_INT was removed 2026-12-15: the
 * module's own 2.2k pull-up on GPIO3 outvoted it. Pull-UPS are unaffected;
 * E9 is pull-down only.
 *
 * PICO_RP2350_A2_SUPPORTED below is NOT the E9 mitigation - it gates the
 * bootrom workaround for erratum E3 (the activity-LED bug in
 * rom_reset_usb_boot). Conflating the two is a common, expensive misreading.
 *
 * `chip` on the console prints the stepping and decodes E9 status live.
 */
#ifndef PICO_RP2350_A2_SUPPORTED
#define PICO_RP2350_A2_SUPPORTED 1
#endif

#endif /* _BOARDS_OLIMEX_RP2350_PICO2_BB48R_H */
