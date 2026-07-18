/**************************************************************************
** PERSISTENT SETTINGS (last flash sector)                                **
**                                                                        **
** A tiny key set that survives reboot WITHOUT needing an SD card: it is    **
** stored in the last 4 KB sector of the RP2350's on-board QSPI flash       **
** (reserved, past the firmware image). A FAT copy on the SD card can       **
** mirror this later, but the flash copy is always authoritative and        **
** available even with no card inserted.                                    **
**                                                                        **
** Versioned + CRC-checked: a blank/old/corrupt sector simply reads back    **
** as "no valid settings" and the caller keeps its defaults.               **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_SETTINGS_H
#define NDM_SETTINGS_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The persisted values. Add fields at the END and bump the version in
 * ndm_settings.c; an old sector then fails the version check and defaults are
 * used (a clean, forward-only migration).
 */
typedef struct
{
    uint8_t dbg_colour;      /* debug: colour on/off               */
    uint8_t dbg_filter_on;   /* debug: filter active               */
    int16_t dbg_filter_dev;  /* debug: dev_type filter  (-1 = any) */
    int16_t dbg_filter_unit; /* debug: dev_unit filter  (-1 = any) */
    int16_t dbg_filter_msg;  /* debug: msg_type filter  (-1 = any) */
    uint8_t dbg_log_pins;    /* debug: log pin/irq change events    */
} ndm_settings;

/**
 * Load settings from flash.
 * @param out filled only on success.
 * @return true if a valid (magic+version+CRC) record was found.
 */
bool ndm_settings_load(ndm_settings *out);

/**
 * Erase+write the settings sector. Brief: disables interrupts for the flash
 * op (safe while core 1 is parked; when the core-1 bus loop is added this must
 * move to flash_safe_execute / multicore lockout). @return true on success.
 */
bool ndm_settings_save(const ndm_settings *in);

#ifdef __cplusplus
}
#endif

#endif /* NDM_SETTINGS_H */
