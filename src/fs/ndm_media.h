/**************************************************************************
** MEDIA / IMAGE MANAGER - controller units <-> SD-card disk images       **
**                                                                        **
** The core-0 storage backend: maps each emulated controller UNIT (floppy  **
** 0-1, smd 0-4, later scsi/wd) to an image FILE on the SD card, and serves **
** byte-position block read/write against it. Reusable CORE - the `floppy`  **
** console sub-shell, the later ESP32-over-SPI handler, and the nd_storage  **
** backend for the device cores are all thin front-ends over THIS API; none **
** duplicates attach/list/block logic. See docs/STORAGE-AND-MEDIA.md     **
** (was MEDIA-MANAGER.md).                                               **
**                                                                        **
** Core 0 only (FatFs + SD are core-0). Holds one ndm_fs reference per open **
** image. Byte-position addressing matches the RetroCore C# oracle          **
** (ReadBlockFromStorage(unit, pos, byteCount)).                            **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_MEDIA_H
#define NDM_MEDIA_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Controller kinds. Folder + default image names come from a descriptor. */
typedef enum
{
    NDM_CTRL_FLOPPY = 0,   /* /floppy/FLOPPY0.IMG … , units 0-1  */
    NDM_CTRL_SMD,          /* /smd/SMD0.IMG …        , units 0-4  */
    NDM_CTRL_SCSI,         /* /scsi/SCSI0.IMG …      , units 0-6  (later) */
    NDM_CTRL_WD,           /* /wd/wd0.img …          , units 0-3  (later) */
    NDM_CTRL_COUNT
} ndm_ctrl;

#define NDM_NAME_MAX 64    /* attached filename (folder-relative)          */

/** Initialise the table (all units empty). Call once at boot. */
void ndm_media_init(void);

/* --- attachment / discovery (console + ESP32 front-ends) --------------- */

/**
 * List image files (*.img / *.IMG) in a controller's folder.
 * @param ctrl  controller.
 * @param names caller array; each entry up to NDM_NAME_MAX.
 * @param max   capacity of names.
 * @return number of images found (may exceed max, in which case names is
 *         filled to max), or -1 if the folder / card is unavailable.
 */
int ndm_media_list(ndm_ctrl ctrl, char names[][NDM_NAME_MAX], int max);

/**
 * Attach a file to a unit. `filename` is folder-relative (the controller's
 * folder is implied); a leading '/' is taken as an absolute path. Any current
 * image on the unit is replaced. Persists to /ndm.cfg. Opens read-write, or
 * read-only if the card/file will not allow writing.
 * @return true on success (the old image is left untouched on failure).
 */
bool ndm_media_attach(ndm_ctrl ctrl, uint8_t unit, const char *filename);

/** Detach + close the image on a unit. Persists. @return true if one was open. */
bool ndm_media_eject(ndm_ctrl ctrl, uint8_t unit);

/** Attached filename (folder-relative), or NULL if the unit is empty. */
const char *ndm_media_attached(ndm_ctrl ctrl, uint8_t unit);

/* --- block IO (nd_storage backend + diagnostics) ----------------------- */

bool     ndm_media_read (ndm_ctrl ctrl, uint8_t unit, uint32_t pos,
                         uint8_t *buf, uint32_t len);
bool     ndm_media_write(ndm_ctrl ctrl, uint8_t unit, uint32_t pos,
                         const uint8_t *buf, uint32_t len);
uint32_t ndm_media_size (ndm_ctrl ctrl, uint8_t unit);   /* 0 if empty       */
bool     ndm_media_present (ndm_ctrl ctrl, uint8_t unit);
bool     ndm_media_readonly(ndm_ctrl ctrl, uint8_t unit);

/** Wire the PSRAM write-through block cache to this media layer. Call once at
 *  boot after the FAT layer is up (main). Safe with no PSRAM / no card. */
void     ndm_media_cache_arm(void);

/* --- live / write lock -------------------------------------------------- *
 * A unit is "active" while the core-1 bus loop has bound it to a controller
 * that is serving a running SINTRAN. That OS may hold cached copies of the
 * image's blocks in ND memory, so writing the file underneath it (from NDFS,
 * a host copy-in, or a stray diagnostic) would silently corrupt its cache.
 * While active, ndm_media_write() and every FAT/NDFS writer must refuse.
 * Reads are always allowed. Today (no bus loop yet) `active` is never set, so
 * writes stay enabled for bring-up; the bus loop will drive set_active(). */

/** Mark/clear a unit as bound to a live controller. */
void ndm_media_set_active(ndm_ctrl ctrl, uint8_t unit, bool active);

/** True when a unit is currently live (bus-bound). */
bool ndm_media_active(ndm_ctrl ctrl, uint8_t unit);

/** True when a unit may be written: attached AND not read-only AND not live. */
bool ndm_media_writable(ndm_ctrl ctrl, uint8_t unit);

/* --- config (/ndm.cfg) ------------------------------------------------- */

/** Read /ndm.cfg and open the listed images; empty units fall back to their
 *  default image if that file exists. Safe to call with no card (no-op). */
void ndm_media_config_load(void);

/** Rewrite /ndm.cfg from the current attachments. */
void ndm_media_config_save(void);

/* --- descriptor introspection (front-ends) ----------------------------- */

const char *ndm_media_ctrl_name(ndm_ctrl ctrl);    /* "floppy", "smd", …    */
const char *ndm_media_ctrl_folder(ndm_ctrl ctrl);  /* "/floppy", …          */
uint8_t     ndm_media_ctrl_units(ndm_ctrl ctrl);    /* 2, 5, 7, 4           */

#ifdef __cplusplus
}
#endif

#endif /* NDM_MEDIA_H */
