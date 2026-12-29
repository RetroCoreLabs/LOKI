/**************************************************************************
** LOKI CONFIGURATION - firmware side: flash, SD card, console command    **
**                                                                        **
** Two copies in RAM:                                                     **
**   RUNNING = what this boot built (devices, thumbwheels, memory card).  **
**   SAVED   = what is (or will be, after `config save`) in flash.        **
** Edits change SAVED. Image changes (attach / eject / floppy swap) take  **
** effect at once AND go into SAVED; device / memory changes wait for the **
** next restart. A running SINTRAN cannot tell either way, so every       **
** change that needs a restart prints a warning.                          **
**                                                                        **
** STORAGE                                                                **
**   flash  the master copy: one 4 KB sector just below the debug         **
**          settings sector, written ONLY by `config save` (writing flash **
**          stops the QSPI bus, so LOKI cannot answer the ND for the      **
**          erase time) - and once at boot, before the bus core starts,   **
**          when the flash was empty.                                     **
**   SD     /loki.cfg, the same text, written by `config sd-save` and     **
**          read by `config sd-load`; at boot it is read only when the    **
**          flash holds no configuration.                                 **
**   first boot (neither): the factory device set, plus the images the    **
**          old /ndm.cfg and the default image names give.                **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_CONFIG_FW_H
#define NDM_CONFIG_FW_H

#include <stdbool.h>
#include "ndm_config.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NDM_CONFIG_SD_PATH "/loki.cfg"

/** Boot: load SAVED (flash, else SD, else first-boot import) and copy it to
 *  RUNNING. Core 0, before the scheduler and before core 1 starts. Needs the
 *  media layer initialised (it reads the SD card). */
void ndm_config_boot(void);

/** Boot, after the devices exist: open RUNNING's images on their units. */
void ndm_config_attach_images(void);

/** The configuration this boot runs with. */
const ndm_config *ndm_config_running(void);

/** `config ...` console command. */
void ndm_config_command(const char *args);

/** `config help [word]`: how to do something with it (ndm_config_help.c). */
void ndm_config_help(const char *word);

/** Name of help page `i`, NULL after the last. */
const char *ndm_config_help_page(unsigned i);

#ifdef __cplusplus
}
#endif

/** True if the ND-100 (or a controller of ours) is using LOKI's own ND memory now.
 *  Whoever wants to write the flash asks first: for that time nothing answers on
 *  the ND bus. Watches for one second if LOKI has such memory. Tasks only. */
bool ndm_flash_would_hurt(void);

#endif /* NDM_CONFIG_FW_H */
