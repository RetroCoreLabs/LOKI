/**************************************************************************
** DOS MODE - FAT filesystem shell on the SD card                        **
**                                                                       **
** `dos` mounts the card, reports what it found, and switches the console **
** into a mode whose table is dir/cd/copy/rename/delete/type/help/exit.   **
**                                                                        **
** Built only when NDM_ENABLE_DOS=ON (which requires NDM_ENABLE_FAT).     **
** CMake selects the source; nothing here is #ifdef'd away.               **
**                                                                        **
** CORE 0 ONLY. An SD block read takes milliseconds; the bus loop on core **
** 1 has an 8 us budget. Never reachable from there.                      **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_DOS_H
#define NDM_DOS_H

#ifdef __cplusplus
extern "C" {
#endif

/** Root console command: mount the card and enter DOS mode. */
void handle_dos(const char *args);

/** Root console command: `format` shows what is on the SD card,
 *  `format ERASE` wipes it and makes an empty volume with the image folders. */
void handle_format(const char *args);

#ifdef __cplusplus
}
#endif

#endif /* NDM_DOS_H */
