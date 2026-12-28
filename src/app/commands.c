/**************************************************************************
** CONSOLE COMMAND TABLE + MODES                                         **
**                                                                       **
** Pattern reused from RC422Dev/src/commands.cpp, extended with modes.   **
**                                                                       **
** Ronny Hansen                                                          **
***************************************************************************/

#include "ndm_config_fw.h"   /* `config` */
#include <stdio.h>
#include <string.h>
#include <stdbool.h>
#include <malloc.h>            /* mallinfo - system (C) heap usage */

#include "pico/stdlib.h"
#include "pico/bootrom.h"
#include "hardware/psram.h"    /* psram_get_size / psram_is_available */
#include "FreeRTOS.h"
#include "task.h"

#if NDM_ENABLE_FAT
#include "sd_spi.h"            /* sd_init / sd_present / sd_type_name / ... */
#endif

/* System (C-library) heap lives between these linker symbols; malloc's used
 * bytes come from mallinfo. This is the SRAM heap, separate from the FreeRTOS
 * heap (a static array). */
extern char __StackLimit, __bss_end__;

static uint32_t sram_heap_total(void)
{
    return (uint32_t)(&__StackLimit - &__bss_end__);
}
static uint32_t sram_heap_free(void)
{
    struct mallinfo mi = mallinfo();
    return sram_heap_total() - (uint32_t)mi.uordblks;
}

#include "commands.h"
#include "chipinfo.h"
#include "timekeep.h"
#include "buildinfo.h"
#include "ndm_led.h"          /* `led` command: on-board LED mode machine */
#if NDM_ENABLE_HWTEST
#include "hwtest.h"           /* `hwtest`: bench test of a new LOKI board */
#endif
#if NDM_ENABLE_MEMCARD
#include "nd_memcard_psram.h" /* `memcard`: memory card status + self-test */
#endif

#if NDM_ENABLE_LINK
#include "ndm_link_spi.h"     /* `link`: companion link to the ESP32-S3 */
#endif

#if NDM_ENABLE_DEBUG
#include "ndm_dbg.h"
#endif

#if NDM_ENABLE_DOS
#include "dos.h"
#endif

#if NDM_ENABLE_FAT
#include "floppy_cmd.h"       /* `floppy` image-swap sub-shell */
#include "ndm_blockcache.h"   /* PSRAM block-cache stats in `info` */
#endif

#if NDM_ENABLE_BUSSIM
#include <stdlib.h>           /* atoi - parse the connect line number */
#include "nd_busloop.h"       /* core-1 heartbeat, shown in `info` */
#include "nd_watchpoint.h"    /* task #4: DWT watchpoint status in `info` */
#include "nd_devices.h"       /* core-1 tick sub-stage (wedge locator) */
#include "nd_bus_virtual.h"   /* inject-queue level */
#include "nd_terminal_backend.h" /* connect the console to a terminal line */

/* Forward decl: defined after handle_reset, referenced in the ROOT table. */
static void handle_connect(const char *args);
static void handle_guard(const char *args);
#endif

/* Forward decl: defined near the bottom, referenced in the ROOT table. */
static void handle_led(const char *args);
static void handle_config(const char *args);
#if NDM_ENABLE_LINK
static void handle_link(const char *args);
#endif

/* The ROOT table. Adding a command = adding a row; `help` walks this same
 * array, so the help text physically cannot drift from what is implemented. */
static const command ROOT_COMMANDS[] = {
    { "help",  "this list",                                      handle_help  },
    { "advanced", "show/hide diagnostic commands: advanced on|off", handle_advanced },
    { "chip",  "RP2350 stepping, E9 status, clocks, SDK, build", handle_chip,  true },
    { "build", "build number, modules, compile time",           handle_build, true },
    { "info",  "firmware + FreeRTOS heap/version info",          handle_info  },
    { "task",  "list FreeRTOS tasks (core 0 only)",              handle_task,  true },
    { "date",    "show current date (set with settime)",         handle_date    },
    { "time",    "show current time (set with settime)",         handle_time    },
    { "settime", "set the clock: settime YYYY-MM-DD HH:MM:SS",   handle_set_time },
#if NDM_ENABLE_DEBUG
    { "debug",   "enter bus debug mode (filter/state/dump)",     handle_debug, true },
#endif
#if NDM_ENABLE_DOS
    /* The ONE place a build option touches the table. This is the "small
     * tweak" carve-out - selecting a ROW, not selecting a subsystem. The
     * subsystem itself (src/app/dos.c, src/fs/) is chosen by CMake. */
    { "dos",   "enter FAT filesystem mode (SD card)",            handle_dos   },
#endif
#if NDM_ENABLE_FAT
    { "floppy","floppy <drive> <image> swaps; floppy = menu",   handle_floppy },
#endif
#if NDM_ENABLE_BUSSIM
    { "connect","attach console to a terminal line: connect <n>", handle_connect, true },
    { "guard",  "task#4: corruption guard on|off (off = let watchpoint catch)", handle_guard, true },
#endif
    { "config", "devices, thumbwheels, memory, images: config help", handle_config },
    { "led",   "on-board LED: led auto|keepalive|io|on|off",     handle_led   },
#if NDM_ENABLE_HWTEST
    { "hwtest", "bench test of a new LOKI board: hwtest help",  handle_hwtest, true },
#endif
#if NDM_ENABLE_LINK
    { "link",  "link to the ESP32-S3: status; link reset = restart the S3", handle_link, true },
#endif
#if NDM_ENABLE_MEMCARD
    { "memcard", "memory card status; memcard test = self-test (wipes it)", handle_memcard, true },
#endif
    { "reset", "reboot into BOOTSEL (USB mass storage)",         handle_reset },
};

#define ROOT_COUNT (sizeof(ROOT_COMMANDS) / sizeof(ROOT_COMMANDS[0]))

/* The ACTIVE table. Starts at root; `dos` points it elsewhere. */
static const command *g_tbl    = ROOT_COMMANDS;
static size_t         g_count  = ROOT_COUNT;
static const char    *g_prompt = "ndm> ";

void console_enter_mode(const command *tbl, size_t count, const char *prompt)
{
    if (tbl == NULL || count == 0)
        return;
    g_tbl    = tbl;
    g_count  = count;
    g_prompt = (prompt != NULL) ? prompt : "> ";
}

void console_exit_mode(void)
{
    g_tbl    = ROOT_COMMANDS;
    g_count  = ROOT_COUNT;
    g_prompt = "ndm> ";
}

const char *console_prompt(void)
{
    return g_prompt;
}

bool console_in_mode(void)
{
    return (g_tbl != ROOT_COMMANDS);
}

/* Advanced/diagnostic mode: OFF by default so a normal user sees only the
 * everyday commands. `advanced on` reveals + enables the dev/diagnostic ones
 * (chip/build/task/debug/guard/connect at root; speed/bench/crc/soak/dbg in dos).
 * Session-only: a reset returns to the safe default. */
static bool g_advanced = false;

void handle_advanced(const char *args)
{
    if (args != NULL && strcasecmp(args, "on") == 0)
    {
        g_advanced = true;
        printf("advanced mode ON - diagnostic/dev commands are now shown by "
               "'help' and runnable.\r\n");
    }
    else if (args != NULL && strcasecmp(args, "off") == 0)
    {
        g_advanced = false;
        printf("advanced mode off.\r\n");
    }
    else
    {
        printf("advanced mode is %s   (usage: advanced on|off)\r\n",
               g_advanced ? "ON" : "off");
    }
}

void handle_help(const char *args)
{
    (void)args;

    printf("\r\n");
    if (!console_in_mode())
        printf("NDModulE - ND Controller card Emulator   HAL: %s\r\n\r\n", NDM_HAL_NAME);

    /* Walks the ACTIVE table - so `help` inside dos mode lists dos commands,
     * with no second help implementation to keep in sync. A NULL helpText marks
     * a HIDDEN row (an alias): still dispatchable by name, but kept out of the
     * listing. Advanced (diagnostic/dev) rows are hidden until `advanced on`. */
    for (size_t i = 0; i < g_count; i++)
    {
        if (g_tbl[i].helpText == NULL)
            continue;
        if (g_tbl[i].advanced && !g_advanced)
            continue;
        printf("  %-8s %s\r\n", g_tbl[i].name, g_tbl[i].helpText);
    }
    if (!g_advanced)
        printf("  (diagnostic commands hidden - 'advanced on' to show them)\r\n");

    printf("\r\n");
}

void handle_info(const char *args)
{
    (void)args;

    printf("\r\n");
    printf("FIRMWARE  NDModulE  %s %s\r\n", __DATE__, __TIME__);
    printf("FREERTOS  %s\r\n", tskKERNEL_VERSION_NUMBER);
    printf("CORES     FreeRTOS SMP on %d core(s); bus loop = task pinned to core 1\r\n",
           (int)configNUMBER_OF_CORES);
    /* All memory figures in KB, consistently, so pools compare at a glance.
     * The FreeRTOS heap is a fixed 64 KB static array inside SRAM (.bss); the
     * system C heap is the remaining SRAM; PSRAM is a separate address space. */
    printf("RTOS HEAP %u / %u KB free  (FreeRTOS pool in SRAM; min ever %u KB)\r\n",
           (unsigned)(xPortGetFreeHeapSize() / 1024),
           (unsigned)(configTOTAL_HEAP_SIZE / 1024),
           (unsigned)(xPortGetMinimumEverFreeHeapSize() / 1024));
    printf("RAM       %u / %u KB free  (system C heap, SRAM)\r\n",
           (unsigned)(sram_heap_free() / 1024),
           (unsigned)(sram_heap_total() / 1024));

    /* PSRAM: psram_get_size() is 0 unless the runtime brought PSRAM up (needs
     * PICO_PSRAM_CS_PIN in the board header). Report the truth either way. */
    {
        size_t ps = psram_get_size();
        if (ps != 0 && psram_is_available())
            printf("PSRAM     %u MB available  (separate address space, not SRAM)\r\n",
                   (unsigned)(ps / (1024 * 1024)));
        else
            printf("PSRAM     not initialized (8 MB on GPIO8; enable PICO_PSRAM_CS_PIN)\r\n");
    }

#if NDM_ENABLE_FAT
    /* No hardware card-detect pin exists on the BB48R (only CS/CLK/CMD/DAT0 are
     * wired), so presence is PROBED over SPI, not read from a switch. */
    if (!sd_present())
        sd_init();                       /* idempotent one-shot detect */
    if (sd_present())
    {
        uint32_t sec = sd_sector_count();
        printf("SD CARD   present: %s, %u sectors (%u MB)\r\n",
               sd_type_name(), (unsigned)sec,
               (unsigned)(((uint64_t)sec * 512) / (1024 * 1024)));
    }
    else
    {
        printf("SD CARD   no card detected (probed over SPI)\r\n");
    }

    /* PSRAM write-through block cache (GAP C): hit/miss + occupancy. */
    {
        uint32_t bh = 0, bm = 0, bu = 0, bt = 0, ops;
        bool     ben = false, bps = false;
        ndm_bcache_stats(&bh, &bm, &bu, &bt, &ben, &bps);
        ops = bh + bm;
        printf("BCACHE    %s  %u/%u lines in %s  hits=%u misses=%u (%u%% hit)\r\n",
               ben ? "on" : "off (pass-through)",
               (unsigned)bu, (unsigned)bt, bps ? "PSRAM" : "SRAM",
               (unsigned)bh, (unsigned)bm,
               (unsigned)(ops ? (bh * 100u) / ops : 0u));
    }
#endif

    printf("MODULES   FAT:%s DOS:%s DEBUG:%s\r\n",
           NDM_ENABLE_FAT ? "yes" : "no",
           NDM_ENABLE_DOS ? "yes" : "no",
           NDM_ENABLE_DEBUG ? "yes" : "no");
#if NDM_ENABLE_BUSSIM
    /* Prove the core-1 bus loop is alive: this counter must ADVANCE between two
     * `info` calls. A constant value = core 1 never launched. */
    printf("CORE1     bus-loop heartbeat %lu   sampled %lu   inject-pending %u\r\n",
           (unsigned long)nd_busloop_core1_heartbeat(),
           (unsigned long)nd_busloop_core1_sampled(),
           nd_bus_virtual_level());
    printf("CORE1     stage %lu   dev-substage %lu   (wedge locator)\r\n",
           (unsigned long)nd_busloop_core1_stage(),
           (unsigned long)nd_devices_tick_stage());
    {
        /* Bus TASK (core 1) stack high-water: minimum free words ever. Low or 0
         * = near overflow (FreeRTOS also traps it via the overflow hook). */
        uint32_t freew = nd_busloop_core1_stack_free_words();
        printf("CORE1     bus-task stack min-free %lu words\r\n",
               (unsigned long)freew);
    }
    {
        /* Corruption guard report (task #4 hunt). code 0 = clean. */
        uint32_t gcode = 0, gexp = 0, ggot = 0, gtrip;
        int gidx = -1;
        nd_devices_guard_detail(&gcode, &gexp, &ggot, &gidx);
        gtrip = nd_busloop_guard_trip_stage();
        if (gcode == 0)
            printf("GUARD     clean (device/DMA invariants intact)\r\n");
        else
            printf("GUARD     TRIPPED code=%lu idx=%d  trip-stage=%lu  exp=0x%08lx got=0x%08lx\r\n",
                   (unsigned long)gcode, gidx, (unsigned long)gtrip,
                   (unsigned long)gexp, (unsigned long)ggot);
    }
    /* Task #4: DWT write-watchpoint self-test + any captured culprit. */
    nd_wp_print_status();
    /* Task #4: LIVE hard-fault scratch - distinguishes a frozen-core-1 FAULT
     * (that hung in watchdog_reboot without resetting) from a true HANG. */
    {
        extern void ndm_live_fault_scratch(uint32_t out[4]);
        uint32_t f[4];
        ndm_live_fault_scratch(f);
        if ((f[0] & 0xFFFF0000u) == 0x4E440000u)   /* NDM_PANIC_MAGIC 'ND' */
            printf("FAULT     LIVE magic=0x%08lx  pc=0x%08lx  cfsr=0x%08lx  bfar=0x%08lx"
                   "  <-- core faulted (addr2line the pc)\r\n",
                   (unsigned long)f[0], (unsigned long)f[1],
                   (unsigned long)f[2], (unsigned long)f[3]);
        else
            printf("FAULT     none live (scratch0=0x%08lx) - a frozen core 1 is a HANG, "
                   "not a fault\r\n", (unsigned long)f[0]);
    }
    /* Task #4: PREVIOUS-boot fault, captured from the watchdog scratch at reset
     * and kept in RAM (main.c s_boot_panic/s_fault_pc). Unlike the LIVE scratch
     * above (cleared at boot), this SURVIVES a fault-triggered reboot - so if the
     * repeated-floppytest race REBOOTS the board (silent, USB drops) instead of
     * freezing, this line still shows the faulting PC to addr2line. The boot
     * banner also prints it once, but that scrolls past / is lost across the USB
     * re-enumeration; querying it from `info` is robust. */
    {
        extern const char *ndm_boot_panic_str(void);
        extern void ndm_boot_fault_detail(uint32_t *pc, uint32_t *cfsr, uint32_t *bfar);
        const char *why = ndm_boot_panic_str();
        if (why != NULL)
        {
            uint32_t pc = 0, cfsr = 0, bfar = 0;
            ndm_boot_fault_detail(&pc, &cfsr, &bfar);
            printf("LASTBOOT  crashed: %s  pc=0x%08lx  cfsr=0x%08lx  bfar=0x%08lx"
                   "  <-- addr2line this pc\r\n", why,
                   (unsigned long)pc, (unsigned long)cfsr, (unsigned long)bfar);
        }
        else
            printf("LASTBOOT  clean (no fault on the previous boot)\r\n");
    }
#endif
    printf("\r\n");
}

void handle_task(const char *args)
{
    (void)args;

    /* Only core 0's tasks exist - the bus loop on core 1 is not a task and is
     * deliberately invisible to the scheduler. */
    printf("\r\nTASK            STATE PRI  STACK  NUM\r\n");
#if (configUSE_TRACE_FACILITY == 1) && (configUSE_STATS_FORMATTING_FUNCTIONS == 1)
    {
        char buf[512];
        vTaskList(buf);
        printf("%s\r\n", buf);
    }
#else
    printf("(configUSE_TRACE_FACILITY / STATS_FORMATTING disabled)\r\n");
#endif
    printf("core 1: bare-metal bus loop (not scheduled)\r\n\r\n");
}

void handle_reset(const char *args)
{
    (void)args;
    printf("\r\nRebooting into BOOTSEL...\r\n");
    sleep_ms(100);
    reset_usb_boot(0, 0);
}

/* `led auto|keepalive|io|on|off` - pick how the on-board LED behaves; bare `led`
 * shows the current mode. Not persisted: a reset returns to AUTO (keepalive until
 * the first disk op, then I/O-activity, falling back after 30 s idle). */
static void handle_config(const char *args)
{
    ndm_config_command(args);
}

static void handle_led(const char *args)
{
    if (args != NULL && *args != '\0')
    {
        if      (strcasecmp(args, "auto")      == 0) ndm_led_set_mode(NDM_LED_AUTO);
        else if (strcasecmp(args, "keepalive") == 0) ndm_led_set_mode(NDM_LED_KEEPALIVE);
        else if (strcasecmp(args, "blink")     == 0) ndm_led_set_mode(NDM_LED_KEEPALIVE); /* alias */
        else if (strcasecmp(args, "io")        == 0) ndm_led_set_mode(NDM_LED_IO);
        else if (strcasecmp(args, "on")        == 0) ndm_led_set_mode(NDM_LED_ON);
        else if (strcasecmp(args, "off")       == 0) ndm_led_set_mode(NDM_LED_OFF);
        else
        {
            printf("led: unknown mode '%s'  (auto|keepalive|io|on|off)\r\n", args);
            return;
        }
    }

    printf("led: %s%s   (usage: led auto|keepalive|io|on|off)\r\n",
           ndm_led_mode_name(ndm_led_get_mode()),
           ndm_led_showing_io() ? " - showing I/O activity" : "");
}

#if NDM_ENABLE_BUSSIM
/* `guard on|off` (task #4). The core-1 corruption guard's per-iteration integrity
 * check masks the race by slowing the loop. With the DWT write-watchpoint armed
 * (nd_watchpoint.c) we no longer need the guard as a crutch: `guard off` restores
 * fast timing so the race reappears and the watchpoint latches the culprit PC.
 * Bare `guard` shows the current state. */
static void handle_guard(const char *args)
{
    if (args != NULL && strcasecmp(args, "off") == 0)
    {
        nd_busloop_guard_enable(0);
        printf("guard OFF - race unmasked; DWT watchpoint will catch the write. "
               "core 1 may wedge after (info still prints the hit from core 0).\r\n");
    }
    else if (args != NULL && strcasecmp(args, "on") == 0)
    {
        nd_busloop_guard_enable(1);
        printf("guard ON - corruption masked/parked as before.\r\n");
    }
    else
    {
        printf("guard is %s   (usage: guard on|off)\r\n",
               nd_busloop_guard_enabled() ? "ON" : "OFF");
    }
}

/* `connect <n>` - attach the console (USB-CDC) to terminal line n (1..N). While
 * attached, the console task routes every keystroke into that line's receiver
 * (raising level 12) and prints whatever the line transmits. Ctrl-\ detaches;
 * the routing itself lives in the console input loop (console.c). Lines map to
 * bases 0300, 0310, 0320, 0330 for n = 1..4 (see nd_devices.c). */
static void handle_connect(const char *args)
{
    int n = atoi(args);
    if (n < 1 || n > NDM_TERM_LINES)
    {
        printf("usage: connect <1..%d>  (terminal line; line 1 = console 0300)\r\n",
               NDM_TERM_LINES);
        return;
    }

    nd_terminal_backend_connect(n - 1);   /* channel is 0-based */
    printf("\r\n-- connected to terminal %d (base %04o). Press Ctrl-\\ to detach. --\r\n",
           n, 0300 + (n - 1) * 010);
    printf("-- your keys feed the receiver (L12); the line's transmit prints here; "
           "local echo is on. --\r\n");
}
#endif

void process_command(char *input)
{
    char *name;
    char *args;

    if (input == NULL)
        return;

    while (*input == ' ' || *input == '\t')
        input++;
    if (*input == '\0')
        return;

    /* Split "name rest-of-line" at the first blank. */
    name = input;
    args = strpbrk(input, " \t");
    if (args != NULL)
    {
        *args++ = '\0';
        while (*args == ' ' || *args == '\t')
            args++;
    }
    else
    {
        args = input + strlen(input);   /* empty tail, never NULL */
    }

    for (size_t i = 0; i < g_count; i++)
    {
        if (strcasecmp(name, g_tbl[i].name) == 0)
        {
            /* Diagnostic/dev commands are refused until `advanced on` - so a
             * normal user cannot trip one even by typing its (hidden) name. */
            if (g_tbl[i].advanced && !g_advanced)
            {
                printf("'%s' is an advanced command - run 'advanced on' first\r\n",
                       name);
                return;
            }
            g_tbl[i].handler(args);
            return;
        }
    }

    printf("unknown command '%s' - try 'help'\r\n", name);
}

#if NDM_ENABLE_LINK
/* `link`: what the companion link has counted. `link reset` pulses ESP_RESET_n:
 * a peer reset counted afterwards proves both the reset wire and the SPI wires. */
static void handle_link(const char *args)
{
    ndm_link_status st;

    if (strcasecmp(args, "reset") == 0)
    {
        ndm_link_esp_reset();
        printf("link: ESP_RESET_n pulsed low and released; the S3 mini restarts\r\n");
        return;
    }
    if (args[0] != '\0')
    {
        printf("usage: link | link reset\r\n");
        return;
    }
    ndm_link_get_status(&st);
    printf("\r\nLINK      %s   peer \"%s\"   SPI %lu Hz\r\n",
           st.up ? "UP" : "down", st.peer_build, (unsigned long)st.spi_hz);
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
}
#endif
