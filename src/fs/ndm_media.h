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

/** Media slots: one per disc controller INSTANCE (kind + thumbwheel), so
 *  two floppy controllers have their own images. The first four are the
 *  thumbwheel-0 controllers and keep their old numbers; the rest follow.
 *  Folder + default image names come from a descriptor. Unit counts are what
 *  the NDDeviceCore controller selects (floppy 2 select bits = 4 drives,
 *  ND_SMD_MAX_UNITS 4, ND_WD_MAX_UNITS 2). */
typedef enum
{
    NDM_CTRL_FLOPPY = 0,   /* floppy tw 0: /floppy/FLOPPY0.IMG …, units 0-3 */
    NDM_CTRL_SMD,          /* smd tw 0:    /smd/SMD0.IMG …,       units 0-3 */
    NDM_CTRL_SCSI,         /* /scsi/SCSI0.IMG …,      units 0-6 = SCSI IDs  */
    NDM_CTRL_WD,           /* winchester tw 0: /wd/wd0.img …,     units 0-1 */
    NDM_CTRL_FLOPPY_TW1,   /* floppy tw 1 (images by name only, no defaults) */
    NDM_CTRL_SMD_TW1,
    NDM_CTRL_SMD_TW2,
    NDM_CTRL_SMD_TW3,
    NDM_CTRL_WD_TW1,
    NDM_CTRL_SCSI_TW1,
    NDM_CTRL_SCSI_TW2,
    NDM_CTRL_SCSI_TW3,
    NDM_CTRL_COUNT
} ndm_ctrl;

/** Slot of the controller kind ("floppy", "smd", "winchester"/"wd", "scsi")
 *  at thumbwheel tw, or -1. */
int ndm_media_slot(const char *kind, uint8_t tw);

/** Thumbwheel of a slot. */
uint8_t ndm_media_ctrl_tw(ndm_ctrl ctrl);

/** How many images may be open at once over all slots (each open image
 *  holds a FatFs file object with its 512-byte buffer). */
#define NDM_MEDIA_OPEN_MAX 12

/** Called after every attach or eject (name NULL = ejected), so the
 *  configuration can record it. */
typedef void (*ndm_media_change_fn)(ndm_ctrl ctrl, uint8_t unit, const char *name);
void ndm_media_set_change_hook(ndm_media_change_fn fn);

#define NDM_NAME_MAX 64    /* attached filename (folder-relative)          */

/** Initialise the table (all units empty). Call once at boot. */
void ndm_media_init(void);

/* --- the media lock (core 0 tasks only, never core 1) -------------------- *
 * The disc service task (block I/O for the controllers) and the console task
 * (attach, eject, floppy swap, diagnostics) both use the open image files.
 * One recursive lock makes each of these whole: a seek + read/write pair, an
 * attach or eject (with its block-cache flush), and the service's block-cache
 * call around a read (so data read from an image just swapped out cannot be
 * cached after the swap flushed it). attach/eject/read/write take it
 * themselves; the service takes it around ndm_bcache_read/write. No-op
 * before the scheduler runs (boot is single-threaded). */
void ndm_media_lock(void);
void ndm_media_unlock(void);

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
 * image on the unit is replaced. Reported to the change hook (the
 * configuration; saved to flash by `config save`). Opens read-write, or
 * read-only if the card/file will not allow writing.
 * @return true on success (the old image is left untouched on failure).
 */
bool ndm_media_attach(ndm_ctrl ctrl, uint8_t unit, const char *filename);

/**
 * Is this file in another drive already? One file in two drives would be
 * destroyed: each writes without knowing of the other, and FatFs does not look
 * (FF_FS_LOCK 0). ndm_media_attach() refuses it; a command asks here first, to
 * name the drive.
 * @param where gets that drive in words, "floppy controller 0, drive 1".
 */
bool ndm_media_elsewhere(ndm_ctrl ctrl, uint8_t unit, const char *filename, char *where, size_t n);

/** Detach + close the image on a unit. Reported to the change hook.
 *  @return true if one was open. */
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
/** The three above in one lookup. The disc controllers ask it for every command
 *  and every status read, inside the answer to the ND-100, where three calls
 *  took 1 us. Any pointer may be NULL. */
void     ndm_media_info(ndm_ctrl ctrl, uint8_t unit,
                        uint32_t *size, bool *readonly, bool *present);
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
 *  default image if that file exists. Safe to call with no card (no-op).
 *  Since the saved configuration (src/config) holds the images, this is only
 *  used by `config` to import an old card that has no configuration yet. */
void ndm_media_config_load(void);

/** Rewrite /ndm.cfg from the current attachments (old format). */
void ndm_media_config_save(void);

/** Open the default image (<folder>/<PREFIX><unit><ext>) on every empty
 *  unit of the thumbwheel-0 slots where that file exists. */
void ndm_media_apply_defaults(void);

/** Open an image without reporting it to the change hook (used when the
 *  configuration itself is being applied at boot). */
bool ndm_media_attach_quiet(ndm_ctrl ctrl, uint8_t unit, const char *filename);

/* --- descriptor introspection (front-ends) ----------------------------- */

const char *ndm_media_ctrl_name(ndm_ctrl ctrl);    /* "floppy", "smd", …    */
const char *ndm_media_ctrl_folder(ndm_ctrl ctrl);  /* "/floppy", …          */
uint8_t     ndm_media_ctrl_units(ndm_ctrl ctrl);    /* 4, 4, 7, 2, ...      */

#ifdef __cplusplus
}
#endif

#endif /* NDM_MEDIA_H */
