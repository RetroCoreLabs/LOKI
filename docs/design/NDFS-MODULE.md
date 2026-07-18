# NDModulE — NDFS module (embed norskdata-ndfs) design

**Status: DESIGN / for approval (2026-07-18). No code written yet.**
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
  lib/norskdata-ndfs  (git submodule, pinned)         ← upstream, unmodified except #ifdefs
     src/*.c  (compile the subset we use)
     include/ndfs/*.h
        ▲   provides ndfs_open_* / list / read / (write)
        │   NEW generic seam:  ndfs_block_io { read_block, write_block, ctx }  [behind #ifdef]
  ┌─────┴───────────────────────────────────────────────┐
  │ src/ndfs/ndm_ndfs.{c,h}  (firmware glue, NDM_ENABLE_NDFS)                  │
  │   - implements read_block/write_block via ndm_media_read/write            │
  │   - `ndfs` console command(s): info / dir / type / copy                   │
  │   - snprintf shim if we build no-stdio (optional)                         │
  └───────────────────────────────────────────────────────────────────────────┘
```
- **Submodule** `lib/norskdata-ndfs`, pinned by commit (like `lib/NDDeviceCore`).
- CMake option **`NDM_ENABLE_NDFS`** (requires FAT). Compile only the `src/*.c` we need (start with
  the read-only subset the survey identified), skipping `tools/` (CLI, does host file IO) and
  `tests/`.
- **`#ifdef` discipline:** all our edits to upstream are guarded — `NDFS_BLOCK_IO` (the block-IO
  seam, §3) and `NDFS_EMBEDDED` (any other embedded tweak, e.g. `snprintf`). Default (undefined) =
  today's whole-buffer behaviour, so `ndtool` and the host tests are untouched. Intent: these are
  clean enough to offer upstream as a PR later.

---

## 3. The block-IO seam (the core change)

**Today:** `read_page(fs, id)` returns `fs->data + id*2048`; callers read fields in place through
that pointer, and may hold several page pointers at once during one operation.

**Embedded (`#ifdef NDFS_BLOCK_IO`):** the filesystem is opened over a provider instead of a buffer:
```c
typedef struct
{
    /* Read/write one 2048-byte NDFS page (page_id * 2048 = byte offset). */
    bool (*read_block) (void *ctx, uint32_t page_id, uint8_t *out);   /* out: 2048 bytes */
    bool (*write_block)(void *ctx, uint32_t page_id, const uint8_t *in);
    void *ctx;
} ndfs_block_io;

ndfs_error_t ndfs_open_block(const ndfs_block_io *io, uint32_t total_pages,
                             bool read_only, ndfs_filesystem_t **out_fs);
```
- `fs` gains (under the ifdef) the `io` + a small **page cache** of N × 2048-byte slots. `read_page`
  becomes "find id in cache, else load via `read_block` into a slot, return the slot pointer".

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

## 4. Write protection — the "controller is live" lock

- `ndm_media` gains a per-unit **`active`** flag: set when the core-1 bus loop has bound that unit
  to a running controller (a live SINTRAN could be caching its blocks).
  ```c
  void ndm_media_set_active(ndm_ctrl ctrl, uint8_t unit, bool active);
  bool ndm_media_writable  (ndm_ctrl ctrl, uint8_t unit);   /* attached && !ro && !active */
  ```
- `ndm_media_write` and the NDFS `write_block`/copy-in path **refuse** when `!writable` (unit is
  live). Reads are always allowed.
- **Now (no bus loop):** `active` is always false → writes allowed for bring-up/testing. When the
  bus loop lands, binding a device sets `active` true, and NDFS writes to that image are locked out
  until it is released. **[DECISION]** exact bind/release points live in the future bus loop.

---

## 5. Feature scope & phases

```
┌────┬───────────────────────────────────────────────────────────────────────┐
│ A  │ Submodule + build the read subset + `ndfs_open_block` seam + a page     │
│    │ cache. Validate: open a real /floppy image via block IO, no crash.      │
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
- Phase A builds only the pulled-in `src/*.c` and links them; a `ndfs` smoke command opens a known
  floppy image through the block seam and prints master-block validity — proving the library runs
  on-target unchanged (bar the `#ifdef` seam).
- Cross-check the same image with the host `ndtool` (which uses the untouched buffer path) so we
  know our block-IO seam yields identical parses.
- Keep the upstream Unity tests runnable on the host (our `#ifdef`s default-off), so we don't
  regress the library.

---

## 7. Open decisions
1. ~~Page-cache size~~ — **RESOLVED by audit: N = 8 pinned pages (16 KiB), pin/handle model** (§3).
   The seam is feasible with ~10 guarded holder-function edits; feature go/no-go is clear.
2. Contribute the `NDFS_BLOCK_IO` seam upstream (PR) vs keep it in our submodule pin.
3. Console UX: `ndfs` sub-shell vs `ndfs <verb>` root commands.
4. `snprintf`: keep stdio (pulls in no file IO) vs shim it for a no-stdio build.
5. Which `src/*.c` to compile per phase (read subset first; add write/create for phase E).
6. The `active` bind/release signal source (future bus loop) — §4.
