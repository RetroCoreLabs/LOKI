/**************************************************************************
** CHIP INFO - console command                                           **
**                                                                       **
** Prints what silicon and what build we are actually running on, and    **
** decodes the RP2350-E9 erratum status from the stepping.               **
**                                                                       **
** WHY THIS EXISTS: the card's fail-safe defaults are pull-DOWN          **
** resistors (the /OE_DAISY_* pass-through and the master BUS_DRIVE_OK   **
** enable - CONTROLLER-DESIGN.md lines 3657/5009/5084). RP2350-E9 makes  **
** a GPIO input with a pull-down latch at ~2.0-2.2 V instead of 0 V, so  **
** on affected silicon those defaults may NOT hold - the daisy chain     **
** could stay blocked, or bus drivers could enable before firmware is    **
** ready. There is no software mitigation (pico-sdk issue #1914, closed:  **
** "We won't be providing a software workaround in the SDK as it isn't   **
** clear what you'd do. The user can use an external resistor.").        **
** Fixed in A3/A4 silicon. So: read the stepping and SAY SO, rather than **
** assume the board is new enough.                                       **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#include <stdio.h>

#include "pico/stdlib.h"
#include "pico/unique_id.h"
#include "hardware/clocks.h"
#include "hardware/flash.h"

#include "chipinfo.h"

/*
 * rp2350_chip_version() returns the raw REVISION field of SYSINFO_CHIP_ID.
 *
 * Mapping per pico-sdk src/rp2350/pico_platform/platform.c:42 -
 *   "// 0 == A0, 1 == A1, 2 == A2"
 * so A3 -> 3, A4 -> 4.
 *
 * TRAP: the DOC COMMENT on the declaration in pico/platform.h:214 says
 * "(1 for B0/B1, 2 for B2)". That is copy-pasted from the RP2040 version and
 * is WRONG for RP2350 - RP2350 has A0..A4 steppings, there is no B0/B1/B2.
 * Trust the .c comment, not the header's.
 */
static const char *stepping_name(uint8_t rev)
{
    switch (rev)
    {
    case 0:  return "A0";
    case 1:  return "A1";
    case 2:  return "A2";
    case 3:  return "A3";
    case 4:  return "A4";
    default: return "??";  /* newer than anything known when this was written */
    }
}

/*
 * E9 is fixed in silicon from A3 onward (A3 carried the hardware fix; A4
 * added bootrom refinements on top of the same fix). Anything at or below A2
 * is affected and needs external pull-downs <= 8.2 kohm - note the card's
 * design currently specifies 10 kohm (CONTROLLER-DESIGN.md line 5117,
 * "0603 4x10K array"), which is TOO WEAK to mitigate it.
 */
static bool e9_affected(uint8_t rev)
{
    return rev <= 2;
}

void chipinfo_print(void)
{
    uint8_t rev = rp2350_chip_version();
    pico_unique_board_id_t board_id;
    char id_str[2 * PICO_UNIQUE_BOARD_ID_SIZE_BYTES + 1];

    pico_get_unique_board_id(&board_id);
    pico_get_unique_board_id_string(id_str, sizeof(id_str));

    printf("\r\n");
    printf("CHIP     RP2350%s  stepping %s  (SYSINFO_CHIP_ID revision = %u)\r\n",
           PICO_RP2350A ? "A" : "B",
           stepping_name(rev),
           (unsigned)rev);

    printf("GPIO     %u usable (bank 0)\r\n", (unsigned)NUM_BANK0_GPIOS);

    /* The whole reason this command exists. Be blunt about it. */
    if (e9_affected(rev))
    {
        printf("E9       ** PRESENT ** on %s silicon - GPIO inputs with a\r\n",
               stepping_name(rev));
        printf("         pull-down can latch at ~2.0-2.2V instead of 0V.\r\n");
        printf("         No software fix exists. The card's fail-safe\r\n");
        printf("         pull-downs MUST be <= 8.2k (design says 10k = too weak).\r\n");
    }
    else
    {
        printf("E9       fixed in silicon (A3+) - internal/external pull-downs OK\r\n");
    }

    printf("BOARD ID %s\r\n", id_str);

    /*
     * Flash size is a build-time constant from the board header, NOT probed.
     * If this board is actually a plain BB48 it has 2 MB (W25Q16) and this
     * number is a lie - the Olimex BOM shows the 16 MB part (U4, W25Q128) as
     * "NA" on the non-R variant. Printing the configured value is still
     * useful: a mismatch against the real part shows up as flash corruption.
     */
    printf("FLASH    %u MB (configured; not probed)\r\n",
           (unsigned)(PICO_FLASH_SIZE_BYTES / (1024 * 1024)));

    printf("CLOCKS   sys %lu kHz  peri %lu kHz  usb %lu kHz\r\n",
           (unsigned long)(clock_get_hz(clk_sys) / 1000),
           (unsigned long)(clock_get_hz(clk_peri) / 1000),
           (unsigned long)(clock_get_hz(clk_usb) / 1000));

    printf("SDK      %s\r\n", PICO_SDK_VERSION_STRING);
    printf("BOARD    %s\r\n", PICO_BOARD);
    printf("BUILD    %s %s\r\n", __DATE__, __TIME__);
    printf("HAL      %s\r\n", NDM_HAL_NAME);
    printf("\r\n");
}

/* Console command handler - signature matches the Command table. */
void handleChip(const char *args)
{
    (void)args;
    chipinfo_print();
}
