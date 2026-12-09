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
**     the microSD slot; the rig build does not use the Tang's SD.       **
**   - The rig is 33 wires (nd-120 rig/wiredef.json "wire_count": 33):   **
**     31 signals, all four BINT levels go through the LE_INT latch,     **
**     plus BERROR on ball 85 and /OE_INT on ball 80. The daisy OE pair  **
**     (GPIO46-47) is not wired - there is only one card in the chain.   **
**                                                                       **
** Rig-only hazards:                                                     **
**   - Clock the Tang exerciser SLOW. The rig proves SEQUENCING, not     **
**     timing: 33 dupont wires with ~3 GND returns and no ground plane   **
**     cannot carry ~7 ns edges. Timing is proven on the PCB, not here.  **
**   - Put ~220R in series on the 8 bidirectional DBUS lines. /BD_OE_BUS **
**     is all that stops Tang push-pull meeting RP2350 push-pull, and a  **
**     HAL bug there is EXPECTED during bring-up. Cheap insurance.       **
**   - LEDs: never on DBUS (2-10 mA load vs ~4-12 mA drive, and an LED   **
**     cannot show a 7 ns edge anyway - use the logic analyser). The 8   **
**     debug LEDs belong on the Pico's spare GPIO (0-1, 4-7 = Pi Pico W  **
** pins absent on the rig; GPIO2 is unused, GPIO3 is LE_INT), driven     **
** from                                                                  **
**     here as a state display: protocol phase, chunk index, DMA state.  **
**     That is the one thing a logic analyser cannot show - what the     **
**     firmware BELIEVES is happening next to what the wires are doing.  **
**                                                                       **
** Pull-ups / idle levels (checked 2026-11-30, details in                **
** docs/TANG-RIG.md (was nd120_tang20k_rig-BUILD.md)):                   **
**   - No bus line is shared on a wire: each wired-OR line is two one-   **
**     way wires (/X_IN Tang->Pico, /X_OUT Pico->Tang), one push-pull    **
**     driver each. The wired-OR happens inside the Tang.                **
**   - There is NO pull-up on any rig wire except /OE_INT (ball 80,      **
**     PULL_MODE=UP in the .cst, like the card's R11). RP2350 pads leave **
**     reset with the pull-DOWN on, so /BAPR_OUT../BREQ_OUT (GPIO41-45), **
**     /OE_IN_0..2 and /BD_OE_BUS read ASSERTED at the Tang until        **
**     nd_bus_gpio_init() runs. Fix belongs on the Tang side             **
**     (PULL_MODE=UP) or as 10k to 3.3 V on the breadboard - not here,   **
**     because this code runs too late to cover the reset window.        **
**   - POLARITY: the wires carry what the pins carry on the card. Every  **
**     *_IN wire is INVERTED by the Tang (1 = line asserted, idle 0),    **
**     every *_OUT wire is not (0 = asserted). See the block at the top  **
**     of src/hal/rp2350-card/nd_bus_pins.h.                             **
**   - ndm_bus_hal_init() has no caller yet.                             **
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
