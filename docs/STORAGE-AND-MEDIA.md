# Storage and media

SD card, DMA and the PSRAM cache, the media manager, NDFS, and what ND's disc test program asks of the SMD controller.

## Storage, DMA & cache

Multiple emulated devices (floppy, SMD, SCSI, HDLC) may DMA / read blocks at the
same time. The firmware must not crash or return wrong data. This part is how
that is architected, and how it is *tested with tests that actually enforce*
simultaneous access.

## 3.1 The three shared singletons

There is **exactly one** of each, in `src/bus/nd_devices.c`, and **every**
controller core is initialised with pointers to them. No controller ever gets its
own engine or queue, and no controller ever calls `hal->dma_*` or FatFs directly.

- **`nd_dma_engine` — the single bus master.** FIFO-arbitrated; one DMA word in
  flight at a time over the one physical bus. A driver submits a word/block move and
  is messaged back on completion, mirroring `ND_DMA_MASTER`'s client port.
- **`nd_storage_queue` — the single block-I/O queue.** Serialises block requests
  from all devices onto the single SD/FAT stack, one at a time, FIFO — same reason
  the DMA engine serialises the bus.
- **`nd_core1_bridge` — the core-1↔core-0 bridge.** The ONLY cross-core hand-off.
  The FIFOs themselves never cross cores.

```c
static nd_dma_engine    g_dma_engine;   // ONE shared bus master
static nd_storage_queue g_floppy_q;     // per-controller queue (feeds the one SD)
static nd_floppy_dma    g_floppy;
static nd_storage_queue g_smd_q;
static nd_smd           g_smd;
```

### The invariant (must hold forever)

> There is exactly one `nd_dma_engine` and every controller core is initialised
> with a pointer to it; each controller inits its own `nd_storage_queue`, but all
> queues feed the ONE global core-0 SD worker (one op in flight), so the SD stays
> serialised while `info()`/read/write route to the right image.

Enforced structurally (the `static` singletons) and by assertion — every registered
device's engine pointer equals `&g_dma_engine`.

### The concurrency model

- **Core 1** ticks `nd_dma_engine_tick()` and each controller's
  `nd_storage_queue_tick()` once per bus-loop pass, plus each device's `tick()`. All
  driver phase machines and both FIFOs advance on the same core — submission and
  completion are ordinary same-core calls, no lock on the hot path.
- A driver that wants a block does: submit a **storage** request (fill/drain its
  local block buffer) → on completion submit a **DMA** request (move that block
  to/from ND memory) → on completion, next block or status write-back + IRQ. Two
  drivers interleave naturally because both FIFOs are single-in-flight: the second
  driver's request simply queues.
- **Core 0** owns FatFs + the block cache and answers storage requests via
  `nd_core1_bridge` (SPSC rings).

### The bridge routing detail

Each controller inits its `nd_storage_queue` with a per-controller storage-dev whose
`ctx` carries the `ndm_ctrl` (floppy, smd, …). `stor_start` stamps the request with
`m.ctrl`; the core-0 handler calls `ndm_media_read/write((ndm_ctrl)sm.ctrl, …)`;
`stor_info` (a synchronous size/attached/read-only query, SRAM-only, safe on core 1)
routes by the same ctx. **All devs share the ONE global in-flight slot
(`g_pending_id`)**, so the single SD/FatFs stack stays serialised no matter how many
controllers' queues feed it. No NDDeviceCore change — nd-120 is unaffected. The
bridge also carries a printed byte (line-printer `[LP]`) core 1 → core 0, and a
monotonic `nd_core1_bridge_io_count()` op-counter (every block op, independent of
`iolog`) that drives the LED activity machine ([Observability](OBSERVABILITY.md)).

## 3.2 How the sharing is guarded

- **Two controllers at once.** `test_multicontroller.c` in NDDeviceCore puts two drivers through one shared
  engine and queue, with guard words around the buffers: never two DMA words started at the same time, no
  data in the wrong buffer, requests in order. On the board, 12 minutes of floppy and SMD transfers and
  writes at once ran without a fault.
- **The engine's own links.** `nd_devices_check_integrity` checks the DMA queue's pointers while the
  firmware runs (`guard on|off`), and a watchpoint in the processor (`nd_watchpoint`, shown in `info`)
  stops on a write to them by anything else. The `stress` command starts floppy transfers as fast as it
  can to provoke it: tens of millions of rounds, nothing found.

## 3.3 The PSRAM write-through block cache (`src/fs/ndm_blockcache.{c,h}`)

A core-0 layer BELOW the `nd_storage_dev` seam, transparent to every device driver.

- **Geometry:** cache line = one ND page (`NDM_BCACHE_LINE_BYTES` = 2048 B) keyed by
  `(ctrl, unit, page)`. Fully-associative, LRU eviction. Line DATA in a **128-line
  PSRAM pool** (256 KiB of the 8 MB) via `__uninitialized_psram`; per-line METADATA
  in SRAM. No PSRAM (or a PSRAM-less host build) → a small SRAM-fallback pool; if
  even that is unwanted the cache disables to a transparent **pass-through** (still
  correct, just uncached). PSRAM is enabled only after `psram_is_available()`
  confirms it came up.
- **READ:** resident line → copy from PSRAM (no SD). Miss → fetch the page into a
  victim slot, then copy out. Exact-length semantics preserved (a request past the
  media fails, like `ndm_media_read`), so every covered page has enough valid bytes.
- **WRITE:** **write-through** — the backing store (`ndm_media_write` → FatFs) is
  written FIRST so an acknowledged write is never lost on power loss, then any
  resident line overlapping the range is patched (write-no-allocate: a non-resident
  page is left alone; a later read fetches the fresh bytes). No dirty write-back —
  simplicity + durability over raw speed, matching the commit-per-mutation stance
  used for ndfs.
- **Coherency caveat:** if a running ND OS also caches these blocks, our cache must
  not undercut it. Since we are the storage and the ND side sees only what we
  return, write-through keeps us authoritative. `ndm_media_write` additionally
  refuses while a unit is `active` (bus-bound to a live OS).
- **Concurrency:** the cache is touched ONLY by the core-0 storage worker, which
  handles one queued request at a time (the queue serialises), so it needs no locks
  — a *consequence* of the single-queue invariant, asserted not assumed. Media
  attach/eject invalidates the affected unit so a new image can't read stale lines.
- **Wiring:** the bridge calls `ndm_bcache_read/write` instead of `ndm_media_*`; the
  backing is injected as a vtable (`ndm_media_cache_arm()` wires it to
  `ndm_media_read/write/size`) so the cache host-tests with a RAM fake — no FatFs.
  `info` reports `BCACHE on <used>/<total> lines in PSRAM hits=.. misses=.. (..% hit)`.

## 3.4 Integrity + performance tools (in the `dos` shell, advanced mode)

- **`crc <file>`** — CRC32 + size of any FAT file, the before/after validation
  primitive.
- **`bench [ctrl] [unit] [kb] [iters]`** — times the *same* read path the bridge
  uses (`ndm_bcache_read`) three ways: **cold** (invalidate → all misses → SD),
  **warm** (repeated → all hits → PSRAM), **bypass** (cache off → every read → SD);
  reports µs/pass, MB/s, and the warm-vs-bypass speedup. Uses a runtime bypass toggle
  (`ndm_bcache_set_bypass`) so it is a true A/B. Measured live: **warm 20.3 MB/s vs
  bypass 1.8 MB/s = 11.2×** on both SMD and floppy.
- **`soak [min] [ctrl] [unit]`** — cache READ+WRITE integrity torture that PROVES the
  image is not corrupted: baseline whole-file CRC (raw SD); churn a small RESTORED
  scratch window (each write read back = coherency; periodic invalidate+re-read =
  durability); eviction-stress random image sectors read twice and compared; then
  restore the scratch window and re-CRC → **final CRC == baseline CRC ⇒ file
  byte-identical**. Verified live: **10 min on the 75 MB SMD image = 30 998 writes /
  92 994 reads, 0 mismatch / 0 durability / 0 consistency fails, CRC `a0127939` ==
  `a0127939`, no crash.**

### Checksums between LOKI and the SD card

Every command and every 512-byte block carries a checksum (CRC-7 and CRC-16 of the SD standard), both ways.
At start LOKI tells the card to check what it receives (CMD59) and finds out whether it does, with a command
whose checksum is wrong on purpose. What was damaged on the way is refused by the side that receives it and
sent again, three tries in all; then the read or write fails. A damaged block is never stored and never handed on.
`dos` shows it:

```
CHECKSUM  both ways, 0 damaged on the way since start
```

A number that grows means a bad contact or a bad card. A card that does not know the command works as before;
the line then says that writes are not checked. Code: `src/fs/sd_proto.c`, test `host_sd_proto`. On the rev1 board a
firmware that spoiled the checksum of every 50th block had 1368 blocks refused in 32 MB, and the file was right.
The cost: writing 16 MB goes about 4 % slower (457 against 477 KB/s).

## 3.5 Test & validation strategy

Tests must **enforce** simultaneous contention, not merely allow it. Three layers:

1. **Host unit tests** (NDDeviceCore `test/` + `test/host/`, ctest). Two real driver
   cores through ONE shared engine + queue, kicked on the same tick with distinct
   patterns/regions; drive the fake HAL so B submits while A is in flight and assert
   the engine never has two `dma_start`s outstanding; assert no cross-contamination,
   FIFO fairness, error isolation; and the cache tests (read-after-write from cache,
   write visible in the backing immediately, no cross-unit leakage, eviction refetch).
   Each is negative-tested — a test never seen to fail is not a test.
2. **The ND-120 simulation (nd-120).** The same C cores on the ND-120's Verilog bus, one
   controller at a time. Two at once has not been run there.
3. **On the board.** Register floppy + SMD, mount images on both, script concurrent
   transfers (the virtual harness can inject overlapping `floppytest`/`smdtest`), plus
   the `soak`/`bench` above. Passing on a PC says nothing about
   the two processors of the real chip working at the same time.

## 3.6 What this does NOT change

NDDeviceCore stays pico-sdk-free — the cache, bridge, engine wiring and cross-core
plumbing all live in LOKI's `src/`. The device cores only ever see the
`nd_dma_engine` / `nd_storage_queue` / `nd_bus_hal` seams, identical across the
firmware, the Verilator gate and the host tests.

## 4. Media manager

The core-0 storage backend that maps disk-image FILES on the SD card to emulated
controller UNITS, lets you hot-swap them, and serves block read/write to the device
cores (through the block cache and bridge of §3).

### 4.1 The model

```
┌────────────┬───────┬──────────────────────────────┬────────────┬──────────┐
│ controller │ units │ folder / default image       │ hot-swap   │ status   │
├────────────┼───────┼──────────────────────────────┼────────────┼──────────┤
│ floppy     │ 0-3   │ /floppy/FLOPPY0.IMG … 3       │ YES (main) │ live     │
│ smd        │ 0-3   │ /smd/SMD0.IMG … 3             │ rarely     │ live     │
│ scsi       │ 0-6   │ /scsi/SCSI0.IMG … 6           │ tapes: YES │ live     │
│ wd (winch) │ 0-1   │ /wd/wd0.img … 1               │ rarely     │ live     │
└────────────┴───────┴──────────────────────────────┴────────────┴──────────┘
```
- One media SLOT per controller instance (kind + thumbwheel), so two floppy
  controllers have their own images. `ndm_ctrl`: `NDM_CTRL_FLOPPY=0,
  NDM_CTRL_SMD, NDM_CTRL_SCSI, NDM_CTRL_WD` (the thumbwheel-0 controllers),
  then `NDM_CTRL_FLOPPY_TW1, NDM_CTRL_SMD_TW1..TW3, NDM_CTRL_WD_TW1,
  NDM_CTRL_SCSI_TW1..TW3`.
  `ndm_media_slot(kind, tw)` finds one. Unit counts are what the device cores
  select: floppy 4 drives (2 select bits), `ND_SMD_MAX_UNITS` 4,
  `ND_WD_MAX_UNITS` 2.
- The open files come from a fixed pool of `NDM_MEDIA_OPEN_MAX` (12) FatFs
  file objects, not one per unit: each holds a 512-byte buffer.
- Folder is **lowercase** and named by controller; default filename is
  `<PREFIX><unit><ext>`. Case split: floppy/smd/scsi use `FLOPPY0.IMG` (upper,
  `.IMG`); wd uses `wd0.img` (lower, `.img`). FAT is case-insensitive (FatFs LFN) so
  this is cosmetic, but the DEFAULTS follow those names.
- Each controller is a static descriptor (folder, prefix, ext, unit count).

**Winchester.** The 3041 controller with two drives. It is not in the factory configuration:

```
config device add winchester 0
config image winchester 0 0 /wd/wd0.img
config save
```

The size of the image decides what drive it is, by SINTRAN's own list of layouts:

| Image size (bytes) | Drive | Heads | Sectors | Cylinders |
|---|---|---|---|---|
| 14155776 | DISC-14MB | 3 | 12 | 384 |
| 22302720 | DISC-21MB | 3 | 12 | 605 |
| 22947840 | DISC-23MB | 3 | 9 | 830 |
| 28256256 | DISC-28MB | 3 | 9 | 1022 |
| 45895680 | DISC-45MB (Micropolis 1304) | 6 | 9 | 830 |
| 75350016 | DISC-74MB (Micropolis 1325) | 8 | 9 | 1022 (the drive has 1024) |

An image may be up to 2% shorter than its layout; one in between gets the largest layout that fits, one smaller than all
of them the last.

**SCSI: discs and tapes.** A unit is a SCSI ID, 0 to 6. The name of the image decides what drive the ID gets when LOKI
starts: a name ending in `.tap` gives a tape drive (Tandberg TDC 3600), any other name a disc, no image no drive. There
is room for one SCSI controller with 4 discs and 1 tape. An image can be changed while LOKI runs, but a tape image in a
disc drive, or the other way round, counts as an empty drive until the configuration is saved and LOKI restarted.

```
config device add scsi 0
config image scsi 0 0 /scsi/SCSI0.IMG
config image scsi 0 4 /scsi/BACKUP.TAP
config save
```

A disc image is the disc's blocks of 1024 bytes in order. A tape image is a `.tap` file as the SIMH emulator uses:
each block with its length before and after it, a length of 0 for a filemark. Make an empty one with `mktape` in `dos`.
Its size is the length of the tape; the file does not grow. The ND-100's ERASE command only puts the end mark at the
start of the tape: the old data can no longer be read by the drive, but it is still in the file.

### 4.2 Architecture — one reusable core, thin front-ends

**All logic lives in `ndm_media` (`src/fs/ndm_media.{c,h}`, core 0).** The console
sub-shell is a thin translator; it never duplicates attach/list/block logic. The device cores never touch FatFs — they go through
`nd_storage`, whose core-0 worker calls `ndm_media_read/write` (via the block cache).

### 4.3 The reusable API (`ndm_media.h`)

```c
#define NDM_NAME_MAX 64     /* 8.3 is enough, but LFN images exist */

/* attachment / discovery */
int  ndm_media_list  (ndm_ctrl ctrl, char names[][NDM_NAME_MAX], int max);
bool ndm_media_attach(ndm_ctrl ctrl, uint8_t unit, const char *filename);  /* closes current first; reports to the change hook */
bool ndm_media_eject (ndm_ctrl ctrl, uint8_t unit);                        /* reports to the change hook */
bool ndm_media_elsewhere(ndm_ctrl ctrl, uint8_t unit, const char *filename, char *where, size_t n); /* in another drive? then attach refuses */
bool ndm_media_attach_quiet(ndm_ctrl ctrl, uint8_t unit, const char *filename); /* boot: no hook */
void ndm_media_set_change_hook(ndm_media_change_fn fn);  /* the configuration records swaps */
int  ndm_media_slot(const char *kind, uint8_t tw);        /* slot of a controller, or -1 */
void ndm_media_lock(void); void ndm_media_unlock(void);   /* core-0 tasks: see CONFIGURATION.md */
const char *ndm_media_attached(ndm_ctrl ctrl, uint8_t unit);               /* folder-relative name, or NULL */

/* block IO (nd_storage backend + diagnostics) - BYTE-POSITION addressed.
 * The DEVICE core owns geometry (CHS->byte offset); media just moves bytes. */
bool     ndm_media_read (ndm_ctrl ctrl, uint8_t unit, uint32_t pos, uint8_t *buf,       uint32_t len);
bool     ndm_media_write(ndm_ctrl ctrl, uint8_t unit, uint32_t pos, const uint8_t *buf, uint32_t len);
uint32_t ndm_media_size (ndm_ctrl ctrl, uint8_t unit);   /* file length, 0 if empty */
bool     ndm_media_present (ndm_ctrl ctrl, uint8_t unit);
bool     ndm_media_readonly(ndm_ctrl ctrl, uint8_t unit);
bool     ndm_media_writable(ndm_ctrl ctrl, uint8_t unit);  /* not ro AND not active */

/* write lock: a unit bound to a live OS refuses writes */
void ndm_media_set_active(ndm_ctrl ctrl, uint8_t unit, bool active);
bool ndm_media_active    (ndm_ctrl ctrl, uint8_t unit);

/* config + introspection + cache */
void ndm_media_config_load(void);   /* first boot only: import the old /ndm.cfg */
void ndm_media_config_save(void);   /* write the old /ndm.cfg format */
const char *ndm_media_ctrl_name(ndm_ctrl ctrl);    /* "floppy", "smd", … */
const char *ndm_media_ctrl_folder(ndm_ctrl ctrl);  /* "/floppy", … */
uint8_t     ndm_media_ctrl_units(ndm_ctrl ctrl);   /* 4, 4, 7, 2, ... */
void        ndm_media_cache_arm(void);             /* wire the PSRAM block cache (section 3.3) */
```

**State per (ctrl, unit):** attached filename, an open `FIL` (kept open while
attached so block I/O is a seek+read, not an open per request), size, read-only
flag, `active` flag. Media holds ONE `ndm_fs` (ref-counted FAT mount) reference the
whole time any image is open. **Trade-off:** keeping the `FIL` open is fast, but a
live handle blocks a clean card pull — `eject` and card-swap must close first.

`ndm_media_read`/`write` are `f_lseek` + `f_read`/`f_write`; writes `f_sync`
immediately (writes are rare) and are refused when the unit is read-only OR
`active`.

### 4.4 Path resolution, defaults, config

- `attach(ctrl, unit, "GAMES.IMG")` → `/floppy/GAMES.IMG` (folder from the
  descriptor). A leading `/` is used verbatim as an absolute path.
- **The images come from the LOKI configuration** (flash, `/loki.cfg`;
  see [CONFIGURATION.md](CONFIGURATION.md)). `/ndm.cfg` and the default names
  below are read only on a first boot, when neither holds a configuration,
  and are then recorded in it.
- **Default names (`ndm_media_apply_defaults`):** `/<folder>/<PREFIX><unit><ext>`
  for the thumbwheel-0 controllers; if that file exists it is attached, else
  the unit stays empty. Missing folder → all that controller's units empty.
- **`/ndm.cfg`** (old format) — simple `key = value`, one per line, `#` comments, filename-only
  values (folder implied):
  ```
  # LOKI media config
  floppy.0 = FLOPPY0.IMG
  smd.0    = SMD0.IMG
  # unlisted units use their default image if present, else stay empty
  ```
  No longer written on attach/eject; swaps go into the configuration. The pure line parser
  is `src/fs/ndm_media_parse.c` (`ndm_media_parse_cfg_line`), host-tested by
  `host_media_parse`.

### 4.5 The `floppy` console sub-shell

Enters a mode (like `dos`/`debug`), reusing `console_enter_mode`; shows status on
entry. Commands: `list`/`ls`, `status`, `attach <drive> <index|filename|->` (index
resolves against the last `list`, or by filename; `-` ejects), `eject <drive>`,
`dump`, `help`, `exit`. A drive is `0`-`3`, or `1:0`-`1:3` on a second floppy
controller. `floppy <drive> <image>` at the main prompt swaps in one line.

```
ndm> floppy
 floppy 0    FLOPPY0.IMG          (1261568 bytes)
 floppy 1    <empty>
 floppy 2    <empty>
 floppy 3    <empty>
floppy> list
 images in /floppy:
    1  FLOPPY0.IMG
    2  GAMES.IMG
floppy> attach 0 2            # by list index …
floppy> attach 1 SINTRAN.IMG  # … or by filename
floppy> eject 1
floppy> exit
ndm> floppy 0 GAMES.IMG       # the same swap in one line
```

Only `floppy` gets a sub-shell (the hot-swap case). SMD and winchester images
are set with `config image <kind> <tw> <unit> <file>` (same `ndm_media` calls).

### 4.6 Block IO ↔ nd_storage ↔ the device cores

Device cores run on **core 1** and never call FatFs. They submit block read/write
through `nd_storage` (async submit → completion), whose core-0 worker
(`nd_core1_bridge_service`) calls `ndm_bcache_read/write` → `ndm_media_read/write`
(§3). Each registered device knows its `(ndm_ctrl, unit)`; the bridge routes a
request to that pair. Positions are BYTE positions (`lba × block_size`); block size
is the driver's business (SMD 1024 B/sector; floppy 512 vs 1024 by image size).

### 4.7 From the ESP32

The link has message numbers for listing, attaching and ejecting images (`MEDIA_*`, group 0x30 in
[COMPANION-LINK.md](COMPANION-LINK.md)). They are not built: images are changed on the console, and files
are moved with FTP.

## 5. NDFS: looking inside an ND disc image

`dos`, then `ndfs <file>`, opens a disc image on the SD card and shows the ND file system in it. The file
system code is the C library of [norskdata-ndfs](https://github.com/RetroCoreLabs/norskdata-ndfs), a
submodule in `lib/norskdata-ndfs`, used unchanged. LOKI's part is `src/ndfs/ndm_ndfs.c`. CMake option
`NDM_ENABLE_NDFS` (on by default, needs `NDM_ENABLE_FAT`).

**Commands** in the `ndfs` shell: `info`, `dir`, `type`, `copyout`, `copyin`, `delete`, `rename`, `users`,
`useradd`, `userdel`, `quota`, `friends`, `friendadd`, `frienddel`, `boot`, `sintran`, `xat`, `chmod`, `help`, `exit`
([Console reference](CONSOLE-REFERENCE.md)).

**An image in an emulated drive is refused**: eject it first. The controller and the library would
otherwise both write to the same file, and each keeps parts of it in memory.

### 5.1 How it reads and writes

- The image is never loaded into memory. The library asks for single pages of 2048 bytes through two
  functions of ours, one that reads a page and one that writes one, and keeps 8 pages (16 KB) in a cache
  of its own. So a 75 MB disc opens as well as a diskette.
- **Written at once.** Each changed page goes to the file and the file is flushed (`f_write`, `f_sync`)
  before the command ends. Power lost between two commands loses nothing. Power lost in the middle of one can
  leave that change half done.
- A failed read or write of the card ends the command with an error.
- **One user, on core 0.** Reading a page changes the library's cache, so two tasks may not use one open
  image. Only the console task does, and core 1 never.
- Page numbers are 32 bits: an image may be up to 4 GB.

### 5.2 Memory

What takes memory is the list of what is on the disc, not its size: the map of free pages (one bit a page),
the files (at most 16384) and the users (at most 256). That is 94 KB for a 75 MB SMD disc and 58 KB for a
diskette, measured on the board. It comes from a heap of 4 MB in the module's PSRAM
(`src/ndfs/ndm_psram_heap.c`), or from the ordinary heap if there is no PSRAM. The library's `malloc` and
`free` are pointed at that heap when its files are compiled (`CMakeLists.txt`).

## 6. What DISC-TEMA asks of the SMD controller

DISC-TEMA is ND's own disc test program. This is what it checks, bit by bit, and so what an emulated SMD
controller must do. What LOKI's controller answers today: [Testing](TESTING.md), "What ND's programs say".
Where it differs from the card on purpose: NDDeviceCore's
[list of limits](https://github.com/RetroCoreLabs/NDDeviceCore/blob/main/docs/limitations.md).

### Sources

- [ND-830005.3 EN, Test Program Description for ND-100/110](https://github.com/RetroCoreLabs/NDInsight/blob/main/Reference-Manuals/ND-830005.3%20EN%20Test%20Program%20Description%20for%20ND-100-110.md), chapter 5 "DISC-TEMA".
- [nd100x `src/devices/smd/deviceSMD.c`](https://github.com/RetroCoreLabs/nd100x/blob/main/src/devices/smd/deviceSMD.c), the emulator the controller was ported from.
- To run it: the floppy with the test programs, `disc`, disc type `DISC-75MB-1`, command `FUNCTION`
  ([Testing](TESTING.md), "nd100x without a window").

### How the bits are numbered
DISC-TEMA log strings use a **`b` suffix meaning the bit index is OCTAL**; convert octal→
decimal to index the status word. Confirmed anchors: `16b`=dec 14=on-cylinder; `13b`=dec 11
(status DMA-chan err / seek-cond seek-error); `7b`=dec 7=hardware error.

Status word (dec bits): 0 int-en, 1 err-int-en, **2 active**, **3 finished**, **4 OR-of-
errors(5..13)**, **5 illegal load**, **6 timeout**, **7 hardware error**, **8 address
mismatch**, 9 CRC, 10 compare err, 11 DMA-chan err, 12 abnormal completion, **13 disc-unit-
not-ready**, **14 on-cylinder**, 15 15MHz/ECC marker. Decodes: `040010`=on-cyl+finished
(clean); `040070`=on-cyl+illegal-load+OR+finished; `040474`=+addr-mismatch+active.

Seek-condition word: b0-7 seek-complete mask, b8-10 unit selected, **b11 seek error (cleared
only by M7 RTZ)**, b12 isSMD15MHz, b13 ECC correctable, b14 ECC parity, b15 address field.

### FUNCTION test sections (in order) — bit-level pass conditions
1. **Data-way-to-controller** — data-register write/readback round-trip.
2. **Memory Address Register** — load core addr (+1 HI/LO flip-flop), read back (+0); flip-flop resets on status read.
3. **Block Address Register** — load +3 (I: head/sector, II CWR=1: cylinder), read +6.
4. **Test-Mode** — control-word bit 3, internal DMA compare; clean status = `040010`.
5. **Status Register bits**:
   - **RTZ seek (M7):** on-cylinder (b14) must drop to 0 at seek start, return to 1 on arrival.
   - **Illegal-load cross-check:** when illegal-load (b5)=1, abnormal-completion (b12) must be 0.
   - **Write-Format (M5) wc=0o10000:** timeout (b6) must become 1.
   - **Read from NOT-specified unit (unit 4):** hardware-error (b7) must be 1 (and not-ready b13).
   - **Read parity:** CRC (b9) must be 1. **Read/Write overrun:** DMA-chan (b11) must be 1.
   - **Units 1-3 OFF:** not-ready (b13) must stay 1.
   - **Initiate-Seek (M4):** on-cylinder (b14) must be 0 immediately after start.
   - **15MHz/ECC marker (b15):** must be 1.
6. **Operation test** — real M0/M1 read/complement/write/reread; M6 seek-complete with no prior seek must clear active (b2).
7. **Read-Seek-Condition** — b8-10 = selected unit; b0-7 = 0 when no Initiate-Seek issued; after an illegal block address, **seek-error (b11) must be 1**.

### Cases where the manuals leave a question

- **A register written while the controller is active** ("illegal load"): status bit 5 and the sum bit 4 come
  on, active (bit 2) **stays on**, the written value is thrown away, bit 12 stays 0. Bit 5 belongs to that
  operation and is not kept until the next device clear.
- **A unit that does not exist (4–7)**: the unit number has 3 bits, but a controller has at most 4 drives.
  Such a unit is refused with hardware error (bit 7) and disc unit not ready (bit 13). It is not taken as
  unit 0–3.
- **The sum bit 4** includes bit 7.
- **On-cylinder (bit 14)** must go to 0 when a seek starts (M4) or a return to zero (M7), and back to 1 when the
  heads are there.
- **An illegal block address** sets seek error (bit 11 of the seek-condition word).

## 7. The SD card

### SD Card Support

The Olimex BB48R has a microSD slot on its underside, wired to the RP2350. LOKI adds nothing to it.

| Slot | RP2350 | SPI name |
|---|---|---|
| CLK | GPIO10 | SPI1_SCK |
| CMD | GPIO11 | SPI1_TX |
| DAT0 | GPIO24 | SPI1_RX |
| CD/DAT3 | GPIO9 | SPI1_CSn |

- The card is used over SPI, one data bit at a time: DAT1 and DAT2 reach no pin of the RP2350, so the
  faster 4-bit mode is not possible ([Hardware](HARDWARE.md), "The microSD slot is SPI only").
- 3.3 V, straight to the RP2350.
- The module's schematic has 10 kΩ pull-ups on the card's lines (R19–R23). The only parts list Olimex publishes
  is for the version without the slot and leaves them out, so whether they are fitted is not known for sure.
- Code: `src/fs/sd_spi.c` (the bytes), `src/fs/sd_proto.c` (the card's protocol), `external/FatFs` (the file
  system).
