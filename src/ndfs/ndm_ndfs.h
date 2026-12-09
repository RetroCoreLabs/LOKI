/**************************************************************************
** NDFS GLUE - embed norskdata-ndfs over a FAT image file                 **
**                                                                        **
** Binds the ndfs block-IO seam (ndfs_open_block) to a FAT file the user   **
** picks in DOS mode: `ndfs <file>` opens THAT image as an ND filesystem   **
** and runs a small nested sub-shell (info / dir / … / exit) that returns  **
** to the DOS prompt. ndfs reads/writes the image through its OWN FIL       **
** (write-through: f_write + f_sync per block), NOT through ndm_media - and **
** it REFUSES to open an image currently attached to a controller (eject   **
** first), so it is always the sole writer. Core 0 only, single handle      **
** (the ndfs page cache mutates even on reads - never share it).           **
**                                                                        **
** See docs/STORAGE-AND-MEDIA.md (was NDFS-MODULE.md).                                        **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_NDFS_H
#define NDM_NDFS_H

#ifdef __cplusplus
extern "C" {
#endif

#if NDM_ENABLE_NDFS

/**
 * `ndfs <file>` - open a FAT image as an NDFS filesystem and enter its
 * sub-shell. Registered in the DOS command table (you are already navigating
 * the card there). Returns to DOS when the sub-shell exits.
 */
void handle_ndfs(const char *args);

/**
 * `mkfs <fatpath> <template> [dirname]` - create a blank NDFS image on the
 * card (floppy templates only; big disks exceed the in-RAM creator). Also
 * registered in the DOS command table.
 */
void handle_mkfs(const char *args);

#endif /* NDM_ENABLE_NDFS */

#ifdef __cplusplus
}
#endif

#endif /* NDM_NDFS_H */
