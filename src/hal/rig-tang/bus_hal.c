/**************************************************************************
** BUS HAL - Tang Nano 20K bring-up rig                                  **
**                                                                       **
** Implements the same seam as src/hal/rp2350-card/bus_hal.c, but wired  **
** straight to a Tang Nano 20K over dupont jumpers: 3.3V both sides, NO  **
** level shifters, NO external latches (the latch function lives in Tang **
** fabric instead of 74LVC574s).                                         **
**                                                                       **
** Selected by CMake (-DNDM_HAL=rig).                                    **
**                                                                       **
** THE PIN MAP IS IDENTICAL TO THE PCB's - that is the entire point.     **
** The RP2350 cannot do a 24-bit contiguous BD bus anyway (GPIO8-11 and  **
** 24-25 are board-reserved, fragmenting the LOW bank), so the card is   **
** already 8-bit chunked. The rig's "narrow bus" is not a compromise; it **
** is the real architecture, exercised with the real chunk sequencing.   **
**                                                                       **
** Rig facts (verified, do not re-derive):                               **
**   - Tang headers are LVCMOS33 on every bank -> no shifters needed.    **
**   - Sipeed datasheet V1.3 p7: "2x20P 2.54mm DIP Pin Headers with 34   **
**     free IOs". sd_dat1(85)/sd_dat2(80) are header pins shared with    **
**     the microSD slot -> unusable if SD is in use. 34 - 2 = 32 usable, **
**     and the trimmed rig needs exactly 32. ZERO margin.                **
**   - Trimmed: /BINT12 /BINT13 (GPIO2-3) and the daisy OE pair          **
**     (GPIO46-47) are not wired - the demo core uses level 11 and there **
**     is only one card in the chain.                                    **
**                                                                       **
** Rig-only hazards:                                                     **
**   - Clock the Tang exerciser SLOW. The rig proves SEQUENCING, not     **
**     timing: 32 dupont wires with ~3 GND returns and no ground plane   **
**     cannot carry ~7 ns edges. Timing is proven on the PCB, not here.  **
**   - Put ~220R in series on the 8 bidirectional DBUS lines. /BD_OE_BUS **
**     is all that stops Tang push-pull meeting RP2350 push-pull, and a  **
**     HAL bug there is EXPECTED during bring-up. Cheap insurance.       **
**   - LEDs: never on DBUS (2-10 mA load vs ~4-12 mA drive, and an LED   **
**     cannot show a 7 ns edge anyway - use the logic analyser). The 8   **
**     debug LEDs belong on the Pico's spare GPIO (0-1, 4-7 = Pi Pico W  **
**     pins absent on the rig; 2-3 = the trimmed BINTs), driven from     **
**     here as a state display: protocol phase, chunk index, DMA state.  **
**     That is the one thing a logic analyser cannot show - what the     **
**     firmware BELIEVES is happening next to what the wires are doing.  **
**                                                                       **
** STATUS: SKELETON.                                                     **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#include "pico/stdlib.h"

void ndm_bus_hal_init(void)
{
    /* Deliberately empty. See STATUS above. */
}
