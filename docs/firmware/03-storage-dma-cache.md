# 3. Storage, DMA & cache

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
