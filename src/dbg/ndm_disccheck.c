/**************************************************************************
** DISC CHECK - a whole disc read or written through a controller         **
**                                                                        **
** Does what an ND-100 driver does, over the virtual bus: loads the       **
** registers of the floppy or SMD controller, gives the GO, reads the     **
** status register until the controller has finished, and looks at the     **
** status. The data goes through the controller, its DMA and ND memory.   **
** The CRC-32 it prints is the usual one (zip, Python zlib.crc32), over   **
** the bytes as they stand in the image file, so it can be compared with  **
** the file on a PC.                                                      **
**                                                                        **
** It does not use the bus pins and says nothing about them.              **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/time.h"
#include "FreeRTOS.h"
#include "task.h"

#include "console.h"
#include "ndm_disccheck.h"
#include "nd_bus_virtual.h"
#include "nd_ndmem.h"

#define FLP_BASE    001560u   /* floppy, thumbwheel 0 */
#define SMD_BASE    001540u   /* SMD, thumbwheel 0    */
#define CB_ADDR     000100u   /* the floppy's command block in ND memory */
#define DATA_ADDR   002000u   /* the data */
#define DATA_WORDS  (ND_NDMEM_WORDS - DATA_ADDR)

#define ST_ACTIVE   (1u << 2)
#define ST_ERROR    (1u << 4)

#define END_US      5000000u  /* no command takes this long */

/* What a run saw. */
typedef struct
{
    uint32_t commands;
    uint32_t polls;           /* status reads while a command ran */
    uint32_t longest_us;      /* the longest command */
    uint32_t total_us;
    uint16_t status;          /* of the command that failed */
    bool     timeout;
} run_stats;

/* The check has a task of its own, so the console stays free: what a `copy` or a
 * file transfer does to the discs can be seen. It is on the console's level,
 * below the tasks that do the discs' work, reads the status for SPIN_US and then
 * sleeps a tick for the tasks below it. */
#define CHECK_PRIO  CONSOLE_TASK_PRIORITY
#define CHECK_STACK 2048
#define SPIN_US     3000u

static char          s_args[96];
static volatile bool s_running, s_stop;

static uint16_t reg_read(uint32_t address)
{
    bus_cycle    c;
    bus_response r;

    memset(&c, 0, sizeof c);
    c.op      = BUS_IOX_READ;
    c.address = address;
    return nd_bus_virtual_cycle(&c, &r) ? r.rdata : 0xFFFFu;
}

static void reg_write(uint32_t address, uint32_t value)
{
    bus_cycle    c;
    bus_response r;

    memset(&c, 0, sizeof c);
    c.op       = BUS_IOX_WRITE;
    c.is_write = true;
    c.address  = address;
    c.wdata    = (uint16_t)value;
    (void)nd_bus_virtual_cycle(&c, &r);
}

/* Read the status register until the controller has finished.
 * @return true when it finished without an error. */
static bool wait_end(uint32_t status_register, uint32_t started, run_stats *st)
{
    uint16_t s;
    uint32_t took, slept = started;

    do
    {
        s    = reg_read(status_register);
        took = time_us_32() - started;
        st->polls++;
        if (time_us_32() - slept >= SPIN_US)
        {
            vTaskDelay(1);
            slept = time_us_32();
        }
    } while ((s & ST_ACTIVE) != 0u && took < END_US);

    st->commands++;
    st->total_us += took;
    if (took > st->longest_us)
        st->longest_us = took;
    st->status  = s;
    st->timeout = (s & ST_ACTIVE) != 0u;
    return !st->timeout && (s & ST_ERROR) == 0u;
}

/* One floppy command; `count` in sectors. */
static bool floppy_command(uint16_t command, uint32_t sector, uint32_t count, run_stats *st)
{
    uint32_t i, t0;

    for (i = 0; i < 12u; i++)
        nd_ndmem_write(CB_ADDR + i, 0);
    nd_ndmem_write(CB_ADDR + 0, command);
    nd_ndmem_write(CB_ADDR + 1, (uint16_t)sector);
    nd_ndmem_write(CB_ADDR + 3, DATA_ADDR);
    nd_ndmem_write(CB_ADDR + 5, (uint16_t)count);
    reg_write(FLP_BASE + 5u, 0);
    reg_write(FLP_BASE + 7u, CB_ADDR);
    t0 = time_us_32();
    reg_write(FLP_BASE + 3u, 0x0100u);   /* fetch the command and do it */
    return wait_end(FLP_BASE + 2u, t0, st);
}

/* One transfer of the 15 MHz SMD card (address and count in two writes each). */
static bool smd_command(uint32_t unit, bool write, uint32_t cyl, uint32_t head, uint32_t sector,
                        uint32_t words, run_stats *st)
{
    const uint32_t select = unit << 7;
    uint32_t       t0;

    reg_write(SMD_BASE + 5u, select);
    reg_write(SMD_BASE + 1u, 0);
    reg_write(SMD_BASE + 1u, DATA_ADDR);
    reg_write(SMD_BASE + 7u, 0);
    reg_write(SMD_BASE + 7u, words);
    reg_write(SMD_BASE + 3u, (head << 8) | sector);
    reg_write(SMD_BASE + 5u, 0x8000u | select);
    reg_write(SMD_BASE + 3u, cyl);
    reg_write(SMD_BASE + 5u, select);
    t0 = time_us_32();
    reg_write(SMD_BASE + 5u, (write ? 0x0804u : 0x0004u) | select);
    return wait_end(SMD_BASE + 4u, t0, st);
}

/* The test pattern: another one for every word of the disc and every seed. */
static uint16_t pattern(uint32_t seed, uint32_t word)
{
    uint32_t x = (word + seed * 0x9E3779B9u) * 2654435761u;

    return (uint16_t)(x >> 16);
}

/* CRC-32 over a piece of ND memory, high byte first as in the image. (The link
 * has one too, but not every build has the link.) */
static uint32_t crc_memory(uint32_t crc, uint32_t words)
{
    static const uint32_t nibble[16] = {
        0x00000000u, 0x1DB71064u, 0x3B6E20C8u, 0x26D930ACu, 0x76DC4190u, 0x6B6B51F4u,
        0x4DB26158u, 0x5005713Cu, 0xEDB88320u, 0xF00F9344u, 0xD6D6A3E8u, 0xCB61B38Cu,
        0x9B64C2B0u, 0x86D3D2D4u, 0xA00AE278u, 0xBDBDF21Cu
    };
    uint32_t i, b;

    crc = ~crc;
    for (i = 0; i < words; i++)
    {
        const uint16_t w = nd_ndmem_read(DATA_ADDR + i);

        for (b = 0; b < 2u; b++)
        {
            crc ^= (b == 0u) ? (uint32_t)(w >> 8) : (uint32_t)(w & 0xFFu);
            crc = (crc >> 4) ^ nibble[crc & 15u];
            crc = (crc >> 4) ^ nibble[crc & 15u];
        }
    }
    return ~crc;
}

static void check(const char *args)
{
    char              dev[8] = "", way[8] = "";
    unsigned          unit = 0, first = 0, sectors = 0, seed = 1, heads = 5, spt = 18;
    const int         n = sscanf(args, "%7s %u %7s %u %u %u %u %u", dev, &unit, way, &first,
                                 &sectors, &seed, &heads, &spt);
    const bool        smd   = strcmp(dev, "smd") == 0;
    const bool        write = strcmp(way, "write") == 0;
    run_stats         st;
    uint32_t          crc = 0, words = 512, format = 0, done = 0, t0, ms;
    bool              good = true, stopped = false;

    if (n < 5 || (!smd && strcmp(dev, "floppy") != 0) || (!write && strcmp(way, "read") != 0) ||
        unit > 3u || heads == 0u || spt == 0u || sectors == 0u)
    {
        printf("disccheck floppy|smd <unit> read|write <first sector> <sectors> [seed] [heads]"
               " [sectors per track] | stop\r\n");
        return;
    }

    memset(&st, 0, sizeof st);
    if (!smd)
    {
        /* Ask the diskette for its format, as SINTRAN does. */
        good   = floppy_command((uint16_t)(0x22u | (unit << 6)), 0, 0, &st);
        format = nd_ndmem_read(CB_ADDR + 7u) & 0xFu;
        words  = ((format & 3u) == 3u) ? 512u : (256u >> (format & 3u));
    }

    t0 = time_us_32();
    while (good && done < sectors)
    {
        uint32_t       now = DATA_WORDS / words;
        const uint32_t at  = first + done;
        uint32_t       i;

        if (now > sectors - done)
            now = sectors - done;
        for (i = 0; i < now * words; i++)
            nd_ndmem_write(DATA_ADDR + i, write ? pattern(seed, at * words + i) : 0xDEADu);

        if (smd)
            good = smd_command(unit, write, at / (heads * spt), (at / spt) % heads, at % spt,
                               now * words, &st);
        else
            good = floppy_command((uint16_t)((write ? 1u : 0u) | (unit << 6) | (format << 8)), at,
                                  now, &st);
        if (good)
        {
            crc = crc_memory(crc, now * words);
            done += now;
        }
        if (s_stop)
        {
            stopped = true;
            break;
        }
    }
    ms = (time_us_32() - t0) / 1000u;

    printf("DISCCHECK %s   %s %u %s   sectors %u..%u   CRC %08lX\r\n",
           !good ? "FAIL" : stopped ? "STOPPED" : "PASS", dev, unit, way, first,
           (unsigned)(first + done), (unsigned long)crc);
    if (!good)
        printf("  at sector %u   status %06o%s   status word 1 %06o\r\n", (unsigned)(first + done),
               st.status, st.timeout ? "   never finished" : "",
               smd ? 0u : nd_ndmem_read(CB_ADDR + 6u));
    if (!smd)
        printf("  format %lo (octal)\r\n", (unsigned long)format);
    printf("  %lu commands, longest %lu.%lu ms, %lu status reads, %lu ms, %lu KB/s\r\n",
           (unsigned long)st.commands, (unsigned long)(st.longest_us / 1000u),
           (unsigned long)(st.longest_us / 100u % 10u), (unsigned long)st.polls, (unsigned long)ms,
           (unsigned long)(ms ? (uint64_t)done * words * 2u * 1000u / 1024u / ms : 0u));
}

static void check_task(void *pv)
{
    (void)pv;
    if (nd_bus_virtual_claim(true))
    {
        check(s_args);
        (void)nd_bus_virtual_claim(false);
    }
    s_running = false;
    vTaskDelete(NULL);
}

/* `disccheck floppy|smd <unit> read|write <first> <sectors> [seed] [heads] [sectors per track]`
 * `disccheck stop`
 * All numbers decimal. A write puts a test pattern on the disc; reading the
 * same sectors must then give the same CRC. The answer comes when it is done. */
void dbg_disccheck(const char *args)
{
    if (args != NULL && strcmp(args, "stop") == 0)
    {
        s_stop = true;
        return;
    }
    if (s_running)
    {
        printf("disccheck: one is running (disccheck stop)\r\n");
        return;
    }
    snprintf(s_args, sizeof s_args, "%s", (args == NULL) ? "" : args);
    s_stop    = false;
    s_running = true;
    /* Core 0 only: core 1 belongs to the bus. */
    if (xTaskCreateAffinitySet(check_task, "disccheck", CHECK_STACK / sizeof(StackType_t), NULL,
                               CHECK_PRIO, 1u << 0, NULL) != pdPASS)
    {
        s_running = false;
        printf("disccheck: no memory for its task\r\n");
    }
}
