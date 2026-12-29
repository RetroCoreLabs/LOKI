/**************************************************************************
** DISC CHECK - a whole disc read or written through a controller         **
**                                                                        **
** Does what an ND-100 driver does, over the virtual bus: loads the       **
** registers of the floppy, SMD, Winchester or SCSI controller, gives the  **
** GO, reads the status register until it has finished, and looks at the   **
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
#include "ndm_scsi_host.h"

#define FLP_BASE    001560u   /* floppy, thumbwheel 0 */
#define SMD_BASE    001540u   /* SMD, thumbwheel 0    */
#define WD_BASE     000500u   /* Winchester, thumbwheel 0 */
#define SCSI_BASE   0144300u  /* SCSI, thumbwheel 0   */
#define CB_ADDR     000100u   /* the floppy's command block in ND memory */
#define DATA_ADDR   002000u   /* the data */
#define DATA_WORDS  (ND_NDMEM_WORDS - DATA_ADDR)

#define ST_ACTIVE   (1u << 2)
#define ST_ERROR    (1u << 4)

#define END_US      5000000u  /* no command takes this long */
#define TAPE_END_US 600000000u /* but a tape is searched from one end to the other */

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

/* The Winchester: one command with the arm where it is, `ma` in two writes, the
 * count in one. */
static bool wd_command(uint32_t unit, uint32_t control, uint32_t block, uint32_t words, run_stats *st)
{
    const uint32_t select = unit << 9;
    uint32_t       t0;

    reg_write(WD_BASE + 5u, select);
    (void)reg_read(WD_BASE + 4u);           /* the next address write is the high one */
    reg_write(WD_BASE + 1u, 0);
    reg_write(WD_BASE + 1u, DATA_ADDR);
    reg_write(WD_BASE + 3u, block);
    reg_write(WD_BASE + 7u, words);
    t0 = time_us_32();
    reg_write(WD_BASE + 5u, control | select | 4u);
    return wait_end(WD_BASE + 4u, t0, st);
}

/* A transfer. The card seeks by itself never: M4 steps the arm so many cylinders
 * in or out, M7 takes it home. */
static bool wd_transfer(uint32_t unit, bool write, uint32_t cyl, uint32_t head, uint32_t sector,
                        uint32_t words, uint32_t *arm, run_stats *st)
{
    if (*arm == 0xFFFFFFFFu)
    {
        if (!wd_command(unit, 7u << 11, 0u, 0u, st))
            return false;
        *arm = 0u;
    }
    if (cyl != *arm)
    {
        const bool out = cyl > *arm;

        if (!wd_command(unit, (4u << 11) | (out ? 0x4000u : 0u), 0u, out ? cyl - *arm : *arm - cyl, st))
            return false;
        *arm = cyl;
    }
    return wd_command(unit, ((write ? 1u : 0u) << 11) | (head << 5), (cyl << 5) | sector, words, st);
}

/* What a SCSI command needs besides registers: ND memory, and patience. */
static run_stats *s_scsi_run;
static uint32_t   s_scsi_began, s_scsi_slept, s_scsi_limit = END_US;

static void scsi_write(uint32_t address, uint16_t value)
{
    reg_write(address, value);
}

static void scsi_store(uint32_t address, uint16_t value)
{
    nd_ndmem_write(address, value);
}

static bool scsi_wait(void)
{
    s_scsi_run->polls++;
    if (time_us_32() - s_scsi_slept >= SPIN_US)
    {
        vTaskDelay(1);
        s_scsi_slept = time_us_32();
    }
    s_scsi_run->timeout = time_us_32() - s_scsi_began >= s_scsi_limit ||
                          (s_stop && s_scsi_limit == TAPE_END_US);
    return !s_scsi_run->timeout;
}

static const ndm_scsi_host SCSI_HOST = {
    SCSI_BASE, CB_ADDR, reg_read, scsi_write, scsi_store, scsi_wait
};

/* One SCSI command with its data at DATA_ADDR. `status` becomes the SCSI status
 * byte, 177777 when there was none. */
static bool scsi_command(uint32_t id, const uint8_t *cdb, unsigned cdb_bytes, uint32_t bytes,
                         run_stats *st)
{
    uint32_t left, took;
    int      status;

    s_scsi_run   = st;
    s_scsi_began = s_scsi_slept = time_us_32();
    status = ndm_scsi_command(&SCSI_HOST, id, cdb, cdb_bytes, DATA_ADDR, bytes, &left);
    took   = time_us_32() - s_scsi_began;
    st->commands++;
    st->total_us += took;
    if (took > st->longest_us)
        st->longest_us = took;
    st->status = (uint16_t)status;
    return status == 0 && left == 0u;
}

/* READ or WRITE of 1024-byte blocks. */
static bool scsi_blocks(uint32_t id, bool write, uint32_t block, uint32_t count, run_stats *st)
{
    const uint8_t cdb[10] = {
        write ? 0x2Au : 0x28u, 0u, (uint8_t)(block >> 24), (uint8_t)(block >> 16),
        (uint8_t)(block >> 8), (uint8_t)block, 0u, (uint8_t)(count >> 8), (uint8_t)count, 0u
    };

    return scsi_command(id, cdb, 10u, count * 1024u, st);
}

/* READ or WRITE of 512-byte blocks where the tape stands. */
static bool tape_blocks(uint32_t id, bool write, uint32_t count, run_stats *st)
{
    const uint8_t cdb[6] = {
        write ? 0x0Au : 0x08u, 1u, (uint8_t)(count >> 16), (uint8_t)(count >> 8), (uint8_t)count, 0u
    };

    return scsi_command(id, cdb, 6u, count * 512u, st);
}

/* To block `first` of the tape, counted from 0, filemarks too. Rewound before
 * that: the drive refuses to read after a write until it has been (Tandberg
 * manual 9.3.8.1). */
static bool tape_seek(uint32_t id, uint32_t first, run_stats *st)
{
    const uint8_t cdb[6] = {
        0x0Cu, 0u, (uint8_t)((first + 1u) >> 16), (uint8_t)((first + 1u) >> 8),
        (uint8_t)(first + 1u), 0u
    };
    static const uint8_t rewind[6] = { 1u, 0u, 0u, 0u, 0u, 0u };

    return scsi_command(id, rewind, 6u, 0u, st) && scsi_command(id, cdb, 6u, 0u, st);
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
    const bool        wd    = strcmp(dev, "wd") == 0;
    const bool        smd   = strcmp(dev, "smd") == 0;
    const bool        tape  = strcmp(dev, "tape") == 0;
    const bool        scsi  = tape || strcmp(dev, "scsi") == 0;
    const bool        write = strcmp(way, "write") == 0;
    run_stats         st;
    uint32_t          arm = 0xFFFFFFFFu;
    uint32_t          crc = 0, words = 512, format = 0, done = 0, t0, ms;
    bool              good = true, stopped = false;

    if (wd && n < 7)
        heads = 8u;                         /* the 74 MB drive */
    if (wd && n < 8)
        spt = 9u;
    if (n < 5 || (!smd && !wd && !scsi && strcmp(dev, "floppy") != 0) || (!write && strcmp(way, "read") != 0) ||
        unit > (scsi ? 6u : wd ? 1u : 3u) || heads == 0u || spt == 0u || sectors == 0u)
    {
        printf("disccheck floppy|smd|wd|scsi|tape <unit> read|write <first sector> <sectors> [seed] [heads]"
               " [sectors per track] | stop\r\n");
        return;
    }

    memset(&st, 0, sizeof st);
    if (scsi)
    {
        /* The first command after the start ends with "power on": fetch that. */
        static const uint8_t sense[6] = { 3u, 0u, 0u, 0u, 4u, 0u };

        s_scsi_limit = tape ? TAPE_END_US : END_US;
        good = scsi_command(unit, sense, 6u, 4u, &st);
        if (tape)
        {
            words = 256u;
            good  = good && tape_seek(unit, first, &st);
        }
    }
    else if (!smd && !wd)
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
        if (wd && now > heads * spt - at % (heads * spt))
            now = heads * spt - at % (heads * spt);     /* the arm stands still in a transfer */
        for (i = 0; i < now * words; i++)
            nd_ndmem_write(DATA_ADDR + i, write ? pattern(seed, at * words + i) : 0xDEADu);

        if (tape)
            good = tape_blocks(unit, write, now, &st);
        else if (scsi)
            good = scsi_blocks(unit, write, at, now, &st);
        else if (wd)
            good = wd_transfer(unit, write, at / (heads * spt), (at / spt) % heads, at % spt,
                               now * words, &arm, &st);
        else if (smd)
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
    if (!good && scsi)
    {
        /* A tape's reason is in bytes 14 and 15, a disc's in the first four. */
        const uint8_t  bytes    = tape ? 16u : 4u;
        const uint8_t  sense[6] = { 3u, 0u, 0u, 0u, bytes, 0u };
        const uint16_t status   = st.status;

        printf("  at block %u   SCSI status %06o%s", (unsigned)(first + done), status,
               st.timeout ? "   never finished" : "");
        if (status == 0xFFFFu)
        {
            unsigned steps, phase, interrupt;
            uint16_t card;

            ndm_scsi_command_steps(&steps, &phase, &interrupt, &card);
            printf("   step %u: phase %u interrupt %02X card %06o\r\n ", steps, phase, interrupt, card);
        }
        if (scsi_command(unit, sense, 6u, bytes, &st))
            printf("   sense %04X %04X", nd_ndmem_read(DATA_ADDR),
                   nd_ndmem_read(DATA_ADDR + (tape ? 7u : 1u)));
        printf("   card %06o\r\n", reg_read(SCSI_BASE + 4u));
    }
    else if (!good)
        printf("  at sector %u   status %06o%s   status word 1 %06o\r\n", (unsigned)(first + done),
               st.status, st.timeout ? "   never finished" : "",
               (smd || wd) ? 0u : nd_ndmem_read(CB_ADDR + 6u));
    if (!smd && !wd && !scsi)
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

/* `disccheck floppy|smd|wd|scsi|tape <unit> read|write <first> <sectors> [seed] [heads] [sectors per track]`
 * `disccheck stop`
 * A tape's sectors are its blocks, filemarks counted; it is written from its
 * start or from the end of what is on it.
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
