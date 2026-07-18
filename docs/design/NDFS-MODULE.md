# NDModulE — NDFS module (embed norskdata-ndfs) design

**Status: UPSTREAM SEAM DELIVERED — NDModulE glue NOT started (2026-07-18).**
The block-IO seam this module depends on is DONE in `norskdata-ndfs` on `origin/main`:
`df58a71` (seam) + `a0f2dc4` (durability/hardening). Pull before integrating. The library no
longer holds the whole image in RAM — every page goes through a backend vtable behind an 8-slot
(16 KiB) pinned page cache, so images far larger than PSRAM mount. What remains is the NDModulE
side: the submodule, the `ndm_ndfs` glue that binds `ndm_media` to the seam, and the `ndfs`
commands. The integration contract as delivered is §3; the deltas from the original design
(durability model, concurrency rule, media-API signature) are called out there — READ THEM.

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

## 1. Goals (Ronny, 2026-07-18)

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

## 2. Embedding approach

```
  lib/norskdata-ndfs  (git submodule, pinned @ a0f2dc4)   ← upstream, UNMODIFIED
     src/*.c  (build the whole set; skip tools/, tests/)
     include/ndfs/*.h
        ▲   provides ndfs_open_buffer* (in-RAM) AND ndfs_open_block (our door)
        │   ndfs_block_io { read_block, write_block, destroy, ctx }  (the one storage path)
  ┌─────┴───────────────────────────────────────────────┐
  │ src/ndfs/ndm_ndfs.{c,h}  (firmware glue, NDM_ENABLE_NDFS)                  │
  │   - implements read_block/write_block via ndm_media_read/write            │
  │   - `ndfs` console command(s): info / dir / type / copy                   │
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

## 3. Integration contract (AS DELIVERED — df58a71 + a0f2dc4)

The seam is the library's ONE storage path now (not an `#ifdef` fork): every page goes through an
`ndfs_block_io` vtable behind an 8-slot (16 KiB) pinned LRU page cache. We bind `ndm_media` to it
and call `ndfs_open_block`. One call:

```c
#include <ndfs/ndfs.h>

/* Our binding context. NOTE the signature reconciliation below: our ndm_media
 * takes the controller enum BY VALUE and a uint32_t byte position - NOT the
 * `ndm_ctrl *` / uint64_t the upstream sample sketched. */
typedef struct { ndm_ctrl ctrl; uint8_t unit; } media_ref;

static bool ndfs_read_block(void *ctx, uint32_t page_id, uint8_t *out)
{
    media_ref *m = ctx;
    return ndm_media_read (m->ctrl, m->unit,
                           (uint32_t)((uint64_t)page_id * NDFS_PAGE_SIZE),
                           out, NDFS_PAGE_SIZE);
}
static bool ndfs_write_block(void *ctx, uint32_t page_id, const uint8_t *in)
{
    media_ref *m = ctx;
    return ndm_media_write(m->ctrl, m->unit,
                           (uint32_t)((uint64_t)page_id * NDFS_PAGE_SIZE),
                           in, NDFS_PAGE_SIZE);
}

/* media_ref + the fn pointers MUST outlive the handle. */
static media_ref g_ref = { NDM_CTRL_FLOPPY, 0 };
ndfs_block_io io = {
    .read_block  = ndfs_read_block,
    .write_block = ndfs_write_block,   /* pass-through; NULL forces read-only  */
    .destroy     = NULL,               /* WE own g_ref; the library won't free  */
    .ctx         = &g_ref,
};
ndfs_filesystem_t *fs;
ndfs_error_t err = ndfs_open_block(&io, media_bytes / NDFS_PAGE_SIZE,
                                   /*read_only=*/false, &fs);
/* ... normal ndfs_* API ... */
ndfs_close(fs);   /* final flush */
```

**Contract (whole pages, `NDFS_PAGE_SIZE == 2048`):** `read_block` fills 2048 bytes → true (false
aborts the op with `NDFS_ERR_IO`); `write_block` stores 2048 bytes → true, may be NULL for
read-only media; `destroy == NULL` (we own `ctx`); `total_pages = media_bytes / 2048`.

**Build:** do NOT define `NDFS_WITH_STDIO_BACKEND` (that gates the PC-only `fopen` backend; its TU
is empty without it). `snprintf` stays the core's only stdio symbol — freestanding-clean.

### 3a. Media-API signature reconciliation  **[ACTION]**
The upstream sample sketches `ndm_media_read(ndm_ctrl *ctrl, unit, uint64_t pos, …)`. OUR actual
API (`src/fs/ndm_media.h`) is `ndm_media_read(ndm_ctrl ctrl, uint8_t unit, uint32_t pos, uint8_t
*buf, uint32_t len)` — enum BY VALUE, **`uint32_t` position**. The glue above adapts to it.
Consequence: `page_id * 2048` must fit `uint32_t` → images are capped at **4 GiB** (floppy 1.26 MB,
SMD ~75 MB, SCSI/WD all well under). **[DECISION]** widen `ndm_media` `pos` to `uint64_t` only if a
>4 GiB unit ever appears; not now.

### 3b. Durability model (CHANGED in a0f2dc4 — align our side)
Writes are cached within an op but **committed to `write_block` at the END of every public mutation**
(`ndfs_write_file`, delete, rename, user/friend/access ops, patch), plus on eviction and at
`ndfs_close`. A crash *between* ops keeps committed writes; a crash *mid*-op can leave a partial
update (non-transactional, same as the RetroCore reference). A `write_block` returning false now
**propagates out as `NDFS_ERR_IO`** from the mutating call. → **Our `ndm_media_write` already returns
`bool` honestly** (false on `!open`/`ro`/`active`/short write — `src/fs/ndm_media.c`), so a
write-locked or failed write surfaces to the caller as `NDFS_ERR_IO`. Good synergy with §4: a write
attempted on an `active` (live) unit is refused by `ndm_media_write` → the ndfs mutation returns
`NDFS_ERR_IO`, no silent corruption. Keep it that way; never make `ndm_media_write` swallow errors.

### 3c. Concurrency rule (NEW — matters for the core-0/core-1 split)
A handle carries a **mutable** page cache — `read_page` updates LRU/pins **even on the read path** —
so a handle is **NOT safe for concurrent use, not even concurrent readers**. The library adds no
locking. **[DECISION]** the `ndfs` handle lives on **core 0 only** (FatFs + `ndm_media` are already
core-0), driven from the console task; if a second user ever needs it, give it its OWN handle or
serialise with our own mutex. The core-1 bus loop must NEVER touch an ndfs handle.

### 3d. Cache / pinning (delivered, informational)
`read_page`/`write_page_ptr` return a pinned cache slot; an explicit release at each holding
function keeps ≥3 concurrent live pins safe in the 8-slot (16 KiB) pool; dirty slots write back via
`write_block` on release/eviction/close. This is upstream's business now — we just supply the two
block callbacks.

### 3e. Original audit (history — why the seam was feasible)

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

### RAM floor is the mount metadata, NOT the disk (important)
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

## 4. Write protection — the "controller is live" lock  **(DONE in ndm_media)**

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

## 5. Feature scope & phases

```
┌────┬───────────────────────────────────────────────────────────────────────┐
│ A  │ Submodule (pin a0f2dc4) + build (NO NDFS_WITH_STDIO_BACKEND) + the      │
│    │ ndm_ndfs glue (media_ref + read_block/write_block) + ndfs_open_block.    │
│    │ Route ndfs malloc/free/realloc to a PSRAM arena. Validate: open the      │
│    │ attached /floppy image via block IO on core 0, no crash. (Seam DONE.)    │
│ B  │ `ndfs info <ctrl> <unit>` - master/boot block: valid? entered? CPU /    │
│    │ system type, sizes, label. (The PRIMARY need.)                          │
│ C  │ `ndfs dir <ctrl> <unit> [user]` - list users / files, with type + size. │
│ D  │ `ndfs type/read` a file to the console; `ndfs copyout <ndfs> <fatpath>` │
│    │ (NDFS -> FAT) and `ndfs copyin <fatpath> <ndfs>` (FAT -> NDFS).          │
│ E  │ Write support (create/delete/write) - all gated by the §4 live-lock.    │
└────┴───────────────────────────────────────────────────────────────────────┘
```
Phases A–C are read-only and verifiable now against a real ND floppy image (block IO on the FAT
file). D/E add the FAT<->NDFS bridge and writes.

Console shape: a `ndfs` sub-shell (like `floppy`/`dos`) OR `ndfs <verb> …` root verbs. **[DECISION]**
— a sub-shell keeps the root table clean and matches `floppy`.

---

## 6. Validation ("does the referenced code work?")
- Phase A builds the library + `ndm_ndfs` and opens the attached `/floppy` image through the block
  seam; a `ndfs` smoke command prints master-block validity — proving the library runs on-target.
- Transparency is ALREADY proven upstream: `tests/test_backend_stdio.c` opens the same image via
  buffer / host-file / mock-block and asserts byte-identical parses (228 tests, ASan+UBSan+LSan and
  Valgrind clean). So an on-target parse that matches the host result is the expected outcome.
- The upstream host test-suite stays the regression net (run on the host, never on the Pico).

---

## 7. Open decisions
1. ~~Page-cache size~~ — **RESOLVED: N = 8 pinned pages (16 KiB), delivered in the seam** (§3d).
2. ~~Contribute the seam upstream vs fork~~ — **RESOLVED: it IS upstream on `origin/main`
   (df58a71 + a0f2dc4). No fork — submodule-pin the upstream commit.**
3. ~~`snprintf` shim~~ — **RESOLVED: keep it; it's the core's only stdio symbol, freestanding-clean.
   Do NOT define `NDFS_WITH_STDIO_BACKEND`.**
4. ~~Which `src/*.c` per phase~~ — **RESOLVED: it's one storage path now; build the whole library,
   just leave the stdio-backend TU empty (no build flag).**
5. ~~Concurrency of the handle~~ — **RESOLVED (§3c): ndfs handle is core-0-only, single-task; the
   library has no locking and the cache mutates on reads.**
6. **[OPEN] Allocator:** point ndfs `malloc/free/realloc` at a PSRAM arena (the RAM floor is the
   mount metadata, not the 16 KiB cache — §3-RAM note). Floppy fits SRAM; SMD/Winchester need PSRAM.
   Pick/confirm the PSRAM-aware allocator.
7. **[OPEN] Console UX:** `ndfs` sub-shell vs `ndfs <verb>` root commands. **[LEAN]** sub-shell, to
   match `floppy`/`dos`.
8. **[OPEN] Media `pos` width:** widen `ndm_media` position to `uint64_t` only if a >4 GiB unit
   appears (§3a). Not now.
9. **[OPEN] `active` bind/release signal source** (future bus loop) — §4.
