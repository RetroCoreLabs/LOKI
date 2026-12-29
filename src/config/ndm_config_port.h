/**************************************************************************
** LOKI CONFIGURATION - the hardware the `config` logic needs             **
**                                                                        **
** ndm_config_cmd.c holds the whole configuration logic (boot order,     **
** the `config` console command, the warnings, the flash read-back) and  **
** touches no hardware. Everything it needs from the board goes through  **
** this table: the flash sector, the SD card file, the console text and  **
** the restart.                                                          **
**                                                                        **
** The firmware's table is ndm_config_hw_port in ndm_config_fw.c (flash  **
** at XIP, flash_safe_execute, FatFs, printf, watchdog). The host test   **
** defines its own table with the same name and a fake flash and card,   **
** so the test runs the exact logic the firmware runs.                   **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_CONFIG_PORT_H
#define NDM_CONFIG_PORT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Results of the SD card calls. */
typedef enum
{
    NDM_CFG_SD_OK       = 0,
    NDM_CFG_SD_NO_CARD  = 1,   /**< no card, or it would not mount            */
    NDM_CFG_SD_NOT_FOUND = 2,  /**< the file could not be opened              */
    NDM_CFG_SD_ERROR    = 3    /**< opened, but the read or write failed      */
} ndm_cfg_sd_result;

typedef struct
{
    /** The configuration flash sector as it reads now (memory-mapped on the
     *  board). @param size gets the sector size. */
    const uint8_t *(*flash_sector)(size_t *size);

    /** Erase the sector and program `len` bytes of `rec` into it.
     *  @param booting true = the bus core is not started yet, so the write
     *         may simply lock out interrupts; false = the other core must be
     *         held off while the flash is busy.
     *  @return 0 on success, else a board error code (printed). */
    int (*flash_write)(const uint8_t *rec, size_t len, bool booting);

    /** Read up to `max` bytes of the file `path` into `buf`. */
    ndm_cfg_sd_result (*sd_read)(const char *path, uint8_t *buf, size_t max, size_t *got);

    /** Create or replace the file `path` with `len` bytes of `buf`. */
    ndm_cfg_sd_result (*sd_write)(const char *path, const uint8_t *buf, size_t len);

    /** Console text, already formatted; "\r\n" line ends. */
    void (*out)(const char *text);

    /** Restart LOKI. Does not return on the board. */
    void (*restart)(void);

    /** True if LOKI's own ND memory is being used now: the ND-100 then must not
     *  be left without answers, as it is while the flash is written. Watches for
     *  a second when there is such memory, returns at once when not. */
    bool (*ram_in_use)(void);
} ndm_config_port;

/** The board's table (ndm_config_fw.c), or the host test's own. */
extern const ndm_config_port ndm_config_hw_port;

#ifdef __cplusplus
}
#endif

#endif /* NDM_CONFIG_PORT_H */
