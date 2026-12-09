/**************************************************************************
** BUS HAL - the real PCB                                                **
**                                                                       **
** The board-init half of the bus HAL for the real controller card       **
** (LOKI rev1): PIO + 74LVC574A latches + 74LVT16245B BD drivers +       **
** 74LVC14A receivers/gate drivers + DMG1012T open-drain MOSFETs +       **
** 74AHCT125 daisy pass-through + the C connector into an ND-100         **
** backplane. The real-pin bus work lives in src/bus/nd_bus_gpio.c and   **
** src/bus/nd_bus_pio.c (CMake options NDM_ENABLE_BUSGPIO/NDM_BUS_PIO).  **
**                                                                       **
** This file is selected by CMake (-DNDM_HAL=card). Its sibling          **
** src/hal/rig-tang/bus_hal.c implements the SAME header for the Tang    **
** Nano 20K bring-up rig. Two files, one interface - NOT duplication:    **
** the interface is shared and only the hardware differs. Putting both   **
** behind #ifdef in one file would mean the unbuilt path never compiles, **
** so it would rot unnoticed.                                            **
**                                                                       **
** STATUS: SKELETON. ndm_bus_hal_init() is empty and has no caller.      **
** Nothing may drive a bus pin until capture is proven with all drivers  **
** disabled - docs/ARCHITECTURE.md rates bus contention *Critical*.      **
**                                                                       **
** The two design questions this file used to wait on are settled (see   **
** docs/BUS-INTERFACE-HW.md): IDENT needs no CPLD (one PIO state machine **
** plus a pending-levels mask), and the 3-chunk BD latch sequencing is   **
** done inside the PIO program (src/bus/nd_bus_engine.pio).              **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#include "pico/stdlib.h"

/*
 * Pin map: see docs/HARDWARE.md "Complete Pin Allocation". The critical
 * constraint, restated because it is easy to destroy by accident:
 *
 *   GPIO12-19 = DBUS 0-7   } ONE contiguous 12-bit block, so a single
 *   GPIO20-23 = triggers   } `IN PINS, 12` reads data + triggers in ~7 ns.
 *
 * Moving either group across the LOW/HIGH bank boundary (GPIO31 -> GPIO32)
 * splits that into two operations and breaks the timing budget outright.
 */

void ndm_bus_hal_init(void)
{
    /* Deliberately empty. See STATUS above. */
}
