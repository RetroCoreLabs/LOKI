/**************************************************************************
** FLOPPY IMAGE SUB-SHELL - console front-end over ndm_media              **
**                                                                        **
** `floppy` enters a mode (like `dos`/`debug`) to hot-swap floppy images:  **
** list the *.img files in /floppy, see what is attached to floppy 0/1,    **
** attach one (by list index or filename), eject, and hexdump a block. All  **
** the real work is in ndm_media - this is a thin front-end, so the later   **
** ESP32-over-SPI swap uses the SAME api. See docs/STORAGE-AND-MEDIA.md  **
** (was MEDIA-MANAGER.md).                                               **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_FLOPPY_CMD_H
#define NDM_FLOPPY_CMD_H

#ifdef __cplusplus
extern "C" {
#endif

/** `floppy` root command handler - enters the floppy sub-shell. */
void handle_floppy(const char *args);

#ifdef __cplusplus
}
#endif

#endif /* NDM_FLOPPY_CMD_H */
