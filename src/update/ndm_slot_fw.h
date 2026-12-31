/**************************************************************************
** PROGRAM SLOTS - the firmware's side: the boot ROM and the flash        **
**                                                                        **
** The slot table is loaded once over USB (docs/COMPANION-LINK.md, "New   **
** firmware for LOKI itself"). Without one LOKI runs from the start of    **
** the flash as before, and only USB can replace it.                      **
**                                                                        **
** Core 0 tasks. Every flash write stops both cores for up to some tens   **
** of milliseconds: nothing answers on the ND bus meanwhile.              **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_SLOT_FW_H
#define NDM_SLOT_FW_H

#include <stdbool.h>
#include <stdint.h>

#include "ndm_slot.h"

typedef struct
{
    bool     table;             /* the flash has two slots, and we run from one */
    uint8_t  running;           /* 0 = A, 1 = B                                 */
    bool     on_trial;          /* this program is not confirmed yet            */
    bool     other_program;     /* the other slot holds one                     */
    bool     other_refused;     /* ... that was tried and did not last          */
    uint32_t other_start;       /* offset in the flash                          */
    uint32_t other_size;
} ndm_slot_info;

void ndm_slot_get_info(ndm_slot_info *out);

/** From main(), before the scheduler. If this start is a new program's trial:
 *  confirm it once LOKI has run for some seconds with both cores alive, and
 *  restart. If it does not come that far, the boot ROM's watchdog (16.7 s) or
 *  the crash handler restarts LOKI, and the old program is back. */
void ndm_slot_trial_start(void);

/** Write `size` bytes from `source` into the other slot. `go_on` is asked
 *  before every sector. */
ndm_slot_status ndm_slot_install(const ndm_slot_info *slot, uint32_t size, const uint8_t sha[32],
                                 bool (*source)(void *ctx, uint32_t off, uint8_t *to, uint32_t n),
                                 bool (*go_on)(void *ctx, uint32_t done, uint32_t size), void *ctx);

/** Restart into the program just written, on trial. Does not return. */
void ndm_slot_try(const ndm_slot_info *slot);

#endif /* NDM_SLOT_FW_H */
