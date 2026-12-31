# LOKI controller card - KiCad projects

One folder per board revision. Each folder is a complete, self-contained KiCad project:
its symbol and footprint libraries (`symbols/`, `footprints/`, `3d/`) are referenced through
`${KIPRJMOD}`, so a revision opens correctly wherever the repo is checked out and does not
depend on any other revision's files.

| Folder | Status |
|---|---|
| [`rev1/`](rev1/) | **Current.** Made; runs on the bench. Project: `rev1/LOKI.kicad_pro`. Interactive BOM, manufacturing files and board notes: [`docs/HARDWARE.md`](../../docs/HARDWARE.md) |

## Starting a new revision

Copy the whole previous folder to the next number (`rev1/` -> `rev2/`), add a row above, and
make changes only in the new folder. A revision that has been sent to fabrication is frozen:
fixes go into the next revision, never back into it.

## Not kept in git

`*-backups/`, `*.kicad_prl` (per-user view settings) and `fp-info-cache` are ignored (see the
repo `.gitignore`); KiCad recreates them.
