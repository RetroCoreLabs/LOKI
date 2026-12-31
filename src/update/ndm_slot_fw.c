/**************************************************************************
** PROGRAM SLOTS, firmware side. See ndm_slot_fw.h.                       **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/bootrom.h"
#include "pico/flash.h"
#include "boot/picobin.h"
#include "boot/picoboot_constants.h"
#include "hardware/flash.h"
#include "hardware/watchdog.h"

#include "FreeRTOS.h"
#include "task.h"

#include "ndm_slot_fw.h"
#if NDM_ENABLE_BUSSIM
#include "nd_busloop.h"
#endif

/* Long enough for the console, the SD card and the bus loop to have started,
 * and well inside the boot ROM's 16.7 s. */
#define TRIAL_MS      6000u
#define TRIAL_STACK   1024u     /* words */
#define LOCKOUT_MS     500u     /* as `config save` waits for the other core  */

/* What the boot ROM needs to rewrite a sector, and what an update needs. Never
 * both: a program on trial installs nothing. */
static uint8_t s_first[NDM_SLOT_SECTOR] __attribute__((aligned(4)));
static uint8_t s_sector[NDM_SLOT_SECTOR] __attribute__((aligned(4)));

static uint32_t s_base;         /* of the slot being written, in the flash */

/* The flash as it is, whichever slot we run from. */
static const uint8_t *flash_at(uint32_t off)
{
    return (const uint8_t *)(XIP_NOCACHE_NOALLOC_NOTRANSLATE_BASE + off);
}

static bool on_trial_now(boot_info_t *b)
{
    return rom_get_boot_info(b) && (b->tbyb_and_update_info & BOOT_TBYB_AND_UPDATE_FLAG_BUY_PENDING) != 0u;
}

void ndm_slot_get_info(ndm_slot_info *out)
{
    boot_info_t b;
    uint32_t    w[3];
    uint32_t    first, last;

    memset(out, 0, sizeof(*out));
    memset(&b, 0, sizeof(b));
    b.partition   = -1;
    out->on_trial = on_trial_now(&b);
    if (b.partition != 0 && b.partition != 1)
        return;                                 /* no table: -1 */
    if (rom_get_partition_table_info(w, 3u, PT_INFO_PARTITION_LOCATION_AND_FLAGS | PT_INFO_SINGLE_PARTITION
                                            | ((uint32_t)(1 - b.partition) << 24)) != 3)
        return;
    first = (w[1] & PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_BITS) >> PICOBIN_PARTITION_LOCATION_FIRST_SECTOR_LSB;
    last  = (w[1] & PICOBIN_PARTITION_LOCATION_LAST_SECTOR_BITS) >> PICOBIN_PARTITION_LOCATION_LAST_SECTOR_LSB;
    /* never into the table itself or the two settings sectors at the end */
    if (first < 2u || last < first || last >= PICO_FLASH_SIZE_BYTES / FLASH_SECTOR_SIZE - 2u)
        return;
    out->table       = true;
    out->running     = (uint8_t)b.partition;
    out->other_start = first * FLASH_SECTOR_SIZE;
    out->other_size  = (last - first + 1u) * FLASH_SECTOR_SIZE;
    out->other_program = ndm_slot_holds_program(flash_at(out->other_start), &out->other_refused);
}

/* ---- the trial ------------------------------------------------------------- */

typedef struct
{
    rom_connect_internal_flash_fn connect;
    rom_flash_exit_xip_fn         exit_xip;
    rom_explicit_buy_fn           buy;
    rom_flash_flush_cache_fn      flush;
    rom_reboot_fn                 reboot;
} confirm_rom;

static confirm_rom s_rom;

/* Both cores stand still. rom_explicit_buy() switches the boot ROM's watchdog
 * off and rewrites the sector with the mark, with plain serial flash commands.
 * It does not take the flash out of its fast read mode first, as the SDK's
 * flash_range_erase() does; so that is done here, or it waits for ever for a
 * flash that does not understand it.
 * From the first call on the flash cannot be read, and our PSRAM set-up is gone:
 * nothing but SRAM and ROM until the restart. A normal start then finds a
 * confirmed program, or, if that failed, the old one. */
static void __not_in_flash_func(confirm_job)(void *param)
{
    const confirm_rom *r = (const confirm_rom *)param;

    r->connect();
    r->exit_xip();
    (void)r->buy(s_first, sizeof(s_first));
    r->flush();
    (void)r->reboot(REBOOT2_FLAG_REBOOT_TYPE_NORMAL | REBOOT2_FLAG_NO_RETURN_ON_SUCCESS, 10u, 0u, 0u);
    for (;;)
        ;
}

static void trial_task(void *arg)
{
#if NDM_ENABLE_BUSSIM
    uint32_t beat;
#endif

    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(TRIAL_MS - 100u));
#if NDM_ENABLE_BUSSIM
    beat = nd_busloop_core1_heartbeat();
#endif
    vTaskDelay(pdMS_TO_TICKS(100));
#if NDM_ENABLE_BUSSIM
    if (nd_busloop_core1_heartbeat() == beat)
        vTaskDelete(NULL);                      /* core 1 stands: let the watchdog take it back */
#endif
    printf("\r\nupdate: the new program runs; confirming it, LOKI restarts once more\r\n");
    vTaskDelay(pdMS_TO_TICKS(200));
    s_rom.connect  = (rom_connect_internal_flash_fn)rom_func_lookup(ROM_FUNC_CONNECT_INTERNAL_FLASH);
    s_rom.exit_xip = (rom_flash_exit_xip_fn)rom_func_lookup(ROM_FUNC_FLASH_EXIT_XIP);
    s_rom.buy      = (rom_explicit_buy_fn)rom_func_lookup(ROM_FUNC_EXPLICIT_BUY);
    s_rom.flush    = (rom_flash_flush_cache_fn)rom_func_lookup(ROM_FUNC_FLASH_FLUSH_CACHE);
    s_rom.reboot   = (rom_reboot_fn)rom_func_lookup(ROM_FUNC_REBOOT);
    (void)flash_safe_execute(confirm_job, &s_rom, LOCKOUT_MS);
    vTaskDelete(NULL);                          /* the other core did not stop: as above */
}

void ndm_slot_trial_start(void)
{
    boot_info_t b;

    if (on_trial_now(&b))
        (void)xTaskCreate(trial_task, "trial", TRIAL_STACK, NULL, tskIDLE_PRIORITY + 1, NULL);
}

/* ---- writing --------------------------------------------------------------- */

typedef struct
{
    bool (*source)(void *ctx, uint32_t off, uint8_t *to, uint32_t n);
    bool (*go_on)(void *ctx, uint32_t done, uint32_t size);
    void *ctx;
} install_from;

typedef struct
{
    uint32_t       off;
    const uint8_t *buf;         /* NULL = erase */
} flash_job;

static void sector_job(void *param)
{
    const flash_job *j = (const flash_job *)param;

    if (j->buf == NULL)
        flash_range_erase(j->off, NDM_SLOT_SECTOR);
    else
        flash_range_program(j->off, j->buf, NDM_SLOT_SECTOR);
}

static bool op_source(void *ctx, uint32_t off, uint8_t *to, uint32_t n)
{
    const install_from *f = (const install_from *)ctx;

    return f->source(f->ctx, off, to, n);
}

static bool op_erase(void *ctx, uint32_t off)
{
    flash_job j = { s_base + off, NULL };

    (void)ctx;
    return flash_safe_execute(sector_job, &j, LOCKOUT_MS) == PICO_OK;
}

static bool op_write(void *ctx, uint32_t off, const uint8_t *buf)
{
    flash_job j = { s_base + off, buf };

    (void)ctx;
    return flash_safe_execute(sector_job, &j, LOCKOUT_MS) == PICO_OK;
}

static const uint8_t *op_at(void *ctx, uint32_t off)
{
    (void)ctx;
    return flash_at(s_base + off);
}

static bool op_progress(void *ctx, uint32_t done, uint32_t size)
{
    const install_from *f = (const install_from *)ctx;

    vTaskDelay(1);                              /* the others run between two sectors */
    return f->go_on(f->ctx, done, size);
}

ndm_slot_status ndm_slot_install(const ndm_slot_info *slot, uint32_t size, const uint8_t sha[32],
                                 bool (*source)(void *ctx, uint32_t off, uint8_t *to, uint32_t n),
                                 bool (*go_on)(void *ctx, uint32_t done, uint32_t size), void *ctx)
{
    static const ndm_slot_ops OPS = { op_source, op_erase, op_write, op_at, op_progress };
    install_from f = { source, go_on, ctx };

    s_base = slot->other_start;
    return ndm_slot_write(&OPS, &f, slot->other_size, size, sha, s_first, s_sector);
}

void ndm_slot_try(const ndm_slot_info *slot)
{
    stdio_flush();
    vTaskDelay(pdMS_TO_TICKS(200));
    (void)rom_reboot(REBOOT2_FLAG_REBOOT_TYPE_FLASH_UPDATE | REBOOT2_FLAG_NO_RETURN_ON_SUCCESS, 10u,
                     XIP_BASE + slot->other_start, 0u);
    for (;;)
        tight_loop_contents();
}
