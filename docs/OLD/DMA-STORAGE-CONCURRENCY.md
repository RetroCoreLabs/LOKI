# Concurrent DMA + block storage across multiple emulated controllers

**Status: MOSTLY IMPLEMENTED (updated 2026-07-31).** The single-shared-resource foundation and
the design below are built and proven: GAP A (multi-controller contention) has a host enforcing
test (`test_multicontroller.c`) plus a 12-minute concurrent SMD+floppy+write soak on the Olimex;
GAP B (the masked cross-core race) is proven dead on the SMP firmware (code + host test + hardware
stress agree); and **GAP C (the PSRAM write-through block cache) is now implemented and live** -
`src/fs/ndm_blockcache.c`, host-tested (`test/host/test_blockcache.c`) and HIL-verified (128-line
PSRAM pool, read-after-read hits, write-through read-back). What remains is the Verilator two-core
DMA gate (5.2) - nd-120 / the other session's territory. The original PLAN text (2026-07-20)
follows for the record.

Raised by Ronny (20-JUL-2026): *"multiple emulated devices (floppy, smd, scsi, hdlc) may
need to DMA / read blocks at the same time — the Pico code must not crash or send wrong data.
This must be architected, designed, tested with tests that actually enforce multiple DMA at the
same time, and validated."*

---

## 1. The problem

A real ND-100 installation has several controller cards, each with its **own** DMA sequencer and
its own local buffer. On the physical bus the **BREQ/INGRANT arbiter** guarantees only one card is
bus master at any instant, but each card's DMA hardware is independent.

On the RP2350 there is exactly **one** card emulating **all** of those controllers at once. So the
independence real hardware gets for free must be reproduced in firmware:

- **One bus interface.** There is one PIO/pin path to the ND bus. If floppy and SMD both tried to
  drive a DMA cycle in the same window, they would corrupt each other's bus signals.
- **One SD/FatFs stack.** FatFs is single-threaded and lives on core 0. Two device cores reading
  blocks at once must not reenter it.

If multiple emulated controllers issue DMA / block I/O simultaneously and the firmware does not
serialise them, the failure is **silent data corruption**, not a clean crash — the worst kind.

---

## 2. What already exists (verified in source, 20-JUL-2026)

The portable cores were built for exactly this from the start. Both shared resources are single
FIFO-arbitrated instances:

### 2a. `nd_dma_engine` — the single bus master
`NDDeviceCore/include/nd_dma.h`:
- Header contract: *"exactly ONE DMA master on an ND-100 bus at a time … device cores never touch
  the bus (`hal->dma_*`) themselves — they SUBMIT a request and are MESSAGED back on completion.
  The engine owns a FIFO queue and services exactly one request at a time, so two devices asking
  to DMA at once can never collide on the bus interface; the second simply waits its turn."*
- A request is at most `ND_DMA_MAX_WORDS` (1024 = one ND page); larger transfers are chunked by the
  driver. So the engine never holds the bus for more than one block.
- Unit-tested: `test/test_dma.c::test_arbitration_two_devices` (two requesters submit at once →
  single-master + FIFO completion order) and `test_bus_error_does_not_stall_queue`.

### 2b. `nd_storage_queue` — the single block-I/O queue
`NDDeviceCore/include/nd_storage.h`:
- *"The shared storage queue (one per backing store). Serialises requests from all devices onto the
  single SD/FAT stack, one at a time, in FIFO order — same reason the DMA engine serialises the
  bus."*
- Async submit → completion, so a core-1 driver never blocks on core-0 FatFs.
- Unit-tested: `test/test_storage.c::test_serialise_two_devices` + `test_error_does_not_stall`.

### 2c. Pico wiring — already ONE instance each
`src/bus/nd_devices.c`:
```c
static nd_dma_engine    g_dma_engine;   // ONE
static nd_storage_queue g_store_q;      // ONE
...
nd_dma_engine_init(&g_dma_engine, nd_ndmem_dma_hal(), NULL);
nd_storage_queue_init(&g_store_q, nd_core1_bridge_storage_dev());
nd_floppy_dma_init(&g_floppy, 0, &g_hal, NULL, &g_dma_engine, &g_store_q);
```
So the sharing invariant is structurally in place: any controller added here is handed the **same**
`&g_dma_engine` and `&g_store_q`.

**Conclusion:** the architecture is correct. The gaps below are about PROVING it under real
contention, filling in the cache, and not regressing the invariant as controllers are added.

---

## 3. The gaps (what this plan must deliver)

### GAP A — multi-controller contention is UNTESTED
Only the floppy is wired to the shared engine/queue today. No test drives **two real device cores**
through the **same** engine + queue with overlapping submissions. The engine's `test_arbitration`
submits two bare `nd_dma_request`s to the engine directly; it does NOT exercise two *driver phase
machines* (each with its own storage↔DMA interleave) contending for both shared resources at once.

### GAP B — there is a KNOWN, MASKED race in this exact path
`nd_devices.c` carries `nd_devices_check_integrity()` guarding `g_dma_engine._head/_tail` because a
timing-sensitive cross-core race corrupts the FIFO links (the OPEN core-1 race, tracked). It parks
core 1 and reports rather than faulting. **This must be root-caused before multi-controller DMA can
be declared safe** — adding a second contender will only make it easier to hit. Needs an SWD
write-watchpoint on `g_dma_engine._head/_tail` (Ronny has a probe).

### GAP C — no PSRAM block cache / write-through  **[CLOSED 2026-07-31]**
`src/fs/ndm_media.c` read/wrote the backing image with direct `f_lseek`+`f_read`/`f_write`.
Ronny's requirement: the single block queue should **read blocks and cache them in PSRAM**, with
**write-through** to FAT — a core-0 storage-backend concern below the `nd_storage_dev` seam,
invisible to the device cores.

**Delivered** in `src/fs/ndm_blockcache.{c,h}` exactly per §4.3: 2 KiB lines (one ND page) keyed by
`(ctrl,unit,page)`, fully-associative + LRU, 128-line PSRAM pool (SRAM fallback / pass-through when
PSRAM is absent). The bridge (`nd_core1_bridge_service`) now calls `ndm_bcache_read/write`; media
attach/eject invalidates the affected unit; `info` reports hit/miss + occupancy. Backing is a vtable
so it host-tests with a RAM fake (`test/host/test_blockcache.c`, 49 checks). See §4.3 for the design
and the "coherency caveat" that write-through keeps us authoritative.

---

## 4. Design

### 4.1 Invariant (must hold forever)
> There is **exactly one** `nd_dma_engine` and **exactly one** `nd_storage_queue` in the firmware,
> and **every** controller core (floppy, SMD, SCSI, HDLC, …) is initialised with pointers to those
> two instances. No controller ever gets its own engine or queue, and no controller ever calls
> `hal->dma_*` or FatFs directly.

Enforce it structurally: keep the two `static` singletons in `nd_devices.c`, and add a build/CI
assertion (or a runtime `nd_devices_selfcheck`) that every registered device's engine/queue pointer
equals `&g_dma_engine` / `&g_store_q`.

### 4.2 Concurrency model (already correct, stated for the record)
- **Core 1** ticks `nd_dma_engine_tick(&g_dma_engine)` and `nd_storage_queue_tick(&g_store_q)` once
  per bus loop pass, plus each registered device's `tick()`. All driver phase machines and both
  FIFOs advance on the same core — so submission and completion are ordinary same-core calls; there
  is no lock on the hot path.
- A driver that wants a block does: submit a **storage** request (fill/drain its local block
  buffer) → on completion, submit a **DMA** request (move that block to/from ND memory) → on
  completion, next block or status write-back + IRQ. Two drivers doing this interleave naturally
  because both FIFOs are single-in-flight: the second driver's request simply queues.
- **Core 0** owns FatFs + the PSRAM cache and answers storage requests via the
  `nd_core1_bridge` (SPSC rings). The bridge is the ONLY cross-core hand-off; the FIFOs themselves
  never cross cores.

### 4.3 PSRAM write-through block cache (GAP C)
A new layer BELOW `nd_storage_dev`, entirely on core 0, transparent to every driver:

- **Geometry:** cache line = one ND page (`ND_DMA_BLOCK_BYTES` = 2048 B) keyed by `(ctrl, unit,
  page)`. Backed by a fixed pool of lines in PSRAM (`__uninitialized_psram`, see the PSRAM-heap
  note in the skill). Sizing TBD by measurement; start modest (e.g. 64–256 lines) and report
  hit/miss counters in `info`.
- **Read:** on a storage read, if the line is resident → copy from PSRAM (no FatFs). Else
  `f_read` the line into PSRAM, then copy out. LRU or CLOCK eviction.
- **Write:** **write-through** — update the resident line (or fetch-on-write-miss if partial) AND
  `f_write` immediately, so power loss never loses an acknowledged write. No dirty-writeback path;
  simplicity over speed, and it matches the "commit-per-mutation" durability stance already used
  for ndfs.
- **Coherency caveat (already noted in `ndm_media.h`):** if a *running ND OS* also caches these
  blocks, our cache must not undercut it. Since we are the storage, and the ND side sees only what
  we return, write-through keeps us authoritative. Document the assumption; revisit if a second
  writer (e.g. host-side edit) is ever allowed while attached.
- **Concurrency:** the cache is touched ONLY by the core-0 storage worker, which handles one queued
  request at a time (the queue already serialises). So the cache itself needs no locks — but that
  is a *consequence of the single-queue invariant* and must be asserted, not assumed.

---

## 5. Test & validation strategy (the part Ronny demanded)

Tests must **enforce** simultaneous contention, not merely allow it. Three layers:

### 5.1 Host unit tests (NDDeviceCore `test/`, ctest — the enforcing layer)
New `test/test_multicontroller.c` (or extend `test_dma.c`), all with the fake HAL/backend that
completes on a controllable schedule:

1. **Two real driver cores, one shared engine + one shared queue.** Instantiate e.g. two
   `nd_demo_dma` (or floppy + SMD) sharing ONE `nd_dma_engine` and ONE `nd_storage_queue`. Kick
   both off on the SAME tick with DISTINCT data patterns and DISTINCT memory regions.
2. **Enforce overlap:** drive the fake HAL so that while requester A's transfer is in flight,
   requester B submits — assert the engine NEVER has two `dma_start`s outstanding
   (`_inflight` is a single bool; add a test hook / counter that fails if a second start is issued
   before the first acks).
3. **No cross-contamination:** after both complete, assert A's buffer/RAM holds exactly A's pattern
   and B's holds exactly B's — a byte of B in A's region is the corruption we are guarding against.
4. **FIFO fairness / no starvation:** with N requesters submitting every tick, assert every one
   eventually completes and completion order is the submission order.
5. **Error isolation:** one requester's bus error / storage error must not stall or mis-route the
   others (extends the existing single-device error tests to the multi-device case).
6. **Storage cache (once built):** a read-after-write on the same page returns the written data
   from cache; a write is visible in the backing file immediately (write-through); interleaved
   reads/writes from two units never return another unit's data.

These run under `-Werror` in the existing ctest suite. **A test that has never been seen to FAIL is
not a test** — each must be negative-tested (e.g. temporarily give each device its own engine and
confirm the cross-contamination assertion fires).

### 5.2 Verilator system gate (nd-120)
Extend the DMA gate to register **two** DMA-capable C cores (e.g. `nd_demo_dma` at 0500 + the
floppy, or two demo cores at different IOX bases) sharing the one `NDCoreShim` bus master, and drive
both from OPCOM so their DMA cycles interleave against the **real** arbiter. Assert both devices'
RAM regions end correct and the shim reports 0 corruption. This proves serialisation against real
bus timing, not just the fake HAL.

### 5.3 Pico HIL (hardware-in-the-loop)
On the Tang rig / real board: register floppy + SMD, mount images on both, and script concurrent
transfers (the virtual bus harness can inject overlapping `floppytest`/`smdtest`). Watch for the
integrity guard tripping (GAP B) and for wrong data. **A green host+Verilator result does NOT imply
a green HIL result** (per the validation ladder) — the cross-core race in GAP B is exactly the kind
of bug only HIL exposes.

---

## 6. Order of work

1. **Root-cause GAP B first** (the existing masked race) — adding a second contender before fixing
   it just multiplies the corruption. SWD write-watchpoint on `g_dma_engine._head/_tail`.
2. Write the host multi-controller enforcing tests (5.1 items 1–5) against the CURRENT engine/queue.
   They should pass once GAP B is fixed; if they fail, that is the race reproduced in a debuggable
   host context.
3. Add the second real controller to the sim/Pico wiring (SMD is the natural first sibling — it is
   already a block device over the same seams).
4. Build the PSRAM write-through cache (GAP C) + its tests (5.1 item 6).
5. Verilator two-core DMA gate (5.2), then Pico HIL (5.3).

## 7. Cross-references
- `NDDeviceCore/include/nd_dma.h`, `nd_storage.h` — the shared-resource contracts.
- `NDDeviceCore/docs/floppy-1560-boot-trace.md` — the first real CPU-driven DMA through the master.
- `docs/design/MEDIA-MANAGER.md` §7 — block-IO ↔ nd_storage ↔ core-0 worker (this doc supersedes
  its "later" stub for the concurrency + cache aspects).
- `docs/HANDOFF-ndbus-session-2026-07-19.md` — the OPEN core-1 race (GAP B) history.
- Skill `ndmodule-pico-ndbus` — PSRAM heap rules, core-1-from-SRAM rule, the validation ladder.
