/**************************************************************************
** PERSISTENT SETTINGS - see ndm_settings.h.                              **
**                                                                        **
** Layout: the LAST flash sector holds one ndm_settings_store record       **
** (magic | version | size | data | crc). Read via the memory-mapped XIP    **
** window; written with erase-sector + program-one-page while core 1 is      **
** held off.                                                                **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <string.h>
#include <stddef.h>

#include "pico/stdlib.h"
#include "hardware/flash.h"     /* flash_range_erase/program, FLASH_SECTOR_SIZE */
#include "pico/flash.h"         /* flash_safe_execute */

#include "ndm_settings.h"
#include "ndm_config_fw.h"      /* ndm_flash_would_hurt */

#ifndef PICO_FLASH_SIZE_BYTES
#error "PICO_FLASH_SIZE_BYTES is not defined by the board header - cannot place the settings sector"
#endif

#define NDM_SETTINGS_MAGIC   0x314D444Eu   /* 'N''D''M''1' */
#define NDM_SETTINGS_VERSION 2u             /* bumped: added dbg_log_pins */

/* Offset of the reserved sector = the very last sector of flash (past the
 * firmware image). Read through the window that shows the flash as it is: when
 * the firmware runs from an update slot, the chip moves the normal window
 * (XIP_BASE) to the start of that slot. flash_range_*() take fixed offsets. */
#define NDM_SETTINGS_OFFSET  (PICO_FLASH_SIZE_BYTES - FLASH_SECTOR_SIZE)

/* On-flash record. Kept well under one 256-byte program page. */
typedef struct
{
    uint32_t     magic;
    uint16_t     version;
    uint16_t     size;      /* sizeof(ndm_settings) - guards struct changes */
    ndm_settings data;
    uint32_t     crc;       /* crc32 of everything before this field         */
} ndm_settings_store;

/* Standard CRC-32 (poly 0xEDB88320), table-less. */
static uint32_t crc32(const uint8_t *p, size_t n)
{
    uint32_t crc = 0xFFFFFFFFu;
    size_t   i;
    int      b;
    for (i = 0; i < n; i++)
    {
        crc ^= p[i];
        for (b = 0; b < 8; b++)
            crc = (crc >> 1) ^ (0xEDB88320u & (uint32_t)(-(int32_t)(crc & 1u)));
    }
    return ~crc;
}

bool ndm_settings_load(ndm_settings *out)
{
    const ndm_settings_store *f =
        (const ndm_settings_store *)(XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE + NDM_SETTINGS_OFFSET);

    if (out == NULL)
        return false;
    if (f->magic != NDM_SETTINGS_MAGIC)
        return false;
    if (f->version != NDM_SETTINGS_VERSION)
        return false;
    if (f->size != (uint16_t)sizeof(ndm_settings))
        return false;
    if (crc32((const uint8_t *)f, offsetof(ndm_settings_store, crc)) != f->crc)
        return false;

    *out = f->data;
    return true;
}

/* Called with the other core held off (flash_safe_execute): core 1 must not touch
 * the flash or the PSRAM while the sector is erased and written. */
static void write_page(void *page)
{
    flash_range_erase(NDM_SETTINGS_OFFSET, FLASH_SECTOR_SIZE);
    flash_range_program(NDM_SETTINGS_OFFSET, (const uint8_t *)page, FLASH_PAGE_SIZE);
}

bool ndm_settings_save(const ndm_settings *in)
{
    uint8_t            page[FLASH_PAGE_SIZE];
    ndm_settings_store rec;

    if (in == NULL)
        return false;

    memset(&rec, 0, sizeof(rec));
    rec.magic   = NDM_SETTINGS_MAGIC;
    rec.version = NDM_SETTINGS_VERSION;
    rec.size    = (uint16_t)sizeof(ndm_settings);
    rec.data    = *in;
    rec.crc     = crc32((const uint8_t *)&rec, offsetof(ndm_settings_store, crc));

    /* Program a whole page; unused tail is 0xFF (erased state). */
    memset(page, 0xFF, sizeof(page));
    memcpy(page, &rec, sizeof(rec));

    if (ndm_flash_would_hurt())
        return false;
    return flash_safe_execute(write_page, page, 500u) == PICO_OK;
}
