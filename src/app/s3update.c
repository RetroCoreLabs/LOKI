/**************************************************************************
** `link` console command. See s3update.h.                                **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <stdint.h>
#include <stdbool.h>

#include "FreeRTOS.h"
#include "task.h"

#include "s3update.h"
#include "ndm_link_spi.h"
#include "ndm_fw_update.h"
#if NDM_ENABLE_BUSSIM
#include "nd_devices.h"
#endif
#if NDM_ENABLE_FAT
#include "ff.h"
#include "ndm_fs.h"
#endif

#define S3_FILE_DEFAULT   "/loki-esp.bin"
#define S3_STALL_MS       20000u   /* no progress for this long: give up          */
#define S3_BACK_MS        90000u   /* the S3's trial is 60 s, then it goes back   */

/* An ESP32-S3 program file: 24-byte header, 8-byte segment header, then the
 * ESP-IDF description. Offsets in the file. */
#define S3_HEAD           0xB4u
#define S3_OFF_MAGIC      0x00u    /* 0xE9                                        */
#define S3_OFF_CHIP       0x0Cu    /* u16, 9 = ESP32-S3                           */
#define S3_OFF_DESC       0x20u    /* u32 0xABCD5432                              */
#define S3_OFF_ELF_SHA    0xB0u    /* its first 4 bytes are the build id in HELLO */

/* Where the new program comes from. */
typedef struct
{
    const uint8_t *mem;            /* packed image, or NULL = the open file       */
    uint32_t       size;
#if NDM_ENABLE_FAT
    FIL            fil;
#endif
} s3_source;

static s3_source s_src;
static uint8_t   s_buf[NDM_FW_CHUNK];   /* one piece; the link reads from it      */

#if NDM_ESP_IMAGE_PACKED
extern const uint8_t s3_image_start[];
extern const uint8_t s3_image_end[];
#endif

static bool source_read(uint32_t off, uint8_t *to, uint32_t n)
{
    if (s_src.mem != NULL)
    {
        memcpy(to, &s_src.mem[off], n);
        return true;
    }
#if NDM_ENABLE_FAT
    {
        UINT got = 0;

        return f_lseek(&s_src.fil, off) == FR_OK && f_read(&s_src.fil, to, n, &got) == FR_OK && got == n;
    }
#else
    return false;
#endif
}

/* Is this an ESP32-S3 program? Fills `id` with its build id. */
static bool head_ok(const uint8_t *h, char id[9])
{
    if (h[S3_OFF_MAGIC] != 0xE9u || h[S3_OFF_CHIP] != 9u || h[S3_OFF_CHIP + 1u] != 0u
        || h[S3_OFF_DESC] != 0x32u || h[S3_OFF_DESC + 1u] != 0x54u
        || h[S3_OFF_DESC + 2u] != 0xCDu || h[S3_OFF_DESC + 3u] != 0xABu)
    {
        return false;
    }
    snprintf(id, 9, "%02x%02x%02x%02x", h[S3_OFF_ELF_SHA], h[S3_OFF_ELF_SHA + 1u],
             h[S3_OFF_ELF_SHA + 2u], h[S3_OFF_ELF_SHA + 3u]);
    return true;
}

/* "Up" only says that the S3 once said hello: a stopped S3 cannot take that
 * back. So ask now, and see whether anything comes back. */
static bool s3_answers(void)
{
    static const uint8_t cookie[4] = { 'L', 'O', 'K', 'I' };
    ndm_link_status st;
    uint32_t before;
    unsigned i;

    ndm_link_get_status(&st);
    if (!st.up)
        return false;
    before = st.proto.rx_data;
    if (!ndm_link_send(NDM_LINK_MSG_PING, 1u, cookie, sizeof(cookie)))
        return false;
    for (i = 0u; i < 50u; i++)
    {
        vTaskDelay(pdMS_TO_TICKS(10));
        ndm_link_get_status(&st);
        if (st.proto.rx_data != before)
            return true;
    }
    return false;
}

bool s3_runs(const char *id)
{
    ndm_link_status st;

    ndm_link_get_status(&st);
    return st.up && strstr(st.peer_build, id) != NULL;
}

static const char *why(uint8_t status)
{
    switch (status)
    {
    case NDM_FW_BAD_SIZE:  return "the file is too large for the S3";
    case NDM_FW_FLASH:     return "the S3 could not write its flash";
    case NDM_FW_BAD_CRC:   return "the S3 did not get the same bytes";
    case NDM_FW_BAD_IMAGE: return "the S3 checked the program and refused it";
    case NDM_FW_SEQUENCE:  return "the two ends lost step";
    case NDM_FW_LINK_LOST: return "the S3 restarted in the middle";
    case NDM_FW_CANCELLED: return "no progress";
    default:               return "unknown reason";
    }
}

/* Send s_src and wait until the S3 is back. @return true if it runs s_src. */
static bool update(void)
{
    char       id[9];
    ndm_fw_tx  t;
    uint32_t   off, n, crc = 0u, last_off = UINT32_MAX;
    unsigned   shown = 0u;
    TickType_t moved, t0;

    if (s_src.size < S3_HEAD || !source_read(0u, s_buf, S3_HEAD) || !head_ok(s_buf, id))
    {
        printf("link: that is not an ESP32-S3 program; nothing sent\r\n");
        return false;
    }
    if (!s3_answers())
    {
        printf("link: the S3 does not answer. Try link reset. It must run a LOKI program to be\r\n"
               "  updated here; an empty or foreign S3 is loaded over its own USB.\r\n");
        return false;
    }
    if (s3_runs(id))
    {
        printf("link: the S3 already runs build %s; nothing to do\r\n", id);
        return true;
    }
    for (off = 0u; off < s_src.size; off += n)
    {
        n = s_src.size - off;
        if (n > sizeof(s_buf))
            n = sizeof(s_buf);
        if (!source_read(off, s_buf, n))
        {
            printf("link: read error at %lu; nothing sent\r\n", (unsigned long)off);
            return false;
        }
        crc = ndm_link_crc32_add(crc, s_buf, n);
    }
    if (!ndm_link_fw_begin(s_src.size, crc))
    {
        printf("link: an update is already running\r\n");
        return false;
    }
    printf("link: sending build %s, %lu bytes. Leave the power on.\r\n", id, (unsigned long)s_src.size);
    t0 = moved = xTaskGetTickCount();
    for (;;)
    {
        ndm_link_fw_get(&t);
        if (t.state != NDM_FW_TX_RUNNING)
            break;
        if (ndm_fw_tx_needs(&t, &off, &n))
        {
            if (!source_read(off, s_buf, n) || !ndm_link_fw_supply(off, s_buf, n))
            {
                printf("\r\nlink: read error at %lu\r\n", (unsigned long)off);
                ndm_link_fw_cancel();
                continue;
            }
            if (off != last_off)
            {
                last_off = off;
                moved    = xTaskGetTickCount();
            }
            while (shown < 10u && off >= s_src.size / 10u * (shown + 1u))
            {
                shown++;
                printf("  %u%%\r\n", shown * 10u);
            }
        }
        else if (xTaskGetTickCount() - moved > pdMS_TO_TICKS(S3_STALL_MS))
        {
            ndm_link_fw_cancel();
        }
        vTaskDelay(1);
    }
    if (t.status != NDM_FW_OK)
    {
        printf("link: update FAILED: %s. The S3 keeps its old program.\r\n", why(t.status));
        return false;
    }
    printf("link: all sent and checked in %lu ms; the S3 restarts\r\n",
           (unsigned long)((xTaskGetTickCount() - t0) * portTICK_PERIOD_MS));

    /* Its old session still counts as up until the S3 has gone down. */
    t0 = xTaskGetTickCount();
    while (xTaskGetTickCount() - t0 < pdMS_TO_TICKS(S3_BACK_MS))
    {
        ndm_link_status st;

        if (s3_runs(id))
        {
            printf("link: DONE, the S3 runs build %s\r\n", id);
            return true;
        }
        ndm_link_get_status(&st);
        if (st.up && st.proto.peer_resets != 0u && xTaskGetTickCount() - t0 > pdMS_TO_TICKS(15000))
        {
            printf("link: the S3 is back on its OLD program (%s)\r\n", st.peer_build);
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    printf("link: the S3 did not come back; look at it over its own USB\r\n");
    return false;
}

static void update_packed(void)
{
#if NDM_ESP_IMAGE_PACKED
    s_src.mem  = s3_image_start;
    s_src.size = (uint32_t)(s3_image_end - s3_image_start);
    (void)update();
#else
    printf("link: no S3 firmware is packed in this build (CMake NDM_ESP_IMAGE);\r\n"
           "  use: link update sd [file]\r\n");
#endif
}

bool s3_update_file(const char *path)
{
#if NDM_ENABLE_FAT
    bool ok = false;

    if (ndm_fs_mount() != FR_OK)
    {
        printf("link: no SD card\r\n");
        return false;
    }
    if (f_open(&s_src.fil, path, FA_READ) != FR_OK)
    {
        printf("link: cannot open %s\r\n", path);
    }
    else
    {
        s_src.mem  = NULL;
        s_src.size = (uint32_t)f_size(&s_src.fil);
        ok = update();
        f_close(&s_src.fil);
    }
    ndm_fs_unmount();
    return ok;
#else
    (void)path;
    printf("link: this build has no SD card support\r\n");
    return false;
#endif
}

#if NDM_ENABLE_BUSSIM && NDM_ENABLE_FAT
/* One line per HDLC controller: its route on the S3 and the frames each way. */
static void show_hdlc(void)
{
    static const char *const ROUTE[] = { "off", "listens", "dials out" };
    uint8_t ch;

    for (ch = 0u; ch < NDM_HDLC_CHANNELS; ch++)
    {
        const nd_hdlc   *h = nd_devices_hdlc(ch);
        ndm_link_hdlc_ch c;

        if (h == NULL)
            continue;
        ndm_link_hdlc_get(ch, &c);
        printf("HDLC %u    IOX %05lo   %s (%s)   frames out %lu   in %lu   lost %lu\r\n",
               (unsigned)ch, (unsigned long)h->base.start_address,
               c.up ? "connected" : "not connected", ROUTE[(c.route < 3u) ? c.route : 0u],
               (unsigned long)c.stats.to_esp, (unsigned long)c.stats.from_esp,
               (unsigned long)(c.stats.dropped_down + c.stats.too_long + c.stats.aborted +
                               c.stats.overrun));
    }
}
#endif

static void show(void)
{
    bool            answers = s3_answers();
    ndm_link_status st;

    ndm_link_get_status(&st);
    printf("\r\nLINK      %s   peer \"%s\"   SPI %lu Hz\r\n",
           !st.up ? "down" : answers ? "UP" : "NO ANSWER", st.peer_build, (unsigned long)st.spi_hz);
#if NDM_ESP_IMAGE_PACKED
    {
        char id[9];

        if (head_ok(s3_image_start, id))
            printf("PACKED    S3 firmware build %s   %s\r\n", id,
                   !st.up ? "" : s3_runs(id) ? "the S3 runs it" : "the S3 runs another one: link update");
        else
            printf("PACKED    what is packed is not an ESP32-S3 program\r\n");
    }
#else
    printf("PACKED    no S3 firmware in this build\r\n");
#endif
    printf("FRAMES    exchanges %lu   data in %lu   data out %lu\r\n",
           (unsigned long)st.proto.exchanges, (unsigned long)st.proto.rx_data,
           (unsigned long)st.proto.tx_data);
    printf("ERRORS    bad %lu   not armed %lu   repeats %lu   resent %lu   stale %lu\r\n",
           (unsigned long)st.proto.rx_bad, (unsigned long)st.proto.rx_not_armed,
           (unsigned long)st.proto.rx_dup, (unsigned long)st.proto.tx_retx,
           (unsigned long)st.proto.rx_stale);
    printf("TIMEOUTS  handshake %lu   dma %lu   dropped %lu\r\n",
           (unsigned long)st.hs_timeouts, (unsigned long)st.dma_timeouts,
           (unsigned long)st.tx_dropped);
    printf("RESETS    S3 sessions seen %lu   asked for here %lu\r\n",
           (unsigned long)st.proto.peer_resets, (unsigned long)st.esp_resets);
#if NDM_ENABLE_BUSSIM && NDM_ENABLE_FAT
    show_hdlc();
#endif
}

/* `link reset` pulses ESP_RESET_n: a new S3 session counted afterwards
 * proves both the reset wire and the SPI wires. */
void s3_link_command(const char *args)
{
    if (args[0] == '\0')
    {
        show();
    }
    else if (strcasecmp(args, "reset") == 0)
    {
        ndm_link_esp_reset();
        printf("link: ESP_RESET_n pulsed low and released; the S3 mini restarts\r\n");
    }
    else if (strcasecmp(args, "update") == 0)
    {
        update_packed();
    }
    else if (strncasecmp(args, "update sd", 9) == 0 && (args[9] == '\0' || args[9] == ' '))
    {
        args += 9;
        while (*args == ' ')
            args++;
        (void)s3_update_file((args[0] != '\0') ? args : S3_FILE_DEFAULT);
    }
    else
    {
        printf("usage: link | link reset | link update | link update sd [file, default %s]\r\n",
               S3_FILE_DEFAULT);
    }
}
