/**************************************************************************
** LOKI CONFIGURATION - firmware side. See ndm_config_fw.h.               **
**                                                                        **
** Only the board's half lives here: the flash sector, the SD card file,  **
** the console and the restart, as the table ndm_config_hw_port           **
** (ndm_config_port.h). The logic that uses them - boot order, the        **
** `config` command, the warnings, the flash read-back - is in            **
** ndm_config_cmd.c, which the host test builds as it is.                 **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/flash.h"
#include "hardware/flash.h"
#include "hardware/sync.h"
#include "hardware/watchdog.h"

#include "FreeRTOS.h"
#include "task.h"

#include "ndm_config.h"
#include "ndm_config_fw.h"
#include "ndm_config_port.h"

#if NDM_ENABLE_BUSSIM
#include "nd_devices.h"
#endif
#if NDM_ENABLE_FAT
#include "ff.h"
#include "ndm_fs.h"
#endif

#ifndef PICO_FLASH_SIZE_BYTES
#error "PICO_FLASH_SIZE_BYTES is not defined by the board header - cannot place the config sector"
#endif

/* The sector just below the debug settings sector (ndm_settings.c uses the
 * last one). Both are far above the firmware image, and read through the
 * window that no update slot moves (see ndm_settings.c). */
#define CFG_OFFSET  (PICO_FLASH_SIZE_BYTES - 2u * FLASH_SECTOR_SIZE)

/* ---- flash ------------------------------------------------------------------- */

static const uint8_t *hw_flash_sector(size_t *size)
{
    *size = FLASH_SECTOR_SIZE;
    return (const uint8_t *)(XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE + CFG_OFFSET);
}

typedef struct
{
    const uint8_t *rec;
    size_t         len;
} flash_job;

/* Erase the sector and program the record a page at a time. Runs with the
 * other core locked out (flash_safe_execute) or before it was started. */
static void flash_write_job(void *param)
{
    const flash_job *j = (const flash_job *)param;
    static uint8_t page[FLASH_PAGE_SIZE];
    size_t off;

    flash_range_erase(CFG_OFFSET, FLASH_SECTOR_SIZE);
    for (off = 0u; off < j->len; off += FLASH_PAGE_SIZE)
    {
        size_t n = j->len - off;
        if (n > FLASH_PAGE_SIZE)
            n = FLASH_PAGE_SIZE;
        memset(page, 0xFF, sizeof(page));
        memcpy(page, &j->rec[off], n);
        flash_range_program(CFG_OFFSET + off, page, FLASH_PAGE_SIZE);
    }
}

/* @param booting true = core 1 not started, scheduler not running. */
static int hw_flash_write(const uint8_t *rec, size_t len, bool booting)
{
    flash_job j;

    j.rec = rec;
    j.len = len;
    if (booting)
    {
        uint32_t ints = save_and_disable_interrupts();
        flash_write_job(&j);
        restore_interrupts(ints);
        return PICO_OK;
    }
    return flash_safe_execute(flash_write_job, &j, 500u);
}

/* ---- SD card ------------------------------------------------------------------ */

#if NDM_ENABLE_FAT
static ndm_cfg_sd_result hw_sd_read(const char *path, uint8_t *buf, size_t max, size_t *got)
{
    FIL  f;
    UINT br = 0;
    ndm_cfg_sd_result r = NDM_CFG_SD_NOT_FOUND;

    *got = 0u;
    if (ndm_fs_mount() != FR_OK)
        return NDM_CFG_SD_NO_CARD;
    if (f_open(&f, path, FA_READ) == FR_OK)
    {
        r = NDM_CFG_SD_ERROR;
        if (f_read(&f, buf, (UINT)max, &br) == FR_OK)
        {
            *got = br;
            r = NDM_CFG_SD_OK;
        }
        f_close(&f);
    }
    ndm_fs_unmount();
    return r;
}

static ndm_cfg_sd_result hw_sd_write(const char *path, const uint8_t *buf, size_t len)
{
    FIL  f;
    UINT bw = 0;
    ndm_cfg_sd_result r = NDM_CFG_SD_ERROR;

    if (ndm_fs_mount() != FR_OK)
        return NDM_CFG_SD_NO_CARD;
    if (f_open(&f, path, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK)
    {
        if (f_write(&f, buf, (UINT)len, &bw) == FR_OK && bw == len)
            r = NDM_CFG_SD_OK;
        f_close(&f);
    }
    ndm_fs_unmount();
    return r;
}
#else
static ndm_cfg_sd_result hw_sd_read(const char *path, uint8_t *buf, size_t max, size_t *got)
{
    (void)path; (void)buf; (void)max;
    *got = 0u;
    return NDM_CFG_SD_NO_CARD;   /* this build has no SD card support */
}

static ndm_cfg_sd_result hw_sd_write(const char *path, const uint8_t *buf, size_t len)
{
    (void)path; (void)buf; (void)len;
    return NDM_CFG_SD_NO_CARD;
}
#endif

/* ---- console and restart ------------------------------------------------------- */

static void hw_out(const char *text)
{
    fputs(text, stdout);
}

static void hw_restart(void)
{
    stdio_flush();
    watchdog_reboot(0, 0, 100);
    for (;;)
        tight_loop_contents();
}

bool ndm_flash_would_hurt(void)
{
#if NDM_ENABLE_BUSSIM
    if (ndm_config_running()->mem_on)
    {
        const uint32_t before = nd_devices_ram_uses();

        vTaskDelay(pdMS_TO_TICKS(1000));
        return nd_devices_ram_uses() != before;
    }
#endif
    return false;
}

const ndm_config_port ndm_config_hw_port = {
    hw_flash_sector,
    hw_flash_write,
    hw_sd_read,
    hw_sd_write,
    hw_out,
    hw_restart,
    ndm_flash_would_hurt
};
