/**************************************************************************
** ND INTERRUPT-LEVEL MAP - see nd_intmap.h.                              **
**                                                                        **
** Lifted VERBATIM out of nd_busloop.c (the old static int_sum/int_level); **
** nd_busloop.c now calls these. Behaviour is byte-identical - same loop    **
** over levels 10..13, same bit positions - so the on-device IRQ/PIN debug  **
** events render exactly as before; the only change is that the mapping is  **
** now proven on the host (test/host/test_intmap.c).                        **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include "nd_intmap.h"

/* Map interrupt_bits (bits 10-13) to the logger's 4-bit sum (bits 0-3). */
uint8_t nd_intmap_sum(uint16_t bits)
{
    uint8_t sum = 0;
    int lvl;
    for (lvl = 10; lvl <= 13; lvl++)
        if (bits & (uint16_t)(1u << lvl))
            sum |= (uint8_t)(1u << (lvl - 10));
    return sum;
}

/* Lowest asserted level (10-13), or 0 if none - for the IRQ event's level. */
uint8_t nd_intmap_lowest_level(uint16_t bits)
{
    int lvl;
    for (lvl = 10; lvl <= 13; lvl++)
        if (bits & (uint16_t)(1u << lvl))
            return (uint8_t)lvl;
    return 0;
}
