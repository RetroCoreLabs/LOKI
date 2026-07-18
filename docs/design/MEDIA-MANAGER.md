# NDModulE — Media / Image Manager (design)

**Status: DESIGN / for approval (2026-07-18). No code written yet.**
The core-0 storage backend that maps disk-image FILES on the SD card to emulated
controller UNITS, lets you hot-swap them, and serves block read/write to the device cores.

Grounded in what exists:
- `src/fs/ndm_fs.{c,h}` — the shared, ref-counted FAT mount (built 2026-07-18). Media holds one
  reference while any image is attached.
- `src/fs/sd_spi.*` + FatFs — the SD/FAT stack (core 0 only).
- NDDeviceCore `nd_storage` seam (block storage, async submit/complete, keyed by unit + byte
  position) — the media manager is the Pico's core-0 implementation of that backend. Oracle =
  RetroCore C# `NDBusDeviceBase` storage callbacks (`ReadBlockFromStorage(unit,pos,byteCount)`,
  `WriteBlockToStorage`, `IsDeviceAttached`, `IsDeviceReadOnly`, `GetDeviceFileLength`).

> **[ASSUMPTION]** marks anything not yet verified. Winchester unit count especially.

---

## 1. The model

```
┌────────────┬───────┬──────────────────────────────┬────────────┬──────────┐
│ controller │ units │ folder / default image       │ hot-swap   │ status   │
├────────────┼───────┼──────────────────────────────┼────────────┼──────────┤
│ floppy     │ 0-1   │ /floppy/FLOPPY0.IMG … 1       │ YES (main) │ phase 1  │
│ smd        │ 0-4   │ /smd/SMD0.IMG … 4             │ rarely     │ phase 2  │
│ scsi       │ 0-6   │ /scsi/SCSI0.IMG … 6           │ rarely     │ later    │
│ wd (winch) │ 0-3   │ /wd/wd0.img … 3   [ASSUMPTION]│ rarely     │ later    │
└────────────┴───────┴──────────────────────────────┴────────────┴──────────┘
```
- Folder is **lowercase** and named by controller; default filename is `<PREFIX><unit><ext>`.
  Note the case split per Ronny: floppy/smd/scsi use `FLOPPY0.IMG` (upper, `.IMG`); wd uses
  `wd0.img` (lower, `.img`). FAT is case-insensitive (FatFs LFN) so this is cosmetic, but the
  DEFAULTS follow those names.
- Each controller is described by a static descriptor (folder, prefix, ext, unit count), so
  adding scsi/wd later is one table row.

---

## 2. Architecture — one reusable core, thin front-ends

```
  ┌─ ndm_media  (reusable CORE — src/fs/ndm_media.{c,h}, core 0) ──────────────┐
  │  list_images(ctrl)            attached(ctrl,unit)                          │
  │  attach(ctrl,unit,name)       eject(ctrl,unit)                             │
  │  read(ctrl,unit,pos,buf,len)  write(...)  size(...)  present/readonly(...) │
  │  config_load()  config_save()   (/ndm.cfg)                                 │
  └──────┬─────────────────────────────┬──────────────────────────┬───────────┘
   front-end 1 (now)          front-end 2 (later)          consumer (later)
  ┌───────┴────────┐        ┌──────────┴──────────┐     ┌────────┴──────────┐
  │ `floppy`       │        │ ESP32-over-SPI       │     │ nd_storage backend │
  │  console       │        │  media messages      │     │  (floppy/SMD cores │
  │  sub-shell     │        │  (same API calls)    │     │   via core-1 loop) │
  └────────────────┘        └─────────────────────┘     └────────────────────┘
```
**All logic lives in `ndm_media`.** The console sub-shell and the future ESP32 handler are thin
translators; they never duplicate attach/list/block logic. The device cores never touch FatFs —
they go through `nd_storage`, whose core-0 worker calls `ndm_media_read/write`.

---

## 3. The reusable API (`ndm_media.h`)

```c
typedef enum { NDM_CTRL_FLOPPY = 0, NDM_CTRL_SMD, NDM_CTRL_SCSI, NDM_CTRL_WD,
               NDM_CTRL_COUNT } ndm_ctrl;

#define NDM_NAME_MAX 64     /* 8.3 is enough, but LFN images exist */

/* --- attachment / discovery (console + ESP32 front-ends) --------------- */

/** List *.img/*.IMG files in a controller's folder. Fills names[0..max-1];
 *  returns the count found (may exceed max — then it is truncated). */
int  ndm_media_list(ndm_ctrl ctrl, char names[][NDM_NAME_MAX], int max);

/** Attach a file (filename only — the controller's folder is implied; a
 *  leading '/' overrides with an absolute path). Closes any current image on
 *  that unit first. Persists to /ndm.cfg. @return true on success. */
bool ndm_media_attach(ndm_ctrl ctrl, uint8_t unit, const char *filename);

/** Detach + close the image on a unit. Persists. */
bool ndm_media_eject(ndm_ctrl ctrl, uint8_t unit);

/** Attached filename (folder-relative), or NULL if the unit is empty. */
const char *ndm_media_attached(ndm_ctrl ctrl, uint8_t unit);

/* --- block IO (the nd_storage backend + diagnostics) ------------------- *
 * BYTE-POSITION addressed, matching the oracle (ReadBlockFromStorage(unit,
 * pos, byteCount)). The DEVICE core owns geometry (CHS->byte offset); media
 * just moves bytes at an offset in the file. */
bool     ndm_media_read (ndm_ctrl ctrl, uint8_t unit, uint32_t pos, uint8_t *buf,       uint32_t len);
bool     ndm_media_write(ndm_ctrl ctrl, uint8_t unit, uint32_t pos, const uint8_t *buf, uint32_t len);
uint32_t ndm_media_size (ndm_ctrl ctrl, uint8_t unit);   /* file length, 0 if empty */
bool     ndm_media_present (ndm_ctrl ctrl, uint8_t unit);
bool     ndm_media_readonly(ndm_ctrl ctrl, uint8_t unit);

/* --- config ------------------------------------------------------------ */
void ndm_media_config_load(void);   /* read /ndm.cfg + open attached images  */
void ndm_media_config_save(void);   /* write /ndm.cfg                        */

/* Introspection for front-ends (controller descriptor). */
const char *ndm_media_ctrl_name(ndm_ctrl ctrl);   /* "floppy", "smd", …      */
uint8_t     ndm_media_ctrl_units(ndm_ctrl ctrl);   /* 2, 5, 7, 4             */
```

**State per (ctrl, unit):** attached filename, an open `FIL` (kept open while attached so block
IO is a seek+read, not an open per request), size, read-only flag. Media holds ONE `ndm_fs`
reference the whole time any image is open.

**[DECISION] Keep the FIL open vs open-per-IO.** Proposed: keep it open (fast, and a floppy image
is small). Risk: an open handle blocks a clean card pull; `eject` and card-swap must close first.

---

## 4. Path resolution & defaults

- `attach(ctrl, unit, "GAMES.IMG")` → `/floppy/GAMES.IMG` (folder from the descriptor).
- `attach(ctrl, unit, "/abs/path.img")` (leading `/`) → used verbatim.
- **Default at boot:** if `/ndm.cfg` has no entry for a unit, media tries the default
  `/<folder>/<PREFIX><unit><ext>`; if that file exists it is attached, else the unit is empty.
- Missing folder (e.g. no `/floppy`) → all that controller's units empty; `list` says "no folder".

---

## 5. Config file `/ndm.cfg`

Simple `key = value`, one per line, `#` comments. Filename-only values (folder implied):
```
# NDModulE media config
floppy.0 = FLOPPY0.IMG
floppy.1 = GAMES.IMG
smd.0    = SMD0.IMG
# unlisted units use their default image if present, else stay empty
```
- **Loaded** once the FAT mounts (media takes its `ndm_fs` ref then).
- **Saved** on every `attach`/`eject` (rewritten whole — it is tiny).
- Distinct from the flash-backed debug settings (`ndm_settings`), which stay in flash (no SD
  needed). Media config needs the card anyway, so it lives on the card.
- **[DECISION]** file name `/ndm.cfg` vs `/config.txt` vs `/NDMODULE.CFG`.

---

## 6. The `floppy` console sub-shell (front-end 1, phase 1)

Enters a mode (like `dos`/`debug`), reusing `console_enter_mode`. Shows status on entry:
```
ndm> floppy
 floppy 0: FLOPPY0.IMG   (1261568 bytes)
 floppy 1: <empty>
floppy> list
 images in /floppy:
   1  FLOPPY0.IMG    1261568
   2  GAMES.IMG      1261568
   3  SINTRAN.IMG     315392
floppy> attach 0 2            # by list index …
 floppy 0 <- GAMES.IMG
floppy> attach 1 SINTRAN.IMG  # … or by filename
 floppy 1 <- SINTRAN.IMG
floppy> eject 1
 floppy 1 ejected
floppy> exit
```
Commands: `list`/`ls`, `status` (also on entry), `attach <0|1> <index|filename>`,
`eject <0|1>`, `help`, `exit`. Index resolves against the last `list` (front-end convenience; the
API is filename-based). All in space-aligned columns (copy-safe).

Only `floppy` gets a sub-shell (it is the hot-swap case). smd/scsi/wd get set via the generic
`image <ctrl> <unit> <file>` root command (phase 2) — same `ndm_media` calls.

---

## 7. Block IO ↔ nd_storage ↔ the device cores (later)

- Device cores (floppy, SMD) run on **core 1** and never call FatFs. They submit block
  read/write through `nd_storage` (async submit → completion), whose **core-0 worker** calls
  `ndm_media_read/write(ctrl, unit, pos, buf, len)`.
- Mapping: each registered device knows its `(ndm_ctrl, unit)`; the core-0 storage worker routes
  a device's request to that pair.
- **[TO CONFIRM against `NDDeviceCore/include/nd_storage.h`]** the exact backend callback
  signatures (`read_block`/`write_block`/`is_mounted`/`device_info`) and whether the seam keys by
  a single `unit` or needs the `(controller, unit)` pair threaded through. The `pos`/`len`
  byte-addressing above is chosen to match the oracle; verify it matches `nd_storage`.

---

## 8. ESP32-over-SPI front-end (front-end 2, later)

Rides the same SPI mux as terminals/HDLC (see memory *terminal-connect-plan*). Reserve media
message types, each a thin wrapper over the same `ndm_media` calls:
- `MSG_MEDIA_LIST  { ctrl }` → reply: array of names + sizes.
- `MSG_MEDIA_STATUS{ ctrl }` → reply: per-unit attached name/size.
- `MSG_MEDIA_ATTACH{ ctrl, unit, name }` → ok/err.
- `MSG_MEDIA_EJECT { ctrl, unit }`.
Because the logic is all in `ndm_media`, the ESP32 handler is ~one switch. No device or FAT code
is touched to add remote swap.

---

## 9. Open decisions
1. `/ndm.cfg` file name + exact format (§5).
2. Keep `FIL` open while attached vs open-per-IO (§3).
3. Winchester unit count (`wd0..wd3` = 4?) — confirm.
4. `nd_storage` backend signature + whether it threads `(controller, unit)` (§7).
5. Byte-position vs LBA×sector addressing for block IO (proposed: byte position, matches oracle).
6. Read-only policy: honour a FAT read-only attribute, or a per-unit `attach -ro` flag?

## 10. Phased plan
1. **`ndm_media` core** (descriptors, attach/eject/list/status, block read/write, `/ndm.cfg`) —
   testable from the console with a temporary `mediatest` diagnostic (read a block, hexdump it),
   no device cores needed.
2. **`floppy` sub-shell** — the console front-end; verify list/attach/eject/status on hardware.
3. **`image <ctrl> <unit> <file>`** root command for smd/scsi/wd.
4. **nd_storage wiring** — when the core-1 bus loop + block device cores land.
5. **ESP32 media messages** — when the SPI link exists.
