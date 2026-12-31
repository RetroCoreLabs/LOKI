/**************************************************************************
** PROGRAM SLOT - putting new LOKI firmware into the free half of flash   **
**                                                                        **
** The flash has two program slots, A and B (docs/COMPANION-LINK.md, "New **
** firmware for LOKI itself"). LOKI runs from one and writes the other:   **
**                                                                        **
**   1. the first sector is erased, so what was there is no program any   **
**      more;                                                             **
**   2. every other sector is written and read back;                      **
**   3. the SHA-256 of what was read from the file is compared;           **
**   4. only then the first sector is written, with the "on trial" mark   **
**      (the RP2350's try-before-you-buy flag) set in its IMAGE_DEF.      **
**                                                                        **
** The boot ROM knows a program by the IMAGE_DEF in its first sector, and **
** starts one with that mark only when asked to. So the power may go at   **
** any moment: the old program starts again.                              **
**                                                                        **
** Plain C11, no SDK; the flash is behind `ndm_slot_ops`. Tested on the   **
** PC (test_fw_update_loki.c).                                            **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_SLOT_H
#define NDM_SLOT_H

#include <stdint.h>
#include <stdbool.h>

#define NDM_SLOT_SECTOR 4096u

typedef enum
{
    NDM_SLOT_OK = 0,
    NDM_SLOT_TOO_BIG,
    NDM_SLOT_NOT_LOKI,      /* no program for this chip                       */
    NDM_SLOT_READ,          /* the file could not be read                     */
    NDM_SLOT_FLASH,         /* erase or write failed, or read back different  */
    NDM_SLOT_SUM,           /* the file is not the one in the list            */
    NDM_SLOT_STOPPED        /* progress() said so                             */
} ndm_slot_status;

/* Offsets count from the start of the slot. `buf` is one sector. */
typedef struct
{
    bool (*source)(void *ctx, uint32_t off, uint8_t *to, uint32_t n);
    bool (*erase)(void *ctx, uint32_t off);
    bool (*write)(void *ctx, uint32_t off, const uint8_t *buf);
    const uint8_t *(*at)(void *ctx, uint32_t off);      /* the flash itself   */
    bool (*progress)(void *ctx, uint32_t done, uint32_t size);  /* false: stop */
} ndm_slot_ops;

/** Where the IMAGE_TYPE flags of the IMAGE_DEF stand in a program's first
 *  sector. @return 0: this is no RP2350 Arm program. */
uint32_t ndm_slot_image_flags(const uint8_t *first);

/** Is a program there, and is it still on trial? */
bool ndm_slot_holds_program(const uint8_t *first, bool *on_trial);

/** Write a program of `size` bytes. `first` and `buf` are one sector each. */
ndm_slot_status ndm_slot_write(const ndm_slot_ops *ops, void *ctx, uint32_t slot_size, uint32_t size,
                               const uint8_t sha[32], uint8_t *first, uint8_t *buf);

#endif /* NDM_SLOT_H */
