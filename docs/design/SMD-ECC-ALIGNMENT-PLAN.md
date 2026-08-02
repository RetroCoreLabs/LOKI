# SMD / ECC full-alignment plan (TPE-driven: nd100x → Pico → Verilog)

**Goal:** one canonical behavior for the SMD / ECC disk controller across **four**
implementations — nd100x oracle (C), **RetroCore driver (C#,
`E:\Dev\Repos\Ronny\RetroCore\Emulated.HW\ND\CPU\NDBUS\NDBusDiscControllerSMD.cs`)**, the
Pico `nd_smd` C core, and `ND_SMD.v` (Verilog) — proven by **100 % pass of the ND TPE
diagnostic test programs**, plus real
**multi-disk** support (today only single-disc boot works). TPE is the single source of
truth: run it green on the nd100x oracle first, then use it as the conformance bar for the
Pico C core (`nd_smd`) and the Verilog (`ND_SMD.v`). Where the emulator/oracle and TPE
disagree, **TPE (real hardware behavior) wins**; where RTL and C disagree, the RTL wins and
the C core is corrected.

## Why this plan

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

## Current state (done)

- **`nd_smd` (Pico C core):** controller-type dimension added — `nd_smd_controller`
  {15MHz(default),10MHz,ECC,BIG} + `nd_smd_set_controller` + derived `has_flipflops`.
  Non-flip-flop (ECC/BIG) loads word counter / core address / ECC control in a single write
  (the mass-boot single `+7` write), reads full value, core-addr bits 16-17 from ctl bits
  5-6. Both card-generation discriminators fixed: **seek-condition bit 12** and
  **ECC-pattern bit 14** now track `has_flipflops`. Boot-contract + discriminator host tests
  pass; ARM firmware builds. Primary sources: ND-11.013.01A (ECC), ND-11.020.01 (15MHz),
  nd100x oracle. Seam contract: `docs/design/SMD-CONTROLLER-TYPE-SEAM.md`.
- **Open (deferred to this plan):** ISSUE 1/2/3 behavioral resolution; multi-disk.

## Phases

### Phase 0 — TPE ground truth on nd100x  *(prerequisite for all alignment)*

> **DONE — DISC-TEMA understood.** The conformance reference (every FUNCTION test section,
> bit-level pass conditions, the resolved ISSUE 1/2/3, and the per-implementation gap list)
> is captured in `docs/design/DISC-TEMA-CONFORMANCE.md`, distilled from ND-830005.3 Chapter 5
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

### Phase 1 — Multi-disk support  *(diagnose first — do not assume where the limit is)*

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

### Phase 2 — Align the Pico C core (`nd_smd`) to TPE ground truth
2.1 Resolve ISSUE 1/2/3 to Phase 0's canonical answers (e.g. narrow illegal-load to keep
    active set if TPE requires; keep or change unit 4-7). Update code + the DIVERGENCE
    comments to match reality.
2.2 Add TPE-derived host tests (the register-level test sections) so `nd_smd` is pinned by
    TPE, not only by the oracle.
2.3 Full host suite green; ARM firmware builds.

### Phase 3 — Align the Verilog (`ND_SMD.v`)  *(nd-120 LLM's lane — I provide the contract)*
3.1 Add the `has_wc_flipflop` strap (per the seam doc).
3.2 Bring `ND_SMD.v` to the same TPE-canonical behavior (error bits, unit select,
    discriminators, single/two-write register loads).
3.3 Equivalence gate: `nd_smd` C core vs `ND_SMD.v`, both driven through the TPE sections,
    prove agreement for **both** controller types. RTL wins on any residual disagreement →
    back-port to the C core.
3.4 (Stretch) SMD Verilator boot gate: real SINTRAN boots from the SMD image via `ND_SMD.v`.

## Ownership / lanes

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

## Follow-on (AFTER SMD/ECC is 100% across all code bases)

- **Winchester (ST506 / "HD") multi-disk support + test.** Winchester is a separate device
  type (`ResolveDeviceTypeCode` → `"HD"`, distinct from the `"BD"` class that SMD/ECC/HAWK
  share), so it can be used *together* with an SMD/ECC controller. It needs the same
  multi-disk routing verification + a cross-unit test, mirroring the SMD work. Deferred until
  SMD/ECC conformance (DISC-TEMA) is validated 100% on all four implementations.
- Note: only ONE BD-class controller (SMD *or* ECC) is used at a time, so the "first BD
  controller" resolution ambiguity in `ResolveBootDevice` is not a real concern for this
  usage; no fix needed there now.

## Follow-on — Pico firmware: persistent device configuration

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

## Open questions to answer before Phase 0

1. Where are the ND SMD/ECC **TPE diagnostic program** images, and the run recipe on nd100x?
2. Is **nd100x** mine to modify, or yours?
3. Multi-disk target: how many controllers/units does the board support, and where do the
   per-unit images come from (SD-card files)?
