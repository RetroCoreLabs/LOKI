/**************************************************************************
** ND INTERRUPT-LEVEL MAP - portable, host-testable                       **
**                                                                        **
** Two tiny pure conversions lifted OUT of nd_busloop.c so they can run on **
** the host with no FreeRTOS / pico-sdk (docs/TESTING.md (was            **
** HOST-TESTABILITY.md)                                                  **
** roadmap item 5 - the busloop task itself is FreeRTOS-bound, but this bit **
** of it is pure logic behind the same "extract the pure function" seam as  **
** sd_proto.c / ndm_media_parse.c).                                        **
**                                                                        **
** The convention: nd_device.interrupt_bits carries "bit N = ND bus level  **
** N" for the four ND-100 program levels 10..13. The bus-debug logger wants **
** those packed down to a 4-bit sum (levels 10..13 -> bits 0..3). These two **
** helpers are the ONLY place that mapping is expressed, so a host test can **
** pin the wire format once.                                              **
**                                                                        **
** DEPENDENCY-FREE: stdint only. NO pico-sdk, NO FreeRTOS.                 **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_ND_INTMAP_H
#define NDM_ND_INTMAP_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Pack interrupt_bits (bits 10..13 = ND program levels 10..13) down to the
 * logger's 4-bit sum (bit 0 = level 10 .. bit 3 = level 13). Bits outside
 * 10..13 are ignored - only the four ND interrupt levels this card drives are
 * ever meaningful here.
 */
uint8_t nd_intmap_sum(uint16_t bits);

/**
 * The LOWEST asserted level in 10..13, or 0 if none is asserted. Lowest =
 * numerically smallest level number (level 10 wins over 13), used as the IRQ
 * event's reported level. 0 is an unambiguous "no interrupt" sentinel because
 * ND program level 0 is never an interrupt source on this bus.
 */
uint8_t nd_intmap_lowest_level(uint16_t bits);

#ifdef __cplusplus
}
#endif

#endif /* NDM_ND_INTMAP_H */
