# LOKI controller card - KiCad projects

One folder per board revision. Each folder is a complete, self-contained KiCad project:
its symbol and footprint libraries (`symbols/`, `footprints/`, `3d/`) are referenced through
`${KIPRJMOD}`, so a revision opens correctly wherever the repo is checked out and does not
depend on any other revision's files.

| Folder | Status |
|---|---|
| [`rev1/`](rev1/) | **Current - being worked on.** Routed, not fabricated yet. Project: `rev1/LOKI.kicad_pro` (renamed from `NDModuleE.kicad_pro`). Interactive BOM, manufacturing files and board notes: [`docs/HARDWARE.md`](../../docs/HARDWARE.md) |

## Starting a new revision

Copy the whole previous folder to the next number (`rev1/` -> `rev2/`), add a row above, and
make changes only in the new folder. A revision that has been sent to fabrication is frozen:
fixes go into the next revision, never back into it.

## Not kept in git

`*-backups/`, `*.kicad_prl` (per-user view settings) and `fp-info-cache` are ignored (see the
repo `.gitignore`); KiCad recreates them.

## History

`rev1/` came from Ronny's local KiCad working copy `NDModuleE-2026` (last schematic edits
6-8 May 2026). Older drafts (v1-v4, reduced, latch) stay outside the repo.
