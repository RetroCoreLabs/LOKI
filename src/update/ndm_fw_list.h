/**************************************************************************
** FIRMWARE LIST - what a LOKI release holds                              **
**                                                                        **
** Every release has a file `firmware.txt`:                               **
**                                                                        **
**   version 0.2.0                                                        **
**   loki.bin 1337612 <SHA-256, 64 hex digits> <build>                    **
**   loki-esp.bin 923664 <SHA-256> <build>                                **
**                                                                        **
** <build> is what the program itself says it is: the git revision for    **
** LOKI, the first 8 digits of its ELF's SHA-256 for the S3. Comparing it **
** with what runs tells whether there is anything to install.             **
**                                                                        **
** The list comes over HTTPS from the project's own releases; it is not   **
** signed. The SHA-256 guards the way from there to the flash: download,  **
** link, SD card. Unknown names and lines are skipped, so that a later    **
** release may add some.                                                  **
**                                                                        **
** Plain C11, no SDK; tested on the PC (test_fw_update_loki.c).           **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_FW_LIST_H
#define NDM_FW_LIST_H

#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#define NDM_FL_VERSION_MAX  15u
#define NDM_FL_BUILD_MAX    31u
#define NDM_FL_TEXT_MAX   1024u      /* the whole file                         */

typedef struct
{
    uint32_t size;
    uint8_t  sha[32];
    char     build[NDM_FL_BUILD_MAX + 1u];
} ndm_fl_file;

/** The release's version. @return false: this is not such a list. */
bool ndm_fl_version(const char *text, char out[NDM_FL_VERSION_MAX + 1u]);

/** The line of `name`. @return false: not there, or not complete. */
bool ndm_fl_find(const char *text, const char *name, ndm_fl_file *out);

#endif /* NDM_FW_LIST_H */
