/**************************************************************************
** BUS HAL - the real PCB                                                **
**                                                                       **
** Implements the seam (NDDeviceCore's nd_bus_if.h) on the actual        **
** controller card: PIO + 74LVC574 latches + 74LVC245/07/14/125 level    **
** shifters + the DIN 41612 C connector into a real ND-100 backplane.    **
**                                                                       **
** This file is selected by CMake (-DNDM_HAL=card). Its sibling          **
** src/hal/rig-tang/bus_hal.c implements the SAME header for the Tang    **
** Nano 20K bring-up rig. Two files, one interface - NOT duplication:    **
** the interface is shared and only the hardware differs. Putting both   **
** behind #ifdef in one file would mean the unbuilt path never compiles, **
** so it would rot unnoticed.                                            **
**                                                                       **
** STATUS: SKELETON. Nothing here drives a bus pin yet, and it must not  **
** until t03_sniff has proven capture with all drivers disabled -        **
** HARDWARE.md (was CONTROLLER-DESIGN.md) rates bus contention *Critical*.                 **
**                                                                       **
** Blocked on two design questions that are NOT settled (see the repo    **
** README "Open issues"):                                                **
**   1. IDENT 100 ns window - CPLD (ATF1502) vs last-card-in-chain. The  **
**      design doc argues both; which is current is unknown.             **
**   2. BD drive abstraction - whether BD_DRIVE_CMD hides the 3-chunk    **
**      latch sequencing inside the PIO SM is not stated anywhere.       **
** Do not guess either one into existence here.                          **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#include "pico/stdlib.h"

/*
 * Pin map: see HARDWARE.md (was CONTROLLER-DESIGN.md) "Complete Pin Allocation". The critical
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
