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
  becomes "find id in cache, else evict + `read_block` into a slot, return the slot pointer".
- **Cache size N** = the worst-case number of page pointers a single operation holds live at once
  (from the pointer-lifetime audit — §pending). If callers hold few pages (likely: master + one
  entry + one data page), a **small fixed cache (e.g. 4–8 pages)** works with ZERO field-access
  rewrites — only what `read_page` RETURNS changes. **[VERIFY via the audit; this is the make/break
  for the "direct" approach.]** If some caller holds too many pages simultaneously, that specific
  caller gets a guarded copy-into-scratch tweak.
- Writes: `write_page` marks the slot dirty; flush on eviction / close via `write_block`.
- **Firmware side** (`ndm_ndfs.c`): `read_block(ctx, id, out)` = `ndm_media_read(ctrl, unit,
  id*2048, out, 2048)`; `write_block` = `ndm_media_write(...)` (subject to the §4 lock).
- **Payoff:** the whole disk is never resident. Floppy AND 75 MB SMD both work; RAM cost is
  N×2 KB, not the image size.

`ndfs_open_buffer` stays as-is for host/whole-image use; `ndfs_open_block` is the embedded door.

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
1. **Page-cache size N** — from the pointer-lifetime audit (§3). Make/break for "direct" block IO.
2. Contribute the `NDFS_BLOCK_IO` seam upstream (PR) vs keep it in our submodule pin.
3. Console UX: `ndfs` sub-shell vs `ndfs <verb>` root commands.
4. `snprintf`: keep stdio (pulls in no file IO) vs shim it for a no-stdio build.
5. Which `src/*.c` to compile per phase (read subset first; add write/create for phase E).
6. The `active` bind/release signal source (future bus loop) — §4.
