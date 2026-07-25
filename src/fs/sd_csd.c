/**************************************************************************
** SD CSD CAPACITY DECODE - see sd_csd.h.                                 **
**                                                                        **
** Lifted verbatim from sd_spi.c read_capacity(); byte-identical.         **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include "sd_csd.h"

uint32_t sd_decode_capacity(const uint8_t csd[16])
{
    if ((csd[0] >> 6) == 1)
    {
        /* CSD v2 (SDHC/SDXC): capacity = (C_SIZE+1) * 512 KB. */
        uint32_t csize = (((uint32_t)csd[7] & 0x3F) << 16) |
                         ((uint32_t)csd[8] << 8) | csd[9];
        return (csize + 1) * 1024u;
    }
    else
    {
        /* CSD v1: capacity = (C_SIZE+1) * 2^(C_SIZE_MULT+2) * 2^READ_BL_LEN. */
        uint32_t csize = (((uint32_t)csd[6] & 0x03) << 10) |
                         ((uint32_t)csd[7] << 2) | (csd[8] >> 6);
        uint32_t mult  = ((((uint32_t)csd[9] & 0x03) << 1) | (csd[10] >> 7)) + 2;
        uint32_t blen  = csd[5] & 0x0F;
        return (csize + 1) << (mult + blen - 9);
    }
}
