# Console reference

The console is a polled USB-CDC line editor (`src/app/console.c`, a core-0 FreeRTOS
task). Commands are dispatched against the **active table**; sub-shells (`dos`,
`debug`, `floppy`) swap the active table via `console_enter_mode` / `exit_mode`.

## 6.1 Command-table mechanics

```c
typedef struct command {
    const char     *name;      /* what the user types */
    const char     *helpText;  /* one line shown by `help`; NULL = hidden alias */
    command_handler handler;   /* void h(const char *args) */
    bool            advanced;  /* diagnostic/dev: hidden + refused unless `advanced on` */
} command;
```

- `help` walks the active table, so help text physically cannot drift from what is
  implemented (there is no second help implementation).
- **`helpText == NULL` → a HIDDEN alias:** still dispatchable by name, just kept out
  of the listing (used for `del`/`erase`/`rm`).
- **`advanced == true` → a diagnostic/dev command:** hidden from `help` AND refused
  if typed, until `advanced on` (§6.6).
- `process_command` splits `name rest-of-line`, matches case-insensitively, applies
  the advanced gate, then calls the handler.

## 6.2 Advanced mode

`advanced on|off` (available at both `ndm>` and `dos>`; bare shows state). **Off by
default; a reset returns to the safe default.** When off, `help` shows only everyday
commands plus a note "(diagnostic commands hidden — 'advanced on' to show them)", and
typing a hidden diagnostic command is refused: `'x' is an advanced command - run
'advanced on' first`. Everything inside `debug>` is implicitly gated, because you
cannot enter `debug` (an advanced root command) without advanced mode on.

## 6.3 Root commands (`ndm>`)

| Command | Adv? | What |
|---|:--:|---|
| `help` | | list the active table |
| `advanced on\|off` | | show/hide + enable/disable diagnostic commands |
| `info` | | firmware + FreeRTOS heap/version, SD card, PSRAM, `BCACHE` stats, core-1 heartbeat, GUARD, WATCHPT, FAULT/LASTBOOT |
| `date` / `time` | | show wall clock (or "not set") |
| `settime YYYY-MM-DD HH:MM:SS` | | set the AON clock |
| `dos` | | enter the FAT filesystem shell (§6.4) |
| `format` | | show what is on the SD card; `format ERASE` (capitals) wipes it and makes an empty volume with the image folders |
| `floppy` | | enter the floppy image-swap sub-shell (§6.6) |
| `floppy <drive> <index\|file\|->` | | swap a floppy in one line (§6.6) |
| `config ...` | | which devices LOKI is, memory card, images in the drives; `config help` and `config help <word>` give the commands for each job (all of it: [CONFIGURATION.md](CONFIGURATION.md)) |
| `led auto\|keepalive\|io\|on\|off` | | on-board LED mode ([Observability](OBSERVABILITY.md)) |
| `reset` | | reboot into BOOTSEL (USB mass storage) |
| `chip` | ✓ | RP2350 stepping, E9 status, clocks, SDK, build |
| `build` | ✓ | build number, modules, compile time |
| `task` | ✓ | list FreeRTOS tasks (core 0) |
| `debug` | ✓ | enter bus debug mode (§6.5) |
| `buspass` | ✓ | how long the bus loop's passes were since it was last asked: count, longest, how many over 1/2/4/8/16 µs. LONGEST WORK is the longest single piece of disc work and where it was (a stage number of `nd_devices.c`); the bus does not wait for it. LONGEST REGISTER ACCESS (build without real bus pins) is a controller's own part of answering the ND-100, which waits 8 µs. LONGEST WAIT OF THE BUS FOR THE CONTROLLERS is how long core 1 waited for the lock it shares with core 0. SD ANSWERS counts the disc accesses done since start, DISC TASK WAKE-UPS how often the task that does the disc work ran |
| `guard on\|off` | ✓ | corruption guard (off = let the DWT watchpoint catch the race) ([Storage](STORAGE-AND-MEDIA.md)) |
| `connect <n>` | ✓ | attach the console to a terminal line (BUSSIM) |
| `link`, `link reset`, `link update`, `link update sd [file]` | ✓ | the ESP32-S3: state of the link and of each HDLC line, restart it, give it the firmware packed in this build or a file from the SD card (built with `NDM_ENABLE_LINK`) |
| `wifi`, `wifi scan`, `wifi join <number or name>`, `wifi forget` | | the ESP32-S3's network: state, list of networks, join one (asks for the password without showing it; stored only once joined), forget it (built with `NDM_ENABLE_LINK`) |
| `network`, `network name <name>`, `network users`, `network user add <name> [admin]`, `network user password <name>`, `network user delete <name>`, `network hdlc <line> off`, `listen <port>`, `dial <address> <port>` or `escape all\|none`, `network restart`, `network help [users\|hdlc\|name]` | | all other settings of the ESP32-S3: the whole state (with SFTP's key), LOKI's name on the network, who may log in, where each HDLC line goes, restart it. Passwords are asked for twice and not shown. The name and the HDLC lines are used after `network restart` (built with `NDM_ENABLE_LINK`) |
| `update`, `update check`, `update install`, `update sd`, `update get <https address> <file>`, `update help` | | new firmware from GitHub, for LOKI and its ESP32-S3: what runs, ask GitHub for the newest release, fetch and install it, install the one in `/update` on the SD card, fetch any file onto the card. Only when typed; see [COMPANION-LINK.md](COMPANION-LINK.md) §6.9 (built with `NDM_ENABLE_LINK` and `NDM_ENABLE_FAT`) |
| `ping <address or name>` | | the ESP32-S3 pings it four times over the Wi-Fi; prints each answer time; ESC stops (built with `NDM_ENABLE_LINK`) |
| `hwtest <test>` | ✓ | bench test of a new LOKI board: `pins`, `watch`, `bench`, `loop`, `ctl`, `all`, `bd`, `assert`, `int`, `daisy`, `esp` — bench only, see [BRINGUP-REV1.md](BRINGUP-REV1.md) (not built with a real-pins bus back end) |

## 6.4 `dos>` — FAT filesystem shell (`src/app/dos.c`)

| Command | Adv? | What |
|---|:--:|---|
| `help` | | list |
| `dir [path]` | | list a directory |
| `cd <path>` | | change directory (`cd ..` = up) |
| `mkdir <path>` | | make a directory |
| `mktape <file.tap> <MB>` | | make an empty tape for the SCSI tape drive, 1-500 MB |
| `copy <src> <dst>` | | copy a file; about 330 KB/s, so 4 minutes for a 75 MB disc. Shows how far it is and the time left; Ctrl-C stops it, other keys are ignored. A copy that was stopped or went wrong is not kept |
| `rename <old> <new>` | | rename, or move to another folder (not an image in a drive: eject it first; not a folder into itself) |
| `delete <file\|dir>` | | delete (dir must be empty; not an image in a drive: eject it first) |
| `del` / `erase` / `rm` | | hidden aliases for `delete` |
| `type <file>` | | print a text file |
| `ndfs <file>` | | open an ND filesystem image (norskdata-ndfs) |
| `mkfs <fat> <tmpl>` | | create a blank ND image |
| `advanced on\|off` | | toggle diagnostic commands |
| `exit` | | unmount + leave |
| `speed [MB]` | ✓ | raw SD/FAT throughput (write+read `IO.DAT`) |
| `bench [ctrl] [unit] [kb] [iters]` | ✓ | block-cache read A/B (cold/warm/bypass) ([Storage](STORAGE-AND-MEDIA.md)) |
| `crc <file>` | ✓ | CRC32 + size of a file (before/after validation) |
| `soak [min] [ctrl] [unit]` | ✓ | cache R/W integrity soak ([Storage](STORAGE-AND-MEDIA.md)) |
| `dbg` | ✓ | raw dump of root-dir sectors (diagnostic) |

## 6.5 `debug>` — bus debug mode (`src/dbg/ndm_dbg.c`)

Reached via the advanced `debug` root command, so the whole sub-shell is
advanced-gated. ([Testing](TESTING.md) and [Observability](OBSERVABILITY.md) explain what these do.)

| Command | What |
|---|---|
| `help` | list |
| `filter [dev] [unit] [msg] \| clear`, `filters` | set/show the event filter |
| `state` | current folded bus state |
| `dump` | stream matching events (any key stops) |
| `dash` | ANSI colour dashboard |
| `scenario [1-9]` | list / run a demo scenario |
| `test [n]` | inject synthetic events then dump |
| `colour on\|off` | ANSI colour on/off |
| `logpins on\|off` | include pin/irq CHANGE events (noisy) |
| `log on\|off \| status` | the `/log.txt` full-trace file sink |
| `iolog on\|off`, `iolog con on\|off` | disk-op trace to file / console ([Observability](OBSERVABILITY.md)) |
| `theme [reload\|show]` | `/debug.cfg` colour theme |
| `iox read\|write <addr> [val]` | inject an IOX cycle (octal) |
| `ident <10-13>` | inject an IDENT |
| `mem dump <waddr> [n] \| mem write …` | virtual ND memory |
| `floppytest [words]` | program a real floppy DMA READ end-to-end |
| `disccheck floppy\|smd\|wd\|scsi\|tape <unit> read\|write <first sector> <sectors> [seed] [heads] [sectors per track]` | many sectors through the controller, as an ND-100 driver does it, with the status register read all the time; prints the CRC-32 of the data. Runs beside the console and answers when done; `disccheck stop` ends it |
| `smdtest [words] [cyl] [head] [sector]` | real SMD DMA READ |
| `smdwrite [words] [cyl] [head] [sector]` | real SMD DMA WRITE (0x5xxx pattern) |
| `stress [iters]` | hammer the floppy DMA path as fast as it can |
| `set <name> <0\|1>`, `int <10-13> [on\|off]`, `dma read\|write <addr8> [words]`, `clear` | signal-level pin/irq/DMA pokes |
| `exit` | leave debug mode |

`disccheck` reads sectors 0 to N of an image: the CRC is the one Python's `zlib.crc32` gives for those bytes of
the file on a PC (all numbers decimal; a 1.2 MB diskette has 1232 sectors, a 75 MB SMD pack 74070 of its layout,
5 heads and 18 sectors; for `wd`, the Winchester at thumbwheel 0, 8 heads and 9 sectors unless given). A write puts a test pattern on the image: **what was there is gone**. Read the same
sectors after it: the CRC must be the same.
For `scsi` and `tape` the unit is the SCSI ID, on the controller with thumbwheel 0. A SCSI disc's sectors are 1024 bytes.
A tape's are its blocks of 512 bytes, with the filemarks counted; a tape can be written from block 0 or from the end of
what is on it.

`floppytest` targets ND mem `001000`; `smdtest`/`smdwrite` target `002000`. Round-trip
check: `smdwrite N c h s` then `smdtest N c h s` + `mem dump 2000 N`.

## 6.6 `floppy>` — image-swap sub-shell

`list`/`ls`, `status` (also on entry), `attach <drive> <index|filename|->`,
`eject <drive>`, `dump <drive> [pos]`, `help`, `exit`. A drive is `0`-`3`
on the floppy controller at thumbwheel 0, or `1:0`-`1:3` on the one at
thumbwheel 1. A swap takes effect at once and goes into the saved
configuration; `config save` keeps it over a power cut. From the main
prompt, `floppy <drive> <image>` does the same in one line.
