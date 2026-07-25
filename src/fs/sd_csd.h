/**************************************************************************
** SD CSD CAPACITY DECODE - the pure bit-math from sd_spi.c's read_capacity **
**                                                                        **
** Split out so the CSD v1 (SDSC) / v2 (SDHC/SDXC) capacity formulas -     **
** classic off-by-a-shift bug territory - are host-testable WITHOUT SPI or **
** a card. Dependency-free (<stdint.h> only). Behaviour is byte-identical  **
** to the original read_capacity() branch.                                 **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef SD_CSD_H
#define SD_CSD_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Decode a 16-byte CSD register (csd[0] first, as read after CMD9) into a
 * 512-byte sector count. csd[0]>>6 == 1 selects the CSD v2 formula
 * ((C_SIZE+1) * 1024 sectors); any other structure value uses the CSD v1
 * formula ((C_SIZE+1) << (C_SIZE_MULT+2 + READ_BL_LEN - 9)), mirroring the
 * original driver. Pure: no SPI, no card access.
 */
uint32_t sd_decode_capacity(const uint8_t csd[16]);

#ifdef __cplusplus
}
#endif

#endif /* SD_CSD_H */
