/**************************************************************************
** HOST TEST - sd_csd.c: SD CSD capacity decode                          **
**                                                                       **
** The CSD v1 (SDSC) and v2 (SDHC/SDXC) capacity formulas, extracted from **
** sd_spi.c. Each vector's expected sector count is computed BY HAND below **
** (not by re-running the formula), so this is a genuine check of the      **
** bit-field extraction and the shift math, not a tautology.              **
***************************************************************************/
#include <stdint.h>
#include <string.h>

#include "td_test.h"
#include "sd_csd.h"

int main(void)
{
    uint8_t csd[16];

    /* --- CSD v2 (SDHC): capacity = (C_SIZE+1) * 1024 sectors ------------ *
     * Build C_SIZE = 0x1DFF = 7679 across csd[7]&0x3F, csd[8], csd[9].
     * Expected sectors = (7679+1)*1024 = 7,864,320  (= 4 GB / 512).       */
    memset(csd, 0, sizeof csd);
    csd[0] = 0x40;           /* structure v2: top two bits = 01 */
    csd[7] = 0x00;           /* C_SIZE[21:16] = 0 */
    csd[8] = 0x1D;           /* C_SIZE[15:8]  = 0x1D */
    csd[9] = 0xFF;           /* C_SIZE[7:0]   = 0xFF -> C_SIZE = 0x1DFF = 7679 */
    CHECK_EQ(sd_decode_capacity(csd), 7864320u, "CSD v2: 7680*1024 sectors");

    /* A second v2 vector: C_SIZE = 0x3B37 = 15159 -> (15160)*1024. */
    memset(csd, 0, sizeof csd);
    csd[0] = 0x40;
    csd[7] = 0x00; csd[8] = 0x3B; csd[9] = 0x37;   /* 0x3B37 = 15159 */
    CHECK_EQ(sd_decode_capacity(csd), 15523840u, "CSD v2: 15160*1024 sectors");

    /* A large-SDXC v2 vector that EXERCISES the high C_SIZE byte (csd[7]) - the
     * two vectors above leave it 0, so nothing pins the <<16 or the &0x3F mask.
     * csd[7]=0x42: the 0x40 bit MUST be masked off (only bits 5:0 are C_SIZE),
     * leaving 0x02 -> C_SIZE = 0x020000 = 131072. Sectors = 131073*1024. */
    memset(csd, 0, sizeof csd);
    csd[0] = 0x40;
    csd[7] = 0x42;           /* top two bits are reserved -> masked; C_SIZE[21:16]=0x02 */
    csd[8] = 0x00; csd[9] = 0x00;
    CHECK_EQ(sd_decode_capacity(csd), 134218752u,
             "CSD v2: high C_SIZE byte + 0x3F mask (131073*1024 sectors)");

    /* --- CSD v1 (SDSC): (C_SIZE+1) << (C_SIZE_MULT+2 + READ_BL_LEN - 9) - *
     * READ_BL_LEN = 10  (csd[5]&0x0F)                                       *
     * C_SIZE       = 3751 (csd[6..8] fields)                                *
     * C_SIZE_MULT  = 7   -> mult = 9                                        *
     * shift = 9 + 10 - 9 = 10; sectors = 3752 << 10 = 3,842,048.           */
    memset(csd, 0, sizeof csd);
    csd[0] = 0x00;           /* structure v1: top two bits = 00 */
    csd[5] = 0x0A;           /* READ_BL_LEN = 10 */
    csd[6] = 0x03;           /* C_SIZE[11:10] = 0b11 */
    csd[7] = 0xA9;           /* C_SIZE[9:2]   = 0xA9 */
    csd[8] = 0xC0;           /* C_SIZE[1:0]   = 0b11 -> C_SIZE = 3751 */
    csd[9] = 0x03;           /* C_SIZE_MULT[2:1] = 0b11 */
    csd[10] = 0x80;          /* C_SIZE_MULT[0]   = 1 -> C_SIZE_MULT = 7 */
    CHECK_EQ(sd_decode_capacity(csd), 3842048u, "CSD v1: 3752 << 10 sectors");

    /* CSD v1 with READ_BL_LEN = 9 (512-byte blocks): shift = mult+9-9 = mult.
     * C_SIZE = 0, C_SIZE_MULT = 0 -> mult = 2; sectors = 1 << 2 = 4. */
    memset(csd, 0, sizeof csd);
    csd[0] = 0x00;
    csd[5] = 0x09;           /* READ_BL_LEN = 9 */
    /* all C_SIZE / C_SIZE_MULT fields zero */
    CHECK_EQ(sd_decode_capacity(csd), 4u, "CSD v1: (0+1) << 2 = 4 sectors");

    TD_DONE();
}
