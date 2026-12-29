/**************************************************************************
** IS THIS FILE IN USE? - one answer for everything that changes files    **
** (the `dos` shell, `ndfs`, FTP).                                        **
**                                                                        **
** An image attached to an emulated drive must not be deleted, renamed or **
** written by anybody else: the drive would go on writing into space that **
** now belongs to another file.                                           **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_IN_USE_H
#define NDM_IN_USE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* All of these: core 0, card mounted. `path` may be relative to the current
 * folder, and may be any name the file has. To act on the answer, hold
 * ndm_media_lock() from before the question until the file is changed, or the
 * image could be attached in between. */

/** Where the card keeps a file's or folder's data (first cluster).
 *  0: not there, or an empty file. */
uint32_t ndm_place_of(const char *path);

/** Is `path` the thing kept at `at`, or inside it? `path` from the top ("/"). */
bool ndm_place_inside(const char *path, uint32_t at);

/** Would renaming `from` to `to` move a folder into itself? FatFs does it when
 *  asked, and the folder and all in it can then not be reached any more. Both
 *  may be relative to the current folder, with "." and "..". */
bool ndm_into_itself(const char *from, const char *to);

/** Is an attached image this file, or inside this folder?
 *  @param surely   also find it under its other names; that reads the card, so
 *                  leave it out for every line of a long list
 *  @param writable set if a drive may write to it; may be NULL
 *  @param where    gets the drive, "floppy0"; may be NULL */
bool ndm_image_in_use(const char *path, bool surely, bool *writable, char *where, size_t wn);

/** Is this the log file while the log is running (or a folder holding it)? */
bool ndm_log_in_use(const char *path);

#endif /* NDM_IN_USE_H */
