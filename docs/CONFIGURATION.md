# Configuration

LOKI keeps one configuration: which devices it emulates, at which thumbwheel
(IOX address), the memory card's start and size, and which disc image is in
each drive. It survives a power cut.

Code: `src/config/ndm_config.{c,h}` (text form, checks; host-tested by
`host_config`), `src/config/ndm_config_cmd.c` (boot order and the `config`
command; host-tested by `host_config_cmd`) and `src/config/ndm_config_fw.{c,h}`
(the flash, SD card, console and restart it uses, as the table in
`src/config/ndm_config_port.h`). Devices are built from it in `src/bus/nd_devices.c`.

## Where it is kept

| Place | What | Written when |
|---|---|---|
| RP2350 flash | the master copy: one 4 KB sector just below the debug settings sector (the last two sectors of the 16 MB flash) | `config save`; and once at boot when the flash holds no configuration |
| SD card `/loki.cfg` | the same text | `config sd-save` |
| RAM | two copies: RUNNING (what this boot built) and SAVED (what `config save` writes) | every edit changes SAVED |

At boot:

1. the flash holds a good record (magic `LOKC`, version 1, length, CRC-32) → use it;
2. otherwise `/loki.cfg` on the SD card → use it and write it to flash;
3. otherwise (first boot) the factory set below, plus the images from the old
   `/ndm.cfg` and the default image names (`/floppy/FLOPPY0.IMG`, ...),
   written to flash.

The boot-time flash write happens before the bus core starts. `config sd-load`
reads `/loki.cfg` into SAVED; `config save` then keeps it.

**This sector is written only by `config save`** (and that one boot case); the `debug` settings write
the sector above it when one is changed. Writing
flash stops the QSPI bus that the flash and the PSRAM share; for the erase
time LOKI answers nothing on the ND bus. The erase time on this board has NOT
been measured; the whole `config save` command took about 0.1 s on the rev1 board (2026-12-29). Both
run the write with the other core held off (`flash_safe_execute`), and `config save` reads the record back.

**Not while the ND-100 uses LOKI's memory.** With a `memory` line in the running configuration, both
first watch that memory for one second. If anything reads or writes it, nothing is written: `config save` says
so, and `config save force` saves anyway. The board has no wire that says the ND-100 is running, so a
program that leaves LOKI's memory alone for that second is not noticed. Tried on the rev1 board with
disc transfers going into that memory (2026-12-29), not yet with an ND-100.

## The text form

One line per item, `#` starts a comment. Numbers that start with `0` are octal.

```
# LOKI configuration
device terminal 1
device terminal 2
device lineprinter 0
device floppy 0
device smd 0
memory 04000000 04000000      # start, size in words (octal), 16K-word steps
image floppy 0 0 SINTRAN.IMG  # kind, thumbwheel, unit, file
image smd 0 0 SMD0.IMG
```

- `device <kind> <thumbwheel>`. Kinds and thumbwheels: `terminal` 0-51 (0 and
  1 are the same address), `lineprinter` 0-1, `tape` 0-1, `floppy` 0-1,
  `smd` 0-3, `winchester` 0-1, `hdlc` 1-5 (counted from 1). The ranges are the device cores' own address
  tables.
- `memory <start> <size>` or `memory off`. Start and size in words, multiples
  of 16K words, at most 16M words.
- `image <kind> <thumbwheel> <unit> <file>`. Units: floppy 0-3, smd 0-3,
  winchester 0-1. A file name is looked up in the kind's folder (`/floppy`,
  `/smd`, `/wd`); a leading `/` is a full path.
- An old `/ndm.cfg` line `floppy.0 = X.IMG` is read as thumbwheel 0.

**Factory set** (`config defaults`): terminals on thumbwheels 1-4, line
printer 0, floppy 0, SMD 0, no memory card, no images.

## When a change takes effect

| Change | Takes effect |
|---|---|
| image (attach, eject, floppy swap) | at once, and goes into SAVED |
| device, thumbwheel, memory | at the next LOKI restart |

A running SINTRAN is not told about any of it. After a device or memory change
LOKI prints a warning: save, restart LOKI (`config restart` or a power cycle),
and restart SINTRAN too. `config` prints the same warning while SAVED and
RUNNING differ, and `(unsaved ...)` while SAVED differs from the flash.

## What this firmware can build

The configuration allows more than one build of the firmware has room for.
`nd_devices_can_build()` says what will be left out, at boot and when an edit
is made:

| Kind | This firmware |
|---|---|
| terminal | up to 8 lines, given out in configuration order (line 1 = first `device terminal`) |
| line printer | one |
| floppy | two controllers |
| SMD | one controller, with its 4 drive units (one controller is 8.5 KB of RAM, units cost almost nothing) |
| HDLC | two controllers; the first `device hdlc` is channel 0 on the ESP32, the second channel 1 (its `HDLC 0` and `HDLC 1` settings) |
| tape reader, winchester | no core wired yet: left out |
| memory card | off unless there is a `memory` line; at most 1M words (2 MB), in steps of 16K words. The ND-100 can use it only over the real bus (`NDM_BUS_PIO`); it must not overlap another memory card |

## Console

```
config                          show SAVED (and the warnings)
config running                  show RUNNING
config device add <kind> <tw>
config device remove <kind> <tw>
config memory <start> <size>    or: config memory off
config image <kind> <tw> <unit> <file>   '-' clears; opened at once if running
config save                     store in flash (refused while the ND-100 uses LOKI's memory)
config save force               store in flash in any case
config sd-save / sd-load        /loki.cfg on the SD card
config defaults                 the factory set
config restart                  restart LOKI
```

Floppies have a short form, because swapping them is the usual job:
`floppy <drive> <image>` at the main prompt, where a drive is `0`-`3`, or
`1:0`-`1:3` on a second floppy controller. `-` ejects. See
[CONSOLE-REFERENCE.md](CONSOLE-REFERENCE.md).

## Disc requests never stop the bus

The controllers' registers are answered on core 1, their work is done by a task
on core 0, and neither waits for the SD card. A block request goes to the SD
card's own task through the bridge (`src/bus/nd_core1_bridge.c`); the
controller goes on and raises its interrupt when the answer comes. Each
controller has its own request slot and reply mailbox, so a controller with a
request in flight never stops another from starting one. That task still works
the one SD card one request at a time, in arrival order. Test:
`host_core1_bridge`.

The disc service and the console both use the open image files on core 0.
One media lock (`ndm_media_lock`) makes each seek and read a whole, each
attach or eject a whole, and keeps a block read and its entry in the block
cache together, so a swap cannot leave data of the old image in the cache.
