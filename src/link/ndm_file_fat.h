/**************************************************************************
** FILES FOR THE ESP32 - the SD card end of ndm_file_srv                  **
**                                                                        **
** Its own task on core 0 with the lowest priority: everything else goes  **
** first, and it leaves the card alone while the emulated discs use it.   **
** Never on core 1, which answers the ND-100 bus.                         **
**                                                                        **
** Refused: writing, renaming or deleting an image that is attached to an **
** emulated drive, reading one that the ND can write to (it could change  **
** halfway), and touching the log file while the log runs.                **
**                                                                        **
** An upload goes to "<name>.part" and takes the name when all of it is   **
** there; the old file stays until then.                                  **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_FILE_FAT_H
#define NDM_FILE_FAT_H

#include "FreeRTOS.h"
#include "semphr.h"
#include "task.h"

#include "ndm_link_proto.h"

/** `lock`: the link's own; `link`: notified when there is something to send. */
void ndm_file_fat_start(SemaphoreHandle_t lock, TaskHandle_t link);

/* The link task, holding the lock. */
void ndm_file_fat_handle(const ndm_link_msg *m);
void ndm_file_fat_fill(ndm_link_payload *p);
void ndm_file_fat_peer_reset(void);

#endif /* NDM_FILE_FAT_H */
