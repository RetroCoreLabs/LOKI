/**************************************************************************
** SHARED FAT MOUNT - one volume, reference-counted                       **
**                                                                        **
** FatFs registers ONE FATFS object per volume. Both `dos` mode and the    **
** debug log sink want the SD card mounted, possibly at the same time, so   **
** they must NOT each call f_mount with their own FATFS (the second would   **
** re-register the volume and corrupt the first's open files). This wraps   **
** the single FATFS in a reference count: the first user mounts, the last   **
** user unmounts, and in between they coexist.                            **
**                                                                        **
** Core 0 only (FatFs + SD are core-0, under FreeRTOS). Never from core 1. **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_FS_H
#define NDM_FS_H

#include <stdbool.h>

#include "ff.h"   /* FATFS, FRESULT */

#ifdef __cplusplus
extern "C" {
#endif

/** Make the lock. Once, from main(), before anything mounts the card. */
void ndm_fs_init(void);

/**
 * Take a reference and mount the volume if this is the first one. On the first
 * reference it runs sd_init() + f_mount(); later references just bump the count.
 * @return FR_OK if the volume is mounted (already or newly), FR_NOT_READY if
 *         the card would not initialise, else the f_mount error.
 */
FRESULT ndm_fs_mount(void);

/** Drop a reference; unmount (f_unmount, flushing buffers) when it hits zero. */
void ndm_fs_unmount(void);

/** Is there a card? Looks for one (starts the card) only while nobody has it
 *  mounted: sd_init() resets the card, which spoils a block that a disc or a
 *  file transfer is reading or writing. So nobody else calls sd_init(). */
bool ndm_fs_card_present(void);

/** True while the volume is mounted (reference count > 0). */
bool ndm_fs_mounted(void);

/**
 * ERASE the whole card and make one empty FAT volume on it (exFAT from 32 GB
 * up, FAT32/FAT16 below: what PCs expect). Refused with FR_LOCKED while anybody
 * holds the volume mounted. `work` is a scratch buffer (>= 512 bytes; larger is
 * faster). Leaves the card unmounted.
 */
FRESULT ndm_fs_format(void *work, UINT len);

/** The shared FATFS (for the rare caller that inspects fs_type etc.). */
FATFS *ndm_fs_get(void);

#ifdef __cplusplus
}
#endif

#endif /* NDM_FS_H */
