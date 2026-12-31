# Configuration

LOKI keeps one configuration: which devices it emulates, at which thumbwheel
(IOX address), the memory card's start and size, and which disc image is in
each drive. It survives a power cut.

You change it with the `config` command on LOKI's USB console. `config help` shows the commands,
`config help <word>` one of these pages: `devices`, `discs`, `scsi`, `winchester`, `terminals`, `hdlc`,
`memory`, `save`, `examples`, `trouble`.

- [The commands](#the-commands)
- [How to ...](#how-to-) step by step
- [Devices and addresses](#devices-and-addresses)
- [When a change takes effect](#when-a-change-takes-effect)
- [Messages and what to do](#messages-and-what-to-do)
- [The file /loki.cfg](#the-file-lokicfg)
- [Where the configuration is kept](#where-it-is-kept)

## The commands

| Command | What it does |
|---|---|
| `config` | shows the SAVED configuration: what LOKI starts with next time, your changes included. Says so if they are not stored yet or need a restart |
| `config running` | shows the RUNNING configuration: what LOKI was started with |
| `config device add <kind> <thumbwheel>` | adds a controller, terminal line or printer |
| `config device remove <kind> <thumbwheel>` | takes it out, and its images out of the configuration. The files stay on the SD card |
| `config image <kind> <controller> <drive> <file>` | puts an image file in a drive, at once if the controller is running. `-` as the file takes the image out |
| `config memory <start> <size>` | makes LOKI a memory card; both numbers in words |
| `config memory off` | no memory card |
| `config save` | stores the configuration in LOKI. Refused while the ND-100 uses LOKI's memory |
| `config save force` | stores it in any case |
| `config restart` | restarts LOKI with what is stored. Changes that are not stored are lost |
| `config sd-save` | writes the configuration to `/loki.cfg` on the SD card |
| `config sd-load` | reads `/loki.cfg`; `config save` then keeps it |
| `config defaults` | the factory setting, without images; `config save` then keeps it |
| `config help [word]` | help, with the commands for each job |

**The numbers.** In `config image scsi 0 4 BACKUP.TAP`:

| Word | What it is |
|---|---|
| `scsi` | the kind of controller |
| `0` | **which controller** of that kind: its thumbwheel, the same number as in `config device add scsi 0`. On ND's own cards it is a number switch; it decides the address. The first controller is 0, the second 1 |
| `4` | **which drive** on that controller, counted from 0. On SCSI it is the SCSI ID, 0 to 6 (7 is the controller itself); use the one SINTRAN is set up for |
| `BACKUP.TAP` | the file on the SD card |

So `config image scsi 0 0 DISC.IMG` is the drive with SCSI ID 0 on SCSI controller 0, and
`config image floppy 1 2 X.IMG` is the third drive of the second floppy controller. LOKI answers in words, for
instance `scsi controller 0, SCSI ID 4: BACKUP.TAP`, so you can see that it went where you meant.
Terminals and HDLC links have no drives, and count from 1: `config device add terminal 5`, `config device add hdlc 1`.

A number that starts with `0` and has more digits is octal, as ND writes addresses; any other is decimal.

## How to ...

Each job starts from the **factory setting**: terminals 1 to 4, line printer, one floppy controller and one
SMD controller, no images, no memory. Stop SINTRAN before `config save` and `config restart`: LOKI answers
nothing on the ND bus for that time.

### Change a diskette or a disc

```
config image floppy 0 0 SINTRAN.IMG
config image smd 0 0 PACK1.IMG
config save
```

Floppy controller 0, drive 0, and SMD controller 0, drive 0 ([the numbers](#the-commands)). The image is changed
at once, without a restart; `config save` keeps it over a power cut. Files are looked up in the folder of
their kind (`/floppy`, `/smd`, `/wd`, `/scsi`); a name that starts with `/` is a whole path. No spaces in the
name, at most 63 characters. `dos` and then `dir /smd` shows what is on the card.

Take an image out:

```
config image smd 0 0 -
```

For diskettes there is a shorter way: `floppy 0 GAMES.IMG`, or `floppy` alone for a list to pick from.
Let SINTRAN release the directory before you change a disc it is using. **One file can be in one
drive only**: two drives would write over each other, so LOKI refuses the second. To move an image, take it out of
the first drive and then put it in the other.

### Add a second floppy controller

```
config device add floppy 1
config image floppy 1 0 TOOLS.IMG
config save
config restart
```

That is floppy controller 1, drive 0. It answers at IOX 1570. On the console its drives are `1:0` to `1:3`: `floppy 1:0 OTHER.IMG`.

### Use SCSI discs and a tape

Make an empty tape first: `dos`, then `mktape /scsi/BACKUP.TAP 60` for 60 MB, then `exit`. Then:

```
config device add scsi 0
config image scsi 0 0 DISC.IMG
config image scsi 0 4 BACKUP.TAP
config save
config restart
```

That is SCSI controller 0, with a disc at SCSI ID 0 and a tape at SCSI ID 4. A name that ends in `.tap` gives a tape drive, any other name a disc.
Another image of the same
sort goes in without a restart. An ID that had no drive, or changing a disc for a tape, needs save and restart.

More in [STORAGE-AND-MEDIA.md](STORAGE-AND-MEDIA.md).

### Start the ND-100 from a disc

At the ND-100's `#` prompt, or with the load switch on the CPU card:

| Disc | Type | Switch position (load and run) |
|---|---|---|
| SCSI | `21560&` | 9 (ND-110 and ND-120) |
| SMD | `21540&` | 12 |
| Winchester | `20500&` | 13 |
| Diskette | `1560&` | 14 |

**SCSI starts through the floppy controller's address, 1560.** That is how ND did it: their SCSI card has a floppy
controller on it too, and that half hands the ND-100 a small program that reads the disc. LOKI does the same. It needs:

- SCSI controller 0 **and** floppy controller 0 in the configuration (`config device add floppy 0`). No diskette is needed,
  and `1560&` still starts from one.
- The disc at **SCSI ID 0**. ND's program asks no other.
- No other card in the machine at 1560 or 144300.

### Use a Winchester disc in place of the SMD disc

```
config device remove smd 0
config device add winchester 0
config image winchester 0 0 WD0.IMG
config save
config restart
```

Leave out the first line to have both. The size of the file decides which drive it is; the sizes are in
[STORAGE-AND-MEDIA.md](STORAGE-AND-MEDIA.md).

### Add more terminals

```
config device add terminal 5
config device add terminal 6
config device add terminal 7
config device add terminal 8
config save
config restart
```

Eight is the most. Line 1 is the first `device terminal` that `config` lists, line 2 the second, and so on. Reach
a line with telnet to LOKI over the Wi-Fi, or from the USB console with `advanced on` and `connect 2`.

Terminal 1 (IOX 300) is the ND-100's own console. If the machine already has one, take LOKI's out:

```
config device remove terminal 1
```

### Link to another ND machine with HDLC

```
config device add hdlc 1
config save
config restart
```

HDLC thumbwheels are 1 to 5, not 0. There is room for two; the first in the list is channel 0, the second
channel 1. Then say where the channel goes: one end waits for a call, the other calls it.

```
network hdlc 0 listen 5001
network restart
```

```
network hdlc 0 dial 192.168.1.50 5001
network restart
```

`network` shows each line and whether it is connected, `network help hdlc` explains the rest.

### Give the ND-100 more memory

The machine has 1M words of its own, and LOKI shall give it 512K words after them:

```
config memory 04000000 02000000
config save
config restart
```

| Size in words, octal | | |
|---|---|---|
| `0040000` | 16K words | 32 KB (the smallest step) |
| `0400000` | 128K words | 256 KB |
| `01000000` | 256K words | 512 KB |
| `02000000` | 512K words | 1 MB |
| `04000000` | 1M words | 2 MB (the most) |

Start and size are multiples of 16K words. The memory **must not cover an address where another memory card
answers**. It works only in a firmware built for the real ND bus (`NDM_BUS_PIO`). Its contents are lost when
LOKI restarts, so do that only with the ND-100 stopped. Take it away again:

```
config memory off
```

### Save, or undo

```
config save
config restart
```

To undo changes you have not saved, type only `config restart`.

### Back up, or set up another LOKI the same way

```
config sd-save
```

This writes `/loki.cfg` on the SD card, a text file you can also edit on a PC. On the other LOKI, with that card in it:

```
config sd-load
config save
config restart
```

### Start again from the factory setting

```
config defaults
config save
config restart
```

This takes all images out of the drives of the saved configuration. The files stay on the card.

## Devices and addresses

The thumbwheel is the switch on ND's own card; it decides the address. Two of a kind must have different ones, and
no other card in the machine may have the same address.

| Kind | Thumbwheel | IOX address (octal) | Drives | Room in LOKI |
|---|---|---|---|---|
| `terminal` | 0-51 (0 and 1 are the same address) | 300, 310, 320 ... from thumbwheel 1 | - | 8 lines |
| `lineprinter` | 0-1 | 430, 434 | - | 1 |
| `tape` (paper tape reader) | 0-1 | 400, 404 | - | not in this firmware: left out |
| `floppy` | 0-1 | 1560, 1570 | 0-3 | 2 controllers |
| `smd` | 0-3 | 1540, 1550, 540, 550 | 0-3 | 1 controller |
| `winchester` (or `wd`) | 0-1 | 500, 510 | 0-1 | 1 controller |
| `scsi` | 0-3 | 144300, 144400, 144500, 144600 | 0-6, the SCSI ID | 1 controller, 4 discs and 1 tape |
| `hdlc` | 1-5 | 1640, 1660, 1700, 1720, 1740 | - | 2 |
| memory | start and size | - | - | 1M words (2 MB) |

If the configuration asks for more than there is room for, LOKI says so when you change it, and builds the
first ones in the list. At most 16 devices and 16 images in one configuration, 12 images open at once.

## When a change takes effect

| Change | Takes effect |
|---|---|
| image (`config image`, `floppy`) | at once |
| device, thumbwheel, memory | after `config save` and `config restart` (or a power cycle) |

SINTRAN is not told about any of it, and it must itself be set up for the devices you add. After a device or
memory change restart SINTRAN too. LOKI reminds you as long as the saved and the running configuration differ, and
as long as there are changes that are not saved.

## Messages and what to do

| Message | What to do |
|---|---|
| `refused: no such controller (add the device first)` | an image needs its controller: `config device add ...` first |
| `refused: a device of this kind already uses that address` | take another thumbwheel; the table above has them |
| `'xyz' is not a kind of device` | the message lists the kinds |
| `not done: X.IMG is already in ...` | that file is in another drive, which the message names. Take it out there first. Nothing was changed |
| `media: X.IMG is already in ...` at start | the configuration (from the card, or an older LOKI) has one file in two drives; the second is left empty |
| `cannot open X.IMG` | the file is not on the card, or not in the folder of its kind. The name stays in the configuration; LOKI tries again at the next start |
| `room for ... (the rest are left out)` | more controllers than LOKI has room for: remove some |
| `refused: memory start and size must be multiples of 040000 (16K words)` | the numbers are in words, and octal only when they start with `0` |
| `NOT saved: the ND-100 is using LOKI's memory right now` | stop the ND-100, or `config save force` |
| `(unsaved: ...)` | `config save` keeps the change over a power cut |
| `Devices or memory differ from what LOKI is running` | `config save`, `config restart`, then restart SINTRAN |
| the ND-100 does not see a device | `config running` must list it. No other card may have its address. SINTRAN must be set up for it |
| a drive is not ready | `config running` lists the images at the end: is there one for that drive? |

## The file /loki.cfg

One line per item, `#` starts a comment. Numbers that start with `0` are octal. It is the same text that `config` shows.

```
# LOKI configuration
device terminal 1
device terminal 2
device lineprinter 0
device floppy 0
device smd 0
memory 04000000 04000000      # start, size in words (octal), 16K-word steps
image floppy 0 0 SINTRAN.IMG  # kind, controller, drive, file
image smd 0 0 SMD0.IMG
```

- `device <kind> <thumbwheel>`, `memory <start> <size>` or `memory off`, `image <kind> <controller> <drive> <file>`:
  the same words and limits as in the commands.
- A line that is wrong is skipped, and LOKI says which and why.
- An old `/ndm.cfg` line `floppy.0 = X.IMG` is read as thumbwheel 0.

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
been measured; the whole `config save` command took about 0.1 s on the rev1 board. Both
run the write with the other core held off (`flash_safe_execute`), and `config save` reads the record back.

**Not while the ND-100 uses LOKI's memory.** With a `memory` line in the running configuration, both
first watch that memory for one second. If anything reads or writes it, nothing is written: `config save` says
so, and `config save force` saves anyway. The board has no wire that says the ND-100 is running, so a
program that leaves LOKI's memory alone for that second is not noticed. Tried on the rev1 board with
disc transfers going into that memory, not with an ND-100.

Code: `src/config/ndm_config.{c,h}` (text form, checks; host-tested by
`host_config`), `src/config/ndm_config_cmd.c` (boot order and the `config`
command) and `src/config/ndm_config_help.c` (`config help`), both host-tested by
`host_config_cmd`, which also types every command of the help and of "How to ..." above,
and `src/config/ndm_config_fw.{c,h}`
(the flash, SD card, console and restart it uses, as the table in
`src/config/ndm_config_port.h`). Devices are built from it in `src/bus/nd_devices.c`;
`nd_devices_can_build()` there says what is left out.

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
