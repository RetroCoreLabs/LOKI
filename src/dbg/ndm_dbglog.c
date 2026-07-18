/**************************************************************************
** BUS DEBUG LOG FILE SINK - see ndm_dbglog.h.                            **
**                                                                        **
** A lock-free SPSC byte ring (writer = debug consumer task, reader =      **
** flush task) buffers formatted log lines; a low-priority flush task      **
** drains the ring to /log.txt on the SD card in batches. The ring lives   **
** in PSRAM when the board has it (128 KB of burst headroom), else in a     **
** small SRAM fallback. Only the file handle + on/off flag are mutex-       **
** guarded (between the flush task and start/stop); the ring itself needs   **
** no lock because head is written only by the consumer and tail only by   **
** the flush task, and 32-bit index loads are atomic on the M33.           **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include "ndm_dbglog.h"

#if NDM_ENABLE_DEBUG && NDM_ENABLE_FAT

#include <string.h>

#include "pico/stdlib.h"
#include "pico/platform/sections.h"   /* __uninitialized_psram */
#include "hardware/psram.h"           /* psram_is_available / psram_check_address */

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

#include "ff.h"
#include "ndm_fs.h"

#define NDM_LOG_PATH "/log.txt"

/* Ring sizes. The PSRAM ring is large (bursts of thousands of events survive an
 * SD stall); the SRAM fallback is deliberately small so a PSRAM-less build still
 * links and runs, just with less burst headroom. Both are powers of two. */
#ifndef NDM_LOG_RING_BYTES
#define NDM_LOG_RING_BYTES      (128u * 1024u)
#endif
#ifndef NDM_LOG_RING_SRAM_BYTES
#define NDM_LOG_RING_SRAM_BYTES (8u * 1024u)
#endif

/* The PSRAM ring only exists if the board declares PSRAM (board header sets
 * PICO_PSRAM_SIZE_BYTES). Without it we run SRAM-only. */
#if defined(PICO_PSRAM_SIZE_BYTES) && (PICO_PSRAM_SIZE_BYTES > 0)
#define NDM_LOG_HAVE_PSRAM 1
static uint8_t __uninitialized_psram("ndmlog") g_ring_psram[NDM_LOG_RING_BYTES];
#else
#define NDM_LOG_HAVE_PSRAM 0
#endif

static uint8_t  g_ring_sram[NDM_LOG_RING_SRAM_BYTES];

/* Chosen ring (points at PSRAM or SRAM), decided once at init. */
static uint8_t *g_ring    = NULL;
static uint32_t g_ring_sz = 0;
static bool     g_in_psram = false;

/* SPSC indices: g_head owned by the writer (consumer task), g_tail by the
 * reader (flush task). One byte is always left free so head==tail means empty. */
static volatile uint32_t g_head = 0;
static volatile uint32_t g_tail = 0;

static volatile bool g_on      = false;   /* logging enabled (file open)      */
static bool          g_mounted = false;   /* we hold an ndm_fs reference       */
static bool          g_inited  = false;

static uint32_t g_dropped = 0;   /* lines dropped on ring-full  (writer owns) */
static uint32_t g_written = 0;   /* bytes flushed to /log.txt   (reader owns) */

static FIL              g_file;
static SemaphoreHandle_t g_lock = NULL;   /* guards g_file + g_on transitions  */
static uint8_t          g_fbuf[1024];     /* flush staging (task-owned)        */

/* --- ring helpers ------------------------------------------------------- */

/* Bytes currently queued (0 .. g_ring_sz-1). Safe to call from either side. */
static uint32_t ring_used(void)
{
    uint32_t head = g_head;
    uint32_t tail = g_tail;
    return (head - tail + g_ring_sz) % g_ring_sz;
}

/* --- writer side (debug consumer task) ---------------------------------- */

void ndm_dbglog_write(const char *line)
{
    uint32_t used, freeb, h;
    size_t   len, i;
    uint32_t need;

    if (!g_on || g_ring == NULL || line == NULL)
        return;

    used  = ring_used();
    freeb = g_ring_sz - 1u - used;      /* keep one byte free (full != empty)  */
    len   = strlen(line);
    need  = (uint32_t)len + 2u;          /* + CRLF                              */

    if (need > freeb)
    {
        g_dropped++;                     /* overrun: drop the whole line, count */
        return;
    }

    h = g_head;
    for (i = 0; i < len; i++)
    {
        g_ring[h] = (uint8_t)line[i];
        h = (h + 1u) % g_ring_sz;
    }
    g_ring[h] = '\r'; h = (h + 1u) % g_ring_sz;
    g_ring[h] = '\n'; h = (h + 1u) % g_ring_sz;

    g_head = h;                          /* publish AFTER the bytes are in      */
}

/* --- reader side (flush task) ------------------------------------------- */

/* Drain the ring to the open file. Caller holds g_lock and has verified the
 * file is open. Copies out in contiguous runs (respecting the wrap edge) so a
 * single f_write never straddles the ring boundary. */
static void drain_to_card(void)
{
    int pass;

    for (pass = 0; pass < 16; pass++)   /* bounded: don't hog the CPU forever  */
    {
        uint32_t tail = g_tail;
        uint32_t used = ring_used();
        uint32_t run;
        UINT     bw = 0;

        if (used == 0)
            break;

        run = used;
        if (run > g_ring_sz - tail)      /* stop at the wrap edge               */
            run = g_ring_sz - tail;
        if (run > sizeof g_fbuf)
            run = (uint32_t)sizeof g_fbuf;

        memcpy(g_fbuf, &g_ring[tail], run);
        if (f_write(&g_file, g_fbuf, run, &bw) != FR_OK)
            break;                       /* card error: leave data in the ring  */

        g_tail    = (tail + bw) % g_ring_sz;
        g_written += bw;

        if (bw < run)                    /* short write (disk full?): stop      */
            break;
    }

    f_sync(&g_file);                     /* one metadata flush per drain pass   */
}

static void flush_task(void *pv)
{
    (void)pv;
    for (;;)
    {
        if (g_lock != NULL && xSemaphoreTake(g_lock, portMAX_DELAY) == pdTRUE)
        {
            if (g_on)
                drain_to_card();
            xSemaphoreGive(g_lock);
        }
        vTaskDelay(pdMS_TO_TICKS(200));  /* ~5 Hz: latency vs SD wear tradeoff   */
    }
}

/* --- lifecycle ---------------------------------------------------------- */

void ndm_dbglog_init(void)
{
    if (g_inited)
        return;

#if NDM_LOG_HAVE_PSRAM
    /* Prefer the big PSRAM ring, but only after the runtime confirms PSRAM is
     * up and the array's last byte is inside the available window. */
    if (psram_is_available() &&
        psram_check_address(&g_ring_psram[NDM_LOG_RING_BYTES - 1u]))
    {
        g_ring     = g_ring_psram;
        g_ring_sz  = NDM_LOG_RING_BYTES;
        g_in_psram = true;
    }
    else
#endif
    {
        g_ring     = g_ring_sram;
        g_ring_sz  = NDM_LOG_RING_SRAM_BYTES;
        g_in_psram = false;
    }

    g_lock   = xSemaphoreCreateMutex();
    g_inited = true;

    /* Low-priority: the file sink must never outrank the console or the debug
     * consumer. It just trickles the ring out to the card. */
    xTaskCreate(flush_task, "dbglog",
                2048 / sizeof(StackType_t),
                NULL, tskIDLE_PRIORITY + 1, NULL);
}

bool ndm_dbglog_start(void)
{
    bool ok = false;

    if (g_lock == NULL)
        return false;

    xSemaphoreTake(g_lock, portMAX_DELAY);
    if (g_on)
    {
        ok = true;                       /* already logging                     */
    }
    else if (ndm_fs_mount() == FR_OK)
    {
        /* Append so a reboot mid-session keeps earlier lines. */
        if (f_open(&g_file, NDM_LOG_PATH, FA_WRITE | FA_OPEN_APPEND) == FR_OK)
        {
            g_mounted = true;
            g_head = g_tail = 0;         /* fresh ring for this session         */
            g_on   = true;
            ok     = true;
        }
        else
        {
            ndm_fs_unmount();            /* release the ref we just took         */
        }
    }
    xSemaphoreGive(g_lock);

    if (ok)
        ndm_dbglog_write("---- log session started ----");
    return ok;
}

void ndm_dbglog_stop(void)
{
    if (g_lock == NULL)
        return;

    xSemaphoreTake(g_lock, portMAX_DELAY);
    if (g_on)
    {
        g_on = false;                    /* stop the consumer adding more        */
        drain_to_card();                 /* best-effort flush of what is queued   */
        f_close(&g_file);
        if (g_mounted)
        {
            ndm_fs_unmount();
            g_mounted = false;
        }
    }
    xSemaphoreGive(g_lock);
}

bool ndm_dbglog_active(void)
{
    return g_on;
}

void ndm_dbglog_stats(uint32_t *bytes_written, uint32_t *dropped,
                      uint32_t *ring_use, uint32_t *ring_size,
                      bool *in_psram)
{
    if (bytes_written) *bytes_written = g_written;
    if (dropped)       *dropped       = g_dropped;
    if (ring_use)      *ring_use      = (g_ring_sz != 0) ? ring_used() : 0u;
    if (ring_size)     *ring_size     = g_ring_sz;
    if (in_psram)      *in_psram      = g_in_psram;
}

#else  /* !(NDM_ENABLE_DEBUG && NDM_ENABLE_FAT) */

/* Avoid an empty translation unit when the feature is compiled out. */
typedef int ndm_dbglog_translation_unit_not_empty;

#endif /* NDM_ENABLE_DEBUG && NDM_ENABLE_FAT */
