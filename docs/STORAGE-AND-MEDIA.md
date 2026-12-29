# Storage and media

SD card, DMA and the PSRAM cache, the media manager, NDFS, and the SMD/ECC disk controller target.

## Storage, DMA & cache

*(Folds in the former `DMA-STORAGE-CONCURRENCY.md`. Status: the shared-resource
foundation, the multi-controller safety proof, and the PSRAM cache are all
IMPLEMENTED and live; the Verilator two-core DMA gate is the remaining nd-120 item.)*

Multiple emulated devices (floppy, SMD, SCSI, HDLC) may DMA / read blocks at the
same time. The firmware must not crash or return wrong data. This chapter is how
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
`iolog`) that drives the LED activity machine (chapter 5).

## 3.2 The gaps and their status

### GAP A — multi-controller contention **[CLOSED]**
Two controllers doing DMA + block I/O at once was untested. Now: a host enforcing
test (`test_multicontroller.c`, two synthetic drivers through ONE shared engine+queue
with canaries around the engine/queue/block buffers; asserts single-master — 0
`concurrent_start_attempts` — no cross-contamination, FIFO order) **plus** a 12-minute
concurrent SMD+floppy+write soak on the Olimex.

### GAP B — a known, masked cross-core race **[CLOSED — dead on SMP]**
There was a masked corruption of `g_dma_engine._head/_tail` (the DMA-FIFO links). It
is proven dead on the SMP firmware by three converging lines: a code trace (the FIFO
has single-core writers), a host test (logic sound), and hardware stress (the
`stress` command, tens of millions of tight iterations, GUARD clean, the DWT
write-watchpoint on `_head/_tail` silent). It was a bare-metal-era artifact. The
guard (`nd_devices_check_integrity`, `guard on|off`) and the DWT watchpoint
(`nd_watchpoint`, self-tested + shown in `info`) are **kept as regression
tripwires**, re-documented, not retired.

### GAP C — PSRAM write-through block cache **[CLOSED]**
See §3.3.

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
2. **Verilator system gate (nd-120).** Register two DMA-capable C cores sharing the
   one `NDCoreShim` bus master, drive both from OPCOM so their DMA cycles interleave
   against the REAL arbiter; assert both RAM regions correct and 0 corruption. Proves
   serialisation against real bus timing. **[nd-120 / other session's territory.]**
3. **Pico HIL.** Register floppy + SMD, mount images on both, script concurrent
   transfers (the virtual harness can inject overlapping `floppytest`/`smdtest`), plus
   the `soak`/`bench` above. A green host+Verilator result does NOT imply a green HIL
   result — the cross-core race in GAP B is exactly the kind of bug only HIL exposes.

## 3.6 What this does NOT change

NDDeviceCore stays pico-sdk-free — the cache, bridge, engine wiring and cross-core
plumbing all live in NDModulE `src/`. The device cores only ever see the
`nd_dma_engine` / `nd_storage_queue` / `nd_bus_hal` seams, identical across the
firmware, the Verilator gate and the host tests.

## 4. Media manager

*(Was `docs/firmware/04-media-manager.md`.)*

*(Contains the former `docs/design/MEDIA-MANAGER.md` (removed; in git history). Status: the `ndm_media` core, the `floppy`
sub-shell, block read/write and `/ndm.cfg` are IMPLEMENTED; the ESP32 front-end is
future.)*

The core-0 storage backend that maps disk-image FILES on the SD card to emulated
controller UNITS, lets you hot-swap them, and serves block read/write to the device
cores (through the block cache and bridge of chapter 3).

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
sub-shell and the future ESP32 handler are thin translators; they never duplicate
attach/list/block logic. The device cores never touch FatFs — they go through
`nd_storage`, whose core-0 worker calls `ndm_media_read/write` (via the block cache).

### 4.3 The reusable API (`ndm_media.h`)

```c
#define NDM_NAME_MAX 64     /* 8.3 is enough, but LFN images exist */

/* attachment / discovery (console + ESP32 front-ends) */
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

/* live/write lock (chapter 3): a unit bound to a live OS refuses writes */
void ndm_media_set_active(ndm_ctrl ctrl, uint8_t unit, bool active);
bool ndm_media_active    (ndm_ctrl ctrl, uint8_t unit);

/* config + introspection + cache */
void ndm_media_config_load(void);   /* first boot only: import the old /ndm.cfg */
void ndm_media_config_save(void);   /* write the old /ndm.cfg format */
const char *ndm_media_ctrl_name(ndm_ctrl ctrl);    /* "floppy", "smd", … */
const char *ndm_media_ctrl_folder(ndm_ctrl ctrl);  /* "/floppy", … */
uint8_t     ndm_media_ctrl_units(ndm_ctrl ctrl);   /* 4, 4, 7, 2, ... */
void        ndm_media_cache_arm(void);             /* wire the PSRAM block cache (chapter 3) */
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
- **The images now come from the LOKI configuration** (flash, `/loki.cfg`;
  see [CONFIGURATION.md](CONFIGURATION.md)). `/ndm.cfg` and the default names
  below are read only on a first boot, when neither holds a configuration,
  and are then recorded in it.
- **Default names (`ndm_media_apply_defaults`):** `/<folder>/<PREFIX><unit><ext>`
  for the thumbwheel-0 controllers; if that file exists it is attached, else
  the unit stays empty. Missing folder → all that controller's units empty.
- **`/ndm.cfg`** (old format) — simple `key = value`, one per line, `#` comments, filename-only
  values (folder implied):
  ```
  # NDModulE media config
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
(chapter 3). Each registered device knows its `(ndm_ctrl, unit)`; the bridge routes a
request to that pair. Positions are BYTE positions (`lba × block_size`); block size
is the driver's business (SMD 1024 B/sector; floppy 512 vs 1024 by image size).

### 4.7 ESP32-over-SPI front-end (future)

The link itself (wires, frames, delivery, the full message table) is drafted in
[COMPANION-LINK.md](COMPANION-LINK.md); the media messages below are its 0x30 group.

Rides the same SPI mux as terminals/HDLC. Reserve media message types, each a thin
wrapper over the same `ndm_media` calls: `MSG_MEDIA_LIST{ctrl}`,
`MSG_MEDIA_STATUS{ctrl}`, `MSG_MEDIA_ATTACH{ctrl,unit,name}`,
`MSG_MEDIA_EJECT{ctrl,unit}`. Because the logic is all in `ndm_media`, the ESP32
handler is ~one switch — no device or FAT code is touched to add remote swap.

Bus events go the other way, unasked: `MSG_BUS_MASTER_CLEAR{count}` when the ND raised
BMCL~ (master clear). Every emulated device is back in its power-on state and every
transfer was dropped, so a client drops or re-syncs its session (a terminal over TCP, a
media view). The RP2350 does not restart, so the link stays up. Source of the event:
`nd_mcl_listen()` in `src/bus/nd_master_clear.h`; see `docs/PIO-BUS-ENGINE.md`,
"Master clear (BMCL~)".

### 4.8 Open decisions (from the original design)

1. Winchester unit count: two drives, the controller has one select bit (`wd0`, `wd1`).
2. Read-only policy: honour a FAT read-only attribute, or a per-unit `attach -ro`
   flag? (Today: FAT open falls back to read-only if `FA_WRITE` fails.)
3. Byte-position addressing (chosen, matches the RetroCore C# oracle
   `ReadBlockFromStorage(unit,pos,byteCount)`) vs LBA×sector.

## NDModulE — NDFS module (embed norskdata-ndfs) design

*(Was `docs/design/NDFS-MODULE.md`.)*

**Status: ALL PHASES A–E DONE + HARDWARE-VALIDATED (2026-07-19).**
Integration complete in NDModulE: submodule `lib/norskdata-ndfs` @ `a0f2dc4`, ndfs-c compiled into
`ndmodule_core` (no stdio backend), and `src/ndfs/ndm_ndfs.c` — the FAT-file write-through backend,
the controller interlock, and the `ndfs <file>` DOS sub-shell exposing the WHOLE library: files
(info / dir / type / copyout / copyin / delete / rename), users (users / useradd / userdel / quota),
and permissions (friends / friendadd / frienddel). Validated on a real 1.26 MB floppy AND a **75 MB
SMD image** (both open via the block
seam; SMD `PACK-ONE`, 38400 pages, entered by system 100). The block-IO seam's promise holds: a
disk far larger than RAM mounts with only a few pages resident. **The PSRAM arena (decision 6) is
IMPLEMENTED** (`src/ndfs/ndm_psram_heap.c`, first-fit + coalesce, SRAM fallback) — ndfs metadata
lands in the dedicated PSRAM heap (SMD 94 KB, floppy 58 KB resident), off the SRAM heap.

Upstream seam: `df58a71` (seam) + `a0f2dc4` (durability) on `norskdata-ndfs` `origin/main`. The
integration contract as delivered is §3; deltas from the original design (FAT-file backend,
write-through, interlock, concurrency) are called out there.

Embed the Norsk Data filesystem library (`norskdata-ndfs`, C) as an OPTIONAL compiled-in module
so the firmware can inspect and (eventually) fully manage the ND filesystem INSIDE an attached
disk image — reading/writing the image **directly via block IO on the FAT file**, not by copying
the whole disk into RAM.

Inputs:
- Media manager `src/fs/ndm_media.{c,h}` (built 2026-07-18): attach images to controller units,
  `ndm_media_read/write(ctrl, unit, byte_pos, buf, len)` — the block IO this module rides on.
- `norskdata-ndfs` survey (2026-07-18): the library today holds the WHOLE image in one
  `fs->data` buffer and accesses pages by pointer arithmetic (`read_page(fs,id) → fs->data +
  id*2048`); page size 2048; malloc used; only stdio symbol is `snprintf`; 17 core `src/*.c`.
- A second survey is auditing `read_page` pointer-lifetime to size the page cache (§3).

> **[ASSUMPTION]** / **[VERIFY]** mark unconfirmed points.

---

### 1. Goals (Ronny, 2026-07-18)

1. **Use the upstream C code more or less directly** — enable all or parts. Validate it works when
   referenced (build + run the pieces we pull in against a real image).
2. **Every embedded-specific change to upstream is behind `#ifdef`**, plus a **generic layer** for
   the platform-specific bits (image access) added INTO the ndfs module — so host builds and our
   firmware build share one tree, no fork.
3. **Primary need first:** boot-sector / master-block info — is the image a valid NDFS, is it
   "entered" (a bootable/initialised system), which **CPU / system type**, and **size** info; plus
   the directory (user) names.
4. **Full NDFS eventually:** list, read, and **copy files both ways between NDFS and the FAT card**.
5. **Operate directly on the FAT image via block read/write — NOT a whole-image PSRAM copy.** This
   also removes the "75 MB SMD won't fit 8 MB PSRAM" wall: only a few 2 KB pages are resident.
6. **Write-protect an image while its controller is LIVE.** If a unit is attached AND its
   controller is actively serving a running SINTRAN (which may have cached blocks in ND memory),
   NDFS/FAT writes to that image are refused — writing under a live OS would corrupt its cache.

---

### 2. Embedding approach

```
  lib/norskdata-ndfs  (git submodule, pinned @ a0f2dc4)   ← upstream, UNMODIFIED
     src/*.c  (build the whole set; skip tools/, tests/)
     include/ndfs/*.h
        ▲   provides ndfs_open_buffer* (in-RAM) AND ndfs_open_block (our door)
        │   ndfs_block_io { read_block, write_block, destroy, ctx }  (the one storage path)
  ┌─────┴───────────────────────────────────────────────┐
  │ src/ndfs/ndm_ndfs.{c,h}  (firmware glue, NDM_ENABLE_NDFS)                  │
  │   - read_block/write_block via FatFs on the image FIL (write-through)      │
  │   - malloc/free/realloc -> PSRAM arena                                     │
  │   - `ndfs <file>` DOS sub-command -> per-file sub-shell: info/dir/type/copy│
  └───────────────────────────────────────────────────────────────────────────┘
```
- **Submodule** `lib/norskdata-ndfs`, pinned at **`a0f2dc4`** (like `lib/NDDeviceCore`).
- CMake option **`NDM_ENABLE_NDFS`** (requires FAT). Build the whole `src/*.c` set — the seam is ONE
  storage path, not a subset — skipping `tools/` (host CLI) and `tests/`. Do NOT define
  `NDFS_WITH_STDIO_BACKEND`; the PC-only `fopen` backend's TU then compiles empty.
- **No `#ifdef` fork on our side:** the seam is already the library's single storage path upstream;
  `ndfs_open_buffer*` remains an in-RAM backend and `ndfs_open_block` is our door. We add only
  `ndm_ndfs.c` (the two block callbacks) + the `ndfs` commands — no edits to upstream `.c`.

---

### 3. Integration contract (AS DELIVERED — df58a71 + a0f2dc4)

The seam is the library's ONE storage path now (not an `#ifdef` fork): every page goes through an
`ndfs_block_io` vtable behind an 8-slot (16 KiB) pinned LRU page cache. **[DECISION 2026-07-18]**
ndfs binds directly to a **FAT file** (its own `FIL`) — NOT to `ndm_media(ctrl,unit)` — because it
is entered as `ndfs <file>` from DOS mode (§7.7) and must stay a separate, single writer of the
image (§4 interlock). One call:

```c
#include <ndfs/ndfs.h>
#include "ff.h"

/* Binding context = the open FAT image file. Lives in the ndfs sub-shell for
 * the duration of the session; ctx + the fn pointers MUST outlive the handle. */
typedef struct { FIL fil; } ndfs_file_ctx;

static bool ndfs_read_block(void *ctx, uint32_t page_id, uint8_t *out)
{
    ndfs_file_ctx *f = ctx;  UINT br;
    if (f_lseek(&f->fil, (FSIZE_t)page_id * NDFS_PAGE_SIZE) != FR_OK) return false;
    return f_read(&f->fil, out, NDFS_PAGE_SIZE, &br) == FR_OK && br == NDFS_PAGE_SIZE;
}
static bool ndfs_write_block(void *ctx, uint32_t page_id, const uint8_t *in)
{
    ndfs_file_ctx *f = ctx;  UINT bw;
    if (f_lseek(&f->fil, (FSIZE_t)page_id * NDFS_PAGE_SIZE) != FR_OK) return false;
    if (f_write(&f->fil, in, NDFS_PAGE_SIZE, &bw) != FR_OK || bw != NDFS_PAGE_SIZE) return false;
    return f_sync(&f->fil) == FR_OK;   /* WRITE-THROUGH: the card is hit now (§3b) */
}

/* Open the FAT file FIRST (fails -> no ndfs session), then: */
ndfs_block_io io = {
    .read_block  = ndfs_read_block,
    .write_block = ndfs_write_block,   /* NULL forces read-only                 */
    .destroy     = NULL,               /* WE own ndfs_file_ctx; lib won't free   */
    .ctx         = &g_ndfs,            /* the FIL wrapper                        */
};
ndfs_filesystem_t *fs;
ndfs_error_t err = ndfs_open_block(&io, (uint32_t)(f_size(&g_ndfs.fil) / NDFS_PAGE_SIZE),
                                   /*read_only=*/false, &fs);
/* ... ndfs_* API in the sub-shell ... */
ndfs_close(fs);  f_close(&g_ndfs.fil);   /* final flush, then release the file */
```

**Contract (whole pages, `NDFS_PAGE_SIZE == 2048`):** `read_block` fills 2048 bytes → true (false
aborts the op with `NDFS_ERR_IO`); `write_block` stores 2048 bytes → true, may be NULL for
read-only; `destroy == NULL` (we own `ctx`); `total_pages = file_bytes / 2048` (uint32, ≤ 4 GiB).

**Build:** do NOT define `NDFS_WITH_STDIO_BACKEND` (that gates the PC-only `fopen` backend; its TU
is empty without it). `snprintf` stays the core's only stdio symbol — freestanding-clean.

#### 3a. Controller interlock — "eject from the controller first"  **[DECISION 2026-07-18]**
Because ndfs opens its OWN `FIL` on the image, it must be the ONLY writer. Before `ndfs <file>`
opens anything, scan the media manager: if the resolved FAT path is currently attached to ANY
controller unit (`ndm_media_attached` across all ctrl/unit), **REFUSE** with "eject from the
controller first". This is stronger than the §4 live-lock (which only blocks writes while `active`):
ndfs will not even OPEN a controller-attached image, so a second `FIL`/page-cache never races the
controller's copy. Position uses FatFs `FSIZE_t` (FF_FS_EXFAT → 64-bit), but `page_id` stays uint32
→ **4 GiB cap** (§7.8); every real unit fits (floppy 1.26 MB, SMD ~75 MB, SCSI/WD well under).

#### 3b. Durability model — WRITE-THROUGH  **[DECISION 2026-07-18 + a0f2dc4]**
Upstream commits dirty pages to `write_block` at the END of every public mutation (`ndfs_write_file`,
delete, rename, user/friend/access ops, patch), plus on eviction and `ndfs_close`. Our `write_block`
is **write-through**: `f_write` + **`f_sync`** on every block, so each committed page reaches the SD
card immediately (the in-memory page and the FAT file move in step — no dirty data stranded in the
cache). A crash *between* ops keeps committed writes; a crash *mid*-op can leave a partial update
(non-transactional, like the RetroCore reference). A `write_block` false **propagates out as
`NDFS_ERR_IO`** — so honour `f_write`/`f_sync` failures, never swallow them. The live-image guard is
the §3a interlock (refuse to open a controller-attached image), NOT `ndm_media_write` — ndfs bypasses
the media manager entirely.

#### 3c. Concurrency rule (NEW — matters for the core-0/core-1 split)
A handle carries a **mutable** page cache — `read_page` updates LRU/pins **even on the read path** —
so a handle is **NOT safe for concurrent use, not even concurrent readers**. The library adds no
locking. **[DECISION]** the `ndfs` handle lives on **core 0 only** (FatFs + `ndm_media` are already
core-0), driven from the console task; if a second user ever needs it, give it its OWN handle or
serialise with our own mutex. The core-1 bus loop must NEVER touch an ndfs handle.

#### 3d. Cache / pinning (delivered, informational)
`read_page`/`write_page_ptr` return a pinned cache slot; an explicit release at each holding
function keeps ≥3 concurrent live pins safe in the 8-slot (16 KiB) pool; dirty slots write back via
`write_block` on release/eviction/close. This is upstream's business now — we just supply the two
block callbacks.

#### 3f. Allocator — dedicated PSRAM arena  **[DONE 2026-07-19]**
ndfs's mount metadata (allocation bitmap + `objects[]`, cap `MAX_INTERNAL_OBJECTS = 16384`, + users)
is `malloc`'d and is the real RAM floor (NOT the 16 KiB cache). Implemented in
`src/ndfs/ndm_psram_heap.c`: a first-fit + forward-coalesce heap over a 2 MB `__uninitialized_psram`
arena, with a **system-heap fallback** when PSRAM is absent. ndfs has NO hidden libc allocators
(verified: no strdup/asprintf), so the ndfs TUs are compiled with
`-Dmalloc=ndm_psheap_malloc` (+ free/realloc/calloc) **per-file** (CMake `set_source_files_properties`
on `NDFS_REDIRECTED`); `ndm_psram_heap.c` itself keeps the real system malloc. No locks — ndfs is
core-0 single-task (§3c). **Validated:** SMD mount 94 KB, floppy 58 KB resident in PSRAM, surviving
the realloc-heavy mount + create/delete without corruption. The same PSRAM budget also enables bigger
per-device DMA block buffers later (separate from ndfs).

#### 3e. Original audit (history — why the seam was feasible)

**AUDIT RESULT (agent, 2026-07-18 — filesystem.c, 2825 lines): the seam is clean and this works.**
- `read_page` (fs c:96) and `write_page_ptr` (c:103) are the **ONLY** two block-id→pointer
  converters. `fs->data` is touched raw in exactly **3** lifecycle spots (assign in `open_internal`
  c:1407, `free` in `ndfs_close` c:1475, whole-image `memcpy` in `ndfs_to_buffer` c:2781). **No
  `fs->data + offset` arithmetic exists anywhere else** — intercepting the two primitives intercepts
  100% of block content access. Only `ndfs_to_buffer` needs a guarded stream-through-`read_block`.
- **Field access is all copy-out** (`ndfs_bp_from_bytes`/`oe_from_bytes`/`ue_from_bytes`/`mb_parse`
  copy into value structs) — **no struct-overlay-on-buffer**, so field-decode bodies need **zero
  rewrite**. Only what `read_page` RETURNS changes.
- **Max distinct pages held live simultaneously = 3** (read path `read_subindexed_data` and write
  path `allocate_and_write_data`: sub-index + group-index + data). BUT callers **pin** an outer
  page pointer across up to hundreds of thousands of inner `read_page` calls, so a naive LRU that
  evicts a still-referenced slot would DANGLE.
- **DESIGN: pin/handle model.** `read_page`/`write_page_ptr` return a **pinned** cache page; add an
  explicit release at the end of each holding function (~10 functions, behind `#ifdef`). Cache must
  guarantee ≥3 concurrent live pins → **N = 8 pages (16 KiB)** is the safe, cheap default (3 for the
  chain + headroom for read+write coherence, e.g. `write_user_page` pins a read page while writing a
  write page). Localized change to ~10 functions, NOT a rewrite. Riskiest holders (do first):
  `read_subindexed_data`, `load_structures`, `allocate_and_write_data`, `ensure_object_dir_page`,
  `write_user_page`.
- Writes: a pinned slot is marked dirty; write-back via `write_block` on release/eviction/close.
  Write-path also peaks at 3 pinned pages — the pool serves read+write pins coherently.
- **Firmware side** (`ndm_ndfs.c`): `read_block(ctx, id, out)` = `ndm_media_read(ctrl, unit,
  id*2048, out, 2048)`; `write_block` = `ndm_media_write(...)` (subject to the §4 lock).

`ndfs_open_buffer` stays as-is for host/whole-image use; `ndfs_open_block` is the embedded door.

#### RAM floor is the mount metadata, NOT the disk (important)
Dropping the whole-image buffer does **not** make mount O(1): `load_structures` still materializes
into RAM the allocation **bitmap** (`ceil(total_pages/8)` bytes — a few KB even for a Winchester),
**all object entries** (`fs->objects[]`, grown to the actual file count, capped `MAX_INTERNAL_OBJECTS
= 16384`), and up to **256 user entries**. That resident metadata — not the 16 KB page cache — is
the real firmware memory floor, and it is **independent of image size**:
- Floppy (dozens of files): a few KB → fits SRAM heap.
- SMD / Winchester (many files): up to ~MB → **malloc from PSRAM**. Still ~100× smaller than the
  whole image, so the block-IO seam is what makes big disks viable at all.
**[DECISION]** where the ndfs handle's mallocs land (SRAM vs PSRAM) — tie to a PSRAM-aware allocator;
for floppy the SRAM heap suffices, so phase A/B need no PSRAM.

---

### 4. Write protection — the "controller is live" lock  **(DONE in ndm_media)**

- `ndm_media` has a per-unit **`active`** flag: set when the bus loop has bound that unit to a
  running controller (a live SINTRAN could be caching its blocks). **Implemented** (commit
  `dcedc9f`, `src/fs/ndm_media.{h,c}`):
  ```c
  void ndm_media_set_active(ndm_ctrl ctrl, uint8_t unit, bool active);
  bool ndm_media_active    (ndm_ctrl ctrl, uint8_t unit);
  bool ndm_media_writable  (ndm_ctrl ctrl, uint8_t unit);   /* attached && !ro && !active */
  ```
  `ndm_media_write` already refuses when `active` (or `ro`), returning false → the ndfs mutation
  surfaces `NDFS_ERR_IO` (§3b). No setter fires yet — the bus loop will drive `set_active`.
- `ndm_media_write` and the NDFS `write_block`/copy-in path **refuse** when `!writable` (unit is
  live). Reads are always allowed.
- **Now (no bus loop):** `active` is always false → writes allowed for bring-up/testing. When the
  bus loop lands, binding a device sets `active` true, and NDFS writes to that image are locked out
  until it is released. **[DECISION]** exact bind/release points live in the future bus loop.

---

### 5. Feature scope & phases

```
┌────┬───────────────────────────────────────────────────────────────────────┐
│ A  │ Submodule (pin a0f2dc4) + build (NO NDFS_WITH_STDIO_BACKEND) + PSRAM     │
│    │ arena for ndfs malloc. `ndfs <file>` from DOS: interlock (refuse if      │
│    │ controller-attached), f_open the image, ndfs_open_block over its FIL.    │
│    │ Validate on core 0: open a /floppy image, print nothing yet, no crash.   │
│ B  │ `ndfs info <ctrl> <unit>` - master/boot block: valid? entered? CPU /    │
│    │ system type, sizes, label. (The PRIMARY need.)                          │
│ C  │ `ndfs dir <ctrl> <unit> [user]` - list users / files, with type + size. │
│ D  │ `ndfs type/read` a file to the console; `ndfs copyout <ndfs> <fatpath>` │
│    │ (NDFS -> FAT) and `ndfs copyin <fatpath> <ndfs>` (FAT -> NDFS).          │
│ E  │ Write support (create/delete/write) - all gated by the §4 live-lock.    │
└────┴───────────────────────────────────────────────────────────────────────┘
```
**ALL PHASES DONE + hardware-validated (2026-07-19).** A/B/C on a floppy AND a 75 MB SMD (open via
block IO, master block VALID, entered/last-system, users, 34 files). D/E on the floppy: copyout
10240 B -> FAT; copyin+create a 60 B file (dir 34->35, 1 page); delete (35->34) — all write-through
and reversible. The SMD mount proving a >RAM disk opens with only a few pages resident is the seam's
headline result.

Console shape **[DECIDED 2026-07-18]**: from DOS mode, `ndfs <file>` opens THAT FAT image and enters
a per-file ndfs sub-shell (info/dir/type/copy). It refuses a controller-attached file — eject it
first (§3a). Not a root command; it lives under `dos`, where you're already navigating the card.

---

### 6. Validation ("does the referenced code work?")
- Phase A builds the library + `ndm_ndfs` and opens the attached `/floppy` image through the block
  seam; a `ndfs` smoke command prints master-block validity — proving the library runs on-target.
- Transparency is ALREADY proven upstream: `tests/test_backend_stdio.c` opens the same image via
  buffer / host-file / mock-block and asserts byte-identical parses (228 tests, ASan+UBSan+LSan and
  Valgrind clean). So an on-target parse that matches the host result is the expected outcome.
- The upstream host test-suite stays the regression net (run on the host, never on the Pico).

---

### 7. Open decisions
1. ~~Page-cache size~~ — **RESOLVED: N = 8 pinned pages (16 KiB), delivered in the seam** (§3d).
2. ~~Contribute the seam upstream vs fork~~ — **RESOLVED: it IS upstream on `origin/main`
   (df58a71 + a0f2dc4). No fork — submodule-pin the upstream commit.**
3. ~~`snprintf` shim~~ — **RESOLVED: keep it; it's the core's only stdio symbol, freestanding-clean.
   Do NOT define `NDFS_WITH_STDIO_BACKEND`.**
4. ~~Which `src/*.c` per phase~~ — **RESOLVED: it's one storage path now; build the whole library,
   just leave the stdio-backend TU empty (no build flag).**
5. ~~Concurrency of the handle~~ — **RESOLVED (§3c): ndfs handle is core-0-only, single-task; the
   library has no locking and the cache mutates on reads.**
6. ~~Allocator~~ — **DONE (2026-07-19): dedicated 2 MB PSRAM heap (`ndm_psram_heap.c`, first-fit +
   coalesce) with SRAM fallback; ndfs allocations redirected per-file. Validated in PSRAM (SMD
   94 KB, floppy 58 KB). Writes are WRITE-THROUGH `f_write`+`f_sync` (§3b).**
7. ~~Console UX~~ — **RESOLVED: `ndfs <file>` from DOS mode enters a per-file sub-shell; REFUSE a
   controller-attached file (eject first) — §3a. Not a root command.**
8. ~~Media `pos` width~~ — **RESOLVED: keep uint32 / 4 GiB (`page_id` uint32); every real unit fits.
   ndfs uses its own `FIL` (FatFs `FSIZE_t`), so `ndm_media`'s signature is unaffected.**
9. **[OPEN] `active` bind/release signal source** (future bus loop) — §4. Parked (needs the bus loop).

## DISC-TEMA conformance reference (SMD / ECC controller)

*(Was `docs/design/DISC-TEMA-CONFORMANCE.md`.)*

The ND **DISC-TEMA** disk test program is the agreed source of truth for the SMD/ECC
controller behavior. This note distils it into a bit-level conformance target for all three
implementations (nd100x oracle, the Pico `nd_smd` C core, and `ND_SMD.v`). Behaviors marked
"verify in Phase 2" still need per-line code confirmation against `nd_smd.c` before a fix.

### Sources
- **Manual:** [NDInsight `Reference-Manuals/ND-830005.3 EN Test Program
  Description for ND-100-110.md`](https://github.com/RetroCoreLabs/NDInsight/blob/main/Reference-Manuals/ND-830005.3%20EN%20Test%20Program%20Description%20for%20ND-100-110.md), **Chapter 5 "DISC-TEMA"** (lines ~2608–3862). Bit-meaning
  table at lines 3790–3809.
- **nd100x captured DISC-TEMA FUNCTION run:** [nd100x `src/devices/smd/
  deviceSMD.c`](https://github.com/RetroCoreLabs/nd100x/blob/main/src/devices/smd/deviceSMD.c) block comment **lines 1383–1594** — every "Error after ..." line is a check
  nd100x currently FAILS, i.e. a conformance gap.
- Run recipe: `nd100x --boot=floppy` → TPE Monitor → `disc` → DISC-TEMA; default disc type
  **DISC-75MB-1**; `FUNCTION` is the controller-conformance command.

### Bit-numbering convention (READ FIRST)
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
5. **Status Register bits** (the core):
   - **RTZ seek (M7):** on-cylinder (b14) must drop to 0 at seek start, return to 1 on arrival. (Fail seen: "remained 1".)
   - **Illegal-load cross-check:** when illegal-load (b5)=1, abnormal-completion (b12) must be 0.
   - **Write-Format (M5) wc=0o10000:** timeout (b6) must become 1.
   - **Read from NOT-specified unit (unit 4):** hardware-error (b7) must be 1 (and not-ready b13).
   - **Read parity:** CRC (b9) must be 1. **Read/Write overrun:** DMA-chan (b11) must be 1.
   - **Units 1-3 OFF:** not-ready (b13) must stay 1.
   - **Initiate-Seek (M4):** on-cylinder (b14) must be 0 immediately after start.
   - **15MHz/ECC marker (b15):** must be 1.
6. **Operation test** — real M0/M1 read/complement/write/reread; M6 seek-complete with no prior seek must clear active (b2).
7. **Read-Seek-Condition** — b8-10 = selected unit; b0-7 = 0 when no Initiate-Seek issued; after an illegal block address, **seek-error (b11) must be 1**.

### Contested behaviors — RESOLVED by DISC-TEMA
- **ISSUE 1 (illegal load = load a register while active/b2):** the controller sets **b5
  (illegal load) + b4 (OR)** and **keeps active (b2) set** — the offending write is discarded,
  no other bit changes, b12 stays 0. `nd_smd` currently routes illegal-load through
  `smd_handle_error`, which **clears active** — **divergent, fix in Phase 2** (set b5+OR,
  discard the write, leave active). Also: b5 must be **per-operation, not latched** until
  device-clear (nd100x's sticky b5 contaminates later checks — a bug to avoid).
- **ISSUE 2 (read/operate from a not-specified unit 4-7):** must raise **hardware-error (b7)**
  and disc-unit-not-ready (b13). `nd_smd` is **correct** (rejects with `hw_error2`/b7);
  **nd100x is wrong** (wraps `unit & 0x03`, deviceSMD.c:1191, so the read succeeds and b7 stays 0).
- **ISSUE 3 (unit 4-7 wrap vs reject):** DISC-TEMA expects **REJECT** (FUNCTION premise:
  non-specified units must be OFF/nonexistent, manual line 3175). `nd_smd` correct; **fix
  nd100x (drop `& 0x03`) and `ND_SMD.v`** to match.
- **inclusive-OR bit 4:** must include b7 (since a not-present unit's b7 is an error). `nd_smd`
  includes it (correct); nd100x omits b7 from its OR (deviceSMD.c:296-301) — nd100x bug.

### Conformance gaps to fix (per implementation)

Four implementations must agree: nd100x (C oracle), **RetroCore C#
(`NDBusDiscControllerSMD.cs`)**, `nd_smd` (Pico C, ported from RetroCore), `ND_SMD.v`. The
RetroCore column is mostly **AUDIT** pending a bit-by-bit pass like the nd100x audit.
Confirmed so far: (a) RetroCore models flip-flops as **four per-register flags**
(`HAVE_{COREMEMORY,WORDCOUNTRER,MEMORYADDRESS,ECC}_FLIPFLOP`) but sets them **uniformly** per
controller — all true for SMD 10/15 MHz, all false for ECC/BIG-DISC
(`UpdateConfigForController`, lines 552-580) — so `nd_smd`'s single `has_flipflops` is
behaviorally equivalent, no split needed. (b) RetroCore's illegal-load calls `HandleError`
(line 1035) which clears active (lines 1668-1686), **identical to `nd_smd`** — both need the
ISSUE-1 keep-active fix. `nd_smd` faithfully mirrors RetroCore (its port source), so fixes
apply to **both** together.

| # | Behavior | nd100x | RetroCore C# | nd_smd (Pico) | ND_SMD.v |
|---|---|---|---|---|---|
| 1 | Unit 4-7 → reject + HW-error b7 | ✅ done | correct | correct | **FIX** |
| 2 | On-cylinder (b14) drops at seek start (M4/M7) | **FIX** | **FIX** (set on select/GO) | **FIX** | **FIX** |
| 3 | Write-Format (M5) oversized wc → timeout b6 | **FIX** | **FIX** (b6 never set) | **FIX** (b6 never set) | **FIX** |
| 4 | Read-parity → CRC b9; overrun → DMA-chan b11 | verify | **FIX** (b9/b11 enum disabled; M2 stub) | **FIX** (M2/M3 stubs) | verify |
| 5 | Illegal-load b5 per-operation (not latched); keep active | ✅ done | ✅ done | ✅ done | verify |
| 6 | Seek-error b11 set on illegal block address | ✅ done | ✅ done | ✅ done | verify |
| 7 | inclusive-OR b4 includes b7 | ✅ done | correct | correct | verify |

Also fixed in nd100x: the **multi-disk routing bug** (`disks[i].unit` uninitialized → all
transfers hit unit 0) — units 0-3 now independent. The controller models **4 drives/controller**
(ND 632; FILSYS-INV max unit 3), the 3-bit control-word field notwithstanding.
| 8 | Seek-condition unit field b8-10 = selected unit | ok | ✅ done (was line-870 precedence bug) | correct (D2) | verify |

RetroCore-only: status **bits 9/11/12 are commented out of the `StatusBits` enum** (lines
330-351) so they cannot be set — must be re-enabled before item 4. `nd_smd` is ahead of
RetroCore on items 1, 7, and 8; RetroCore is ahead of nd100x on item 1.

### Design note — item 2 seek timing (fast, not physical)

The emulated/firmware controller does NOT model the physical drive timing (CDC 976x /
Fujitsu Eagle: 3600 RPM = 16.67 ms/rev, ~30 ms avg seek, 500 ms seek-timeout). DISC-TEMA
checks the **state transition**, not the duration: on an M4 initiate-seek / M7 return-to-zero,
`on-cylinder` (b14) must be **0 while seeking** and return to **1 when positioned** (the
failures are "b14 remained 1" / "became 1 immediately"). So model a **fast seek**: drop b14
at seek start, restore it after a short delay/event — long enough that DISC-TEMA's status
poll observes the 0→1 transition, but no physical timing. Current bug (all impls): b14 is set
to 1 on unit-select / GO, so it never drops. **Open until the trace:** how DISC-TEMA detects
completion — does it issue M6 (seek-complete-search, which would set b14=1), poll a fixed
count, or wait for the seek-complete interrupt? The Verilog LLM's captured DISC-TEMA trace
will settle that; then implement (drop b14 on M4/M7, restore on the completion event).

Item 3 timeout uses the same "fast, state-not-duration" principle: an oversized M5 word count
sets timeout (b6); the threshold is ~2×sectors-per-track (one track), exact value from the
trace. Per-disk transfer max is the manual's 132000 oct (one cylinder, 75 MB) for `maxWordCount`.

**Note:** several of these are stubbed device operations (M2 read-parity, M3 compare, M5
write-format, M8 ECC) that DISC-TEMA's section 5 deliberately exercises — full conformance
needs real error injection, not just status bookkeeping. Sequence per the alignment plan:
make nd100x pass DISC-TEMA 100% (ground truth), then align `nd_smd`, then `ND_SMD.v` via the
equivalence gate.

## SMD / ECC full-alignment plan (TPE-driven: nd100x → Pico → Verilog)

*(Was `docs/design/SMD-ECC-ALIGNMENT-PLAN.md`.)*

**Goal:** one canonical behavior for the SMD / ECC disk controller across **four**
implementations — nd100x oracle (C), **RetroCore driver (C#,
RetroCore repo, `Emulated.HW/ND/CPU/NDBUS/NDBusDiscControllerSMD.cs`)**, the
Pico `nd_smd` C core, and `ND_SMD.v` (Verilog) — proven by **100 % pass of the ND TPE
diagnostic test programs**, plus real
**multi-disk** support (today only single-disc boot works). TPE is the single source of
truth: run it green on the nd100x oracle first, then use it as the conformance bar for the
Pico C core (`nd_smd`) and the Verilog (`ND_SMD.v`). Where the emulator/oracle and TPE
disagree, **TPE (real hardware behavior) wins**; where RTL and C disagree, the RTL wins and
the C core is corrected.

### Why this plan

The register audit (`nd_smd.c` vs nd100x `deviceSMD.c`) found the read paths, flip-flop
guards, and most bits faithful, but three behavioral divergences with no clean authority:

- **ISSUE 1** — `smd_handle_error` clears active/ready + sets not-ready(13)/off-cyl(14) +
  interrupts on *every* error; the oracle sets only the one status bit. The TPE log shows
  illegal-load with **active still set** → nd_smd may be too aggressive.
- **ISSUE 2** — drive-not-selected: nd_smd sets bit 7 (matches TPE); oracle sets bit 13
  (unreachable dead code).
- **ISSUE 3** — units 4-7: nd_smd rejects as "no disk"; oracle wraps `unit & 0x03` (4→0).

These are exactly the questions TPE settles. Rather than guess oracle-vs-log, we make TPE
the arbiter.

### Current state (done)

- **`nd_smd` (Pico C core):** controller-type dimension added — `nd_smd_controller`
  {15MHz(default),10MHz,ECC,BIG} + `nd_smd_set_controller` + derived `has_flipflops`.
  Non-flip-flop (ECC/BIG) loads word counter / core address / ECC control in a single write
  (the mass-boot single `+7` write), reads full value, core-addr bits 16-17 from ctl bits
  5-6. Both card-generation discriminators fixed: **seek-condition bit 12** and
  **ECC-pattern bit 14** now track `has_flipflops`. Boot-contract + discriminator host tests
  pass; ARM firmware builds. Primary sources: ND-11.013.01A (ECC), ND-11.020.01 (15MHz),
  nd100x oracle. Seam contract: `docs/design/SMD-CONTROLLER-TYPE-SEAM.md`.
- **Open (deferred to this plan):** ISSUE 1/2/3 behavioral resolution; multi-disk.

### Phases

#### Phase 0 — TPE ground truth on nd100x  *(prerequisite for all alignment)*

> **DONE — DISC-TEMA understood.** The conformance reference (every FUNCTION test section,
> bit-level pass conditions, the resolved ISSUE 1/2/3, and the per-implementation gap list)
> is captured in `docs/STORAGE-AND-MEDIA.md (was DISC-TEMA-CONFORMANCE.md)`, distilled from ND-830005.3 Chapter 5
> + the nd100x captured DISC-TEMA run (`deviceSMD.c:1383-1594`). Remaining Phase-0 work is to
> RUN DISC-TEMA to green on nd100x using that reference.

0.1 Locate the ND SMD/ECC **TPE diagnostic program** image(s) and how to run them on nd100x
    (which test program, which disk image, ALD/boot setup). Candidates: NDInsight, the
    sintran-com mirror, existing nd100x test assets.
0.2 Run TPE against the nd100x SMD device in **both** ECC and 15MHz configs; capture
    pass/fail per area (unit select, addressing, word count, every status/seek/ECC bit,
    error handling, seek ops, multi-unit).
0.3 Fix nd100x until **100 % TPE pass on all areas**. Each fix canonicalizes a behavior —
    in particular the answers to ISSUE 1/2/3 come out of here.
0.4 Deliverable: a TPE conformance report + the canonical behavior for every contested bit.

#### Phase 1 — Multi-disk support  *(diagnose first — do not assume where the limit is)*

> **DIAGNOSED + nd100x FIXED.** The single-disc limit was **only in nd100x** `deviceSMD.c`:
> the M0/M1/M2/M3 data transfers passed `selectedDisk->unit`, a `DiskInfo` field never
> initialized (stayed 0 after memset), so every read/write hit unit 0's file regardless of
> the selected unit. Fix: initialize `disks[i].unit = i` in `CreateSMDDevice` (build-verified).
> **Layers `nd_smd`, the storage seam, AND the Pico firmware were already per-unit correct**
> (`nd_devices.c` one controller instance; `nd_core1_bridge` marshals `req->unit`; `ndm_media`
> is a `[controller][unit]` table) — the firmware serves four images as-is; nd100x's backend
> already automounts SMD0-3.IMG per unit. No NDDeviceCore/firmware change needed for this.
> Remaining Phase-1 work: build the 4-unique-disk cross-unit copy test fixture below and run it.

**Test fixture — boot from floppy, four SMD data disks on units 0-3 (nd100x):**
- **Boot from FLOPPY** (`nd100x --boot=floppy`) - this loads the TPE Monitor, from which
  `disc` runs DISC-TEMA. The SMD images are NOT boot devices; they are the **data disks under
  test**, attached as units 0..3.
- Attach **four** SMD image files as units 0..3 at startup: `test0.img`, `test1.img`,
  `test2.img`, `test3.img`.
- Every run starts from **fresh working copies** (never mutate a baseline): before boot,
  copy `SMD0.IMG` → `test0.img`..`test3.img`. **Then make each copy UNIQUELY identifiable** —
  stamp a per-unit marker into a known reserved sector of each (e.g. sector 0 or a scratch
  sector holds `"UNIT 0"`.. `"UNIT 3"`, or fill each image with a unit-keyed pattern). Four
  byte-identical copies would make a write mis-routed to the wrong unit **undetectable** (they
  all look alike); unique disks let the test prove **which image was actually written** and
  that the others were left intact.
- **Multi-disk test = copy data between units** (e.g. unit 0 → unit 1, then 1 → 2, 2 → 3),
  then verify at the byte level: the destination unit now holds the SOURCE's marker/content,
  and every *other* unit still holds its OWN marker (no cross-contamination). This exercises
  unit-select routing, per-unit backing, and cross-unit isolation - exactly where the current
  single-disc limitation is expected to surface, and the unique markers pinpoint a wrong-image
  write immediately.
- Wire the four images into the nd100x attach command alongside `--boot=floppy` (e.g.
  `--smd0=test0.img --smd1=test1.img --smd2=test2.img --smd3=test3.img`, or the equivalent
  attach syntax), boot the floppy, then drive DISC-TEMA and the cross-unit copy.

1.1 Investigate (read-only, full stack) where "only one disc works" actually lives:
    - `nd_smd` per-unit state already exists (`disk_unit_not_ready[4]`, `on_cylinder[4]`,
      `seek_complete_bits`) — is the gap here, or downstream?
    - the storage/media backing: one image per unit vs a single shared image?
    - firmware wiring (`src/bus/nd_devices.c`): one SMD instance / one backing?
    - unit-select routing through `nd_storage_queue` (does `req->unit` reach distinct media?).
1.2 Define the model: N controllers × up to 4 units, each unit its own media image (SD
    file), unit-select routed to the right backing.
1.3 Implement in `nd_smd` + the firmware media/bridge layer; host tests for multi-unit
    read/write/seek/select-release and cross-unit isolation. Mirror in nd100x if Phase 0
    shows it limited there too.

#### Phase 2 — Align the Pico C core (`nd_smd`) to TPE ground truth
2.1 Resolve ISSUE 1/2/3 to Phase 0's canonical answers (e.g. narrow illegal-load to keep
    active set if TPE requires; keep or change unit 4-7). Update code + the DIVERGENCE
    comments to match reality.
2.2 Add TPE-derived host tests (the register-level test sections) so `nd_smd` is pinned by
    TPE, not only by the oracle.
2.3 Full host suite green; ARM firmware builds.

#### Phase 3 — Align the Verilog (`ND_SMD.v`)  *(nd-120 LLM's lane — I provide the contract)*
3.1 Add the `has_wc_flipflop` strap (per the seam doc).
3.2 Bring `ND_SMD.v` to the same TPE-canonical behavior (error bits, unit select,
    discriminators, single/two-write register loads).
3.3 Equivalence gate: `nd_smd` C core vs `ND_SMD.v`, both driven through the TPE sections,
    prove agreement for **both** controller types. RTL wins on any residual disagreement →
    back-port to the C core.
3.4 (Stretch) SMD Verilator boot gate: real SINTRAN boots from the SMD image via `ND_SMD.v`.

### Ownership / lanes

| Work | Owner |
|---|---|
| `nd_smd` C core, firmware media/bridge, host tests, this plan, the seam doc | me |
| **RetroCore C# driver (`NDBusDiscControllerSMD.cs`)** — same conformance fixes | me (C# rules: no LINQ/foreach) |
| Running/reading nd100x TPE; fixing nd100x | me (with your go-ahead) or you |
| `ND_SMD.v` + the equivalence gate (Phase 3) | nd-120 LLM (I supply the C↔RTL contract) |
| Provide/point to TPE program images; relay Phase 3 | you |

**Four-way alignment:** `nd_smd` (Pico C) was ported from the RetroCore C# driver and
cross-checked against nd100x. Any conformance fix must be applied consistently to **both**
`nd_smd` AND `NDBusDiscControllerSMD.cs` (and mirrored in `ND_SMD.v`), so the four never
drift. Before changing `nd_smd`, check the RetroCore driver so the two stay in lockstep.

### Follow-on (AFTER SMD/ECC is 100% across all code bases)

- **Winchester (ST506 / "HD") multi-disk support + test.** Winchester is a separate device
  type (`ResolveDeviceTypeCode` → `"HD"`, distinct from the `"BD"` class that SMD/ECC/HAWK
  share), so it can be used *together* with an SMD/ECC controller. It needs the same
  multi-disk routing verification + a cross-unit test, mirroring the SMD work. Deferred until
  SMD/ECC conformance (DISC-TEMA) is validated 100% on all four implementations.
- Note: only ONE BD-class controller (SMD *or* ECC) is used at a time, so the "first BD
  controller" resolution ambiguity in `ResolveBootDevice` is not a real concern for this
  usage; no fix needed there now.

### Follow-on — Pico firmware: persistent device configuration

Right now the firmware wires up its devices in code (`src/bus/nd_devices.c` builds the
default models). Once the controller TYPE actually matters (ECC single-write vs 15 MHz
two-write), the box needs to REMEMBER a per-machine setup across power cycles instead of
being recompiled. Save enough to rebuild the whole device set on boot:

- **which controllers are active** (SMD/ECC at 1540, a second at 1550, floppy at 1560, ...);
- **the controller TYPE per instance** — `ND_SMD_CTRL_ECC_DISC` vs `ND_SMD_CTRL_SMD_15MHZ`
  (this is the new axis; it decides whether the machine can boot from the SMD image);
- **the thumbwheel** per controller (0..3 -> base/ident, e.g. 1540/017);
- **which image file is attached to which drive/unit** — the SD-card path per `[controller]
  [unit]` slot (e.g. unit0 -> `SMD0.IMG`), plus per-unit read-only / geometry if we keep it.

**Two storage options (pick one; I lean `config.ini` on FAT):**

1. **`config.ini` on the microSD FAT filesystem (RECOMMENDED).** Human-readable and
   hand-editable on any PC, trivially backed up, and it sits right next to the disk images
   it references. We already have FatFs (`NDM_ENABLE_FAT`) and a settings module in
   `src/app/`. A tiny INI parser (no floats, no LINQ-equivalent nonsense — plain C, fixed
   buffers) reads it at boot; a `config save` console command writes it back. Sketch:
   ```ini
   [smd.0]              ; controller instance at thumbwheel 0 (base 1540, ident 017)
   type      = ecc      ; ecc = single-write (BOOTS) | smd15 = two-write 15 MHz
   thumbwheel= 0
   unit0     = SMD0.IMG
   unit1     = TEST1.IMG
   unit2     =
   unit3     =
   [floppy.0]
   thumbwheel= 0
   image     = FLOPPY.IMG
   ```
2. **Flash-emulated "EEPROM" (a reserved flash sector).** The RP2350 has no real EEPROM;
   the pico-sdk pattern is a dedicated flash sector written with `flash_range_program`
   (guard against the core-1 bus loop during the erase/program — flash ops stall XIP). A
   small fixed C struct (magic + version + the fields above) is fast and needs no FAT, but
   it is opaque, easy to brick on a layout change, and can't be edited off-box. Prefer this
   ONLY if we want config to survive a wiped SD card.

**Scope note:** this is a firmware/UX task, independent of the four-way SMD/ECC conformance
work above — do it AFTER the controller-type behavior is proven, so what we persist is a
setting whose meaning is already nailed down. Mirror the field names on the console `config`
command so `config show` / `config set smd.0.type ecc` and the file stay in lockstep.

### Open questions to answer before Phase 0

1. Where are the ND SMD/ECC **TPE diagnostic program** images, and the run recipe on nd100x?
2. Is **nd100x** mine to modify, or yours?
3. Multi-disk target: how many controllers/units does the board support, and where do the
   per-unit images come from (SD-card files)?

## Original controller design: SD card and DMA

*Carried over from the original controller design document (`docs/design/CONTROLLER-DESIGN.md`) as it stood; not re-checked line by line in the merge. Where it disagrees with the rev1 schematic or `src/hal/rp2350-card/nd_bus_pins.h`, those win.*

### SD Card Support

The Olimex BB48R already has a **microSD slot wired to the RP2350B** on its bottom side (BB48R variant only -- the BB48 plain variant does not populate the slot). Our controller card does not need to add an SD card slot at all -- we just use the on-board one.

#### Wiring (already provided by the BB48R module)

| Pin | Signal | RP2350 GPIO | BB48R label |
|-----|--------|-------------|-------------|
| CLK | SD_CLK | **GPIO10** | SPI1_SCK |
| CMD | SD_CMD | **GPIO11** | SPI1_TX |
| DAT0 | SD_DAT0 | **GPIO24** | SPI1_RX |
| CD/DAT3 | SD_CS | **GPIO9** | SPI1_CSn |

> **Default mode is SPI**, using the RP2350 hardware **SPI1** peripheral. The Olimex schematic has 10 kΩ pull-ups on SPI1_CSn, SD_CMD, SD_CLK, and SD_DAT0 already populated. 1-bit MMC mode is also wired but you would have to drop the SPI peripheral and bit-bang/PIO it -- not worth the effort.

#### Driver

Use the **pico-extras** SD card library which is already SPI1-aware on this pin layout:

```
  https://github.com/raspberrypi/pico-extras/tree/master/src/rp2_common/pico_sd_card
  https://github.com/raspberrypi/pico-extras/blob/master/src/common/pico_sd_card/include/pico/sd_card.h
```

Performance with SPI1 + DMA at 25 MHz: ~1-3 MB/s real throughput. This is enough for **floppy emulation** (250 KB/s sustained), **terminal disk images** (negligible), and **HDLC frame buffering** (low-rate). It is **marginal for SMD** at sustained full throughput but adequate for typical access patterns.

#### If we ever need higher throughput

The BB48R only routes 4 SD pins (CLK/CMD/DAT0/CS), not the full 4-bit SDIO bus. We **cannot** switch to 4-bit SDIO on this module without adding external pin routing -- the DAT1/DAT2/DAT3 signals are not exposed. Options if SPI throughput becomes a bottleneck:

1. **Move the disk image to PSRAM** -- 8 MB on-board, much faster than SPI SD. Useful for floppy images that fit entirely in PSRAM.
2. **Stream from the Pi Zero over SPI0** -- the Pi Zero has full SDIO and a microSD slot of its own. Bulk data can come over SPI0 from the Pi Zero file system at much higher rates.
3. **Move to a different RP2350 module** that exposes all 4 SDIO data lines.

#### Electrical notes

- SD card is **3.3 V only** -- direct connection to RP2350, no level shifter needed (already wired on the BB48R)
- Pull-ups already populated on the BB48R schematic (R19, R20, R21, R22, R23 = 10 kΩ to 3.3 V)
- SD card signals are **isolated from the bus interface** (different pins, different bank halves)
- **No additional components needed** on the controller card for SD support

---

### DMA Support

For SMD disk and HDLC emulation, the controller acts as a DMA master, performing memory read/write cycles directly to ND-100 memory.

#### DMA cycle generation

The controller's PIO state machine (SM3) drives the bus for DMA:

1. Assert /BREQ (open drain: GPIO45 → U12 → MOSFET Q5)
2. Wait for /INGRANT to arrive (with own BREQ active at /BMEM leading edge)
3. Capture INGRANT (do not pass to OUTGRANT)
4. Drive memory address on BD 0-23 + /BAPR
5. For read: leave /BINPUT inactive, assert /BDAP, wait for /BDRY from memory, latch data
6. For write: assert /BINPUT, drive write data on BD 0-23, assert /BDAP, wait for /BDRY
7. Release /BREQ on /BDRY trailing edge

#### Throughput requirements

| Device | Word transfer rate | Notes |
|--------|-------------------|-------|
| Floppy | ~50 KB/s | Slow, no problem |
| SMD disk | ~1-3 MB/s | Needs SDIO SD card option |
| HDLC | ~64 Kbit/s typical | Real-time constraint |

The 8 us bus cycle limit and toggled CPU/DMA priority means DMA gets approximately every other cycle, yielding ~125K word transfers/second peak per card.

---
