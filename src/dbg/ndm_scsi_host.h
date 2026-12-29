/**************************************************************************
** ONE SCSI COMMAND THROUGH ND'S SCSI CONTROLLER, as a program on the    **
** ND-100 does it: select with ATN, IDENTIFY, command and data by DMA,    **
** status and message a byte at a time. It asks the status register       **
** instead of waiting for the interrupt. Used by `disccheck` and by the   **
** PC tests, so it knows nothing of the board.                            **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/
#ifndef NDM_SCSI_HOST_H
#define NDM_SCSI_HOST_H

#include <stdint.h>
#include <stdbool.h>

typedef struct
{
    uint32_t base;          /* the controller's first address, 0144300 */
    uint32_t cdb_at;        /* 8 words of ND memory for the command    */
    uint16_t (*read)(uint32_t address);
    void     (*write)(uint32_t address, uint16_t value);
    void     (*store)(uint32_t address, uint16_t value);    /* ND memory */
    /** Called while the controller is busy. @return false to give up. */
    bool     (*wait)(void);
} ndm_scsi_host;

/**
 * @param id     SCSI ID of the drive
 * @param cdb    the command, cdb_bytes long
 * @param at     ND memory address of the data
 * @param bytes  how much data the program expects, 0 = none
 * @param left   bytes of it that were not moved
 * @return the SCSI status byte, or -1: no drive there, a broken bus, or given up
 */
int ndm_scsi_command(const ndm_scsi_host *h, unsigned id, const uint8_t *cdb, unsigned cdb_bytes,
                     uint32_t at, uint32_t bytes, uint32_t *left);

/** How far the last command came, to say where it went wrong: how many times the
 *  card was started, and the SCSI phase, the chip's interrupt bits (0: no answer)
 *  and the card's status register after the last one. */
void ndm_scsi_command_steps(unsigned *steps, unsigned *phase, unsigned *interrupt, uint16_t *card);

#endif /* NDM_SCSI_HOST_H */
