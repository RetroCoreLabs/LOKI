# 4. Media manager

*(Folds in the former `MEDIA-MANAGER.md`. Status: the `ndm_media` core, the `floppy`
sub-shell, block read/write and `/ndm.cfg` are IMPLEMENTED; the ESP32 front-end is
future.)*

The core-0 storage backend that maps disk-image FILES on the SD card to emulated
controller UNITS, lets you hot-swap them, and serves block read/write to the device
cores (through the block cache and bridge of chapter 3).

## 4.1 The model

```
┌────────────┬───────┬──────────────────────────────┬────────────┬──────────┐
│ controller │ units │ folder / default image       │ hot-swap   │ status   │
├────────────┼───────┼──────────────────────────────┼────────────┼──────────┤
│ floppy     │ 0-1   │ /floppy/FLOPPY0.IMG … 1       │ YES (main) │ live     │
│ smd        │ 0-4   │ /smd/SMD0.IMG … 4             │ rarely     │ live     │
│ scsi       │ 0-6   │ /scsi/SCSI0.IMG … 6           │ rarely     │ later    │
│ wd (winch) │ 0-3   │ /wd/wd0.img … 3   [ASSUMPTION]│ rarely     │ later    │
└────────────┴───────┴──────────────────────────────┴────────────┴──────────┘
```
- `ndm_ctrl` enum: `NDM_CTRL_FLOPPY=0, NDM_CTRL_SMD, NDM_CTRL_SCSI, NDM_CTRL_WD,
  NDM_CTRL_COUNT`.
- Folder is **lowercase** and named by controller; default filename is
  `<PREFIX><unit><ext>`. Case split: floppy/smd/scsi use `FLOPPY0.IMG` (upper,
  `.IMG`); wd uses `wd0.img` (lower, `.img`). FAT is case-insensitive (FatFs LFN) so
  this is cosmetic, but the DEFAULTS follow those names.
- Each controller is a static descriptor (folder, prefix, ext, unit count) — adding
  scsi/wd later is one table row.

## 4.2 Architecture — one reusable core, thin front-ends

**All logic lives in `ndm_media` (`src/fs/ndm_media.{c,h}`, core 0).** The console
sub-shell and the future ESP32 handler are thin translators; they never duplicate
attach/list/block logic. The device cores never touch FatFs — they go through
`nd_storage`, whose core-0 worker calls `ndm_media_read/write` (via the block cache).

## 4.3 The reusable API (`ndm_media.h`)

```c
#define NDM_NAME_MAX 64     /* 8.3 is enough, but LFN images exist */

/* attachment / discovery (console + ESP32 front-ends) */
int  ndm_media_list  (ndm_ctrl ctrl, char names[][NDM_NAME_MAX], int max);
bool ndm_media_attach(ndm_ctrl ctrl, uint8_t unit, const char *filename);  /* closes current first; persists */
bool ndm_media_eject (ndm_ctrl ctrl, uint8_t unit);                        /* persists */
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
void ndm_media_config_load(void);   /* read /ndm.cfg + open attached images */
void ndm_media_config_save(void);   /* write /ndm.cfg */
const char *ndm_media_ctrl_name(ndm_ctrl ctrl);    /* "floppy", "smd", … */
const char *ndm_media_ctrl_folder(ndm_ctrl ctrl);  /* "/floppy", … */
uint8_t     ndm_media_ctrl_units(ndm_ctrl ctrl);   /* 2, 5, 7, 4 */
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

## 4.4 Path resolution, defaults, config

- `attach(ctrl, unit, "GAMES.IMG")` → `/floppy/GAMES.IMG` (folder from the
  descriptor). A leading `/` is used verbatim as an absolute path.
- **Default at boot (`apply_defaults`):** if `/ndm.cfg` has no entry for a unit,
  media tries `/<folder>/<PREFIX><unit><ext>`; if that file exists it is attached,
  else the unit stays empty. Missing folder → all that controller's units empty.
- **`/ndm.cfg`** — simple `key = value`, one per line, `#` comments, filename-only
  values (folder implied):
  ```
  # NDModulE media config
  floppy.0 = FLOPPY0.IMG
  smd.0    = SMD0.IMG
  # unlisted units use their default image if present, else stay empty
  ```
  Loaded once the FAT mounts; saved (rewritten whole, it is tiny) on every
  attach/eject. Distinct from the flash-backed debug settings (`ndm_settings`);
  media config needs the card anyway, so it lives on the card. The pure line parser
  is `src/fs/ndm_media_parse.c` (`ndm_media_parse_cfg_line`), host-tested by
  `host_media_parse`.

## 4.5 The `floppy` console sub-shell

Enters a mode (like `dos`/`debug`), reusing `console_enter_mode`; shows status on
entry. Commands: `list`/`ls`, `status`, `attach <0|1> <index|filename>` (index
resolves against the last `list`, or by filename), `eject <0|1>`, `help`, `exit`.

```
ndm> floppy
 floppy 0: FLOPPY0.IMG   (1261568 bytes)
 floppy 1: <empty>
floppy> list
   1  FLOPPY0.IMG    1261568
   2  GAMES.IMG      1261568
floppy> attach 0 2            # by list index …
floppy> attach 1 SINTRAN.IMG  # … or by filename
floppy> eject 1
floppy> exit
```

Only `floppy` gets a sub-shell (the hot-swap case). smd/scsi/wd are set via
`/ndm.cfg` (a generic `image <ctrl> <unit> <file>` root command is the planned
addition — same `ndm_media` calls).

## 4.6 Block IO ↔ nd_storage ↔ the device cores

Device cores run on **core 1** and never call FatFs. They submit block read/write
through `nd_storage` (async submit → completion), whose core-0 worker
(`nd_core1_bridge_service`) calls `ndm_bcache_read/write` → `ndm_media_read/write`
(chapter 3). Each registered device knows its `(ndm_ctrl, unit)`; the bridge routes a
request to that pair. Positions are BYTE positions (`lba × block_size`); block size
is the driver's business (SMD 1024 B/sector; floppy 512 vs 1024 by image size).

## 4.7 ESP32-over-SPI front-end (future)

Rides the same SPI mux as terminals/HDLC. Reserve media message types, each a thin
wrapper over the same `ndm_media` calls: `MSG_MEDIA_LIST{ctrl}`,
`MSG_MEDIA_STATUS{ctrl}`, `MSG_MEDIA_ATTACH{ctrl,unit,name}`,
`MSG_MEDIA_EJECT{ctrl,unit}`. Because the logic is all in `ndm_media`, the ESP32
handler is ~one switch — no device or FAT code is touched to add remote swap.

## 4.8 Open decisions (from the original design)

1. Winchester unit count (`wd0..wd3` = 4?) — confirm.
2. Read-only policy: honour a FAT read-only attribute, or a per-unit `attach -ro`
   flag? (Today: FAT open falls back to read-only if `FA_WRITE` fails.)
3. Byte-position addressing (chosen, matches the RetroCore C# oracle
   `ReadBlockFromStorage(unit,pos,byteCount)`) vs LBA×sector.
