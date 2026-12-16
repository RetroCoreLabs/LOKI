# Device validation roadmap — SMD (full boot), tape streamer, Verilog cores, Tang handoff

**Status: PLAN (2026-07-21).** Requested by Ronny: complete the SMD controller with DMA
+ full boot, add the tape streamer, validate them with the floppy test programs, validate the
Verilog device cores (streamer / floppy / SMD), then hand the Verilog to the Tang-Nano FPGA
session to run on real hardware.

This plan builds directly on what the bus/DMA investigation just proved, so the hard part (the
bus) is already done.

---

## 0. What is already proven (do not re-do)

- **Floppy boots end-to-end.** `1560&` autoloads AND runs the TPE Monitor off the real
  `runSim/FLOPPY.IMG` through the portable C stack: PIO autoload byte server →
  `nd_floppy_dma.c` → `nd_dma_engine`/`nd_storage_queue` → the C bus master `NDCoreShim.cpp` →
  the real ND-120 CPU + bus RTL. 37 real sector reads, 37566 DMA cycles, 0 collisions.
- **The bus arbiter is fixed** (`PAL_44801A.v`, 3 PALASM transcription bugs — commit `77c140b`),
  with teeth-proven testbenches in `make test`. CPU + external DMA master no longer collide.
- **The C bus master works** (`NDCoreShim.cpp`): request→grant→address→data over the raw
  ND120_TOP pins (the same signals that become FPGA pins), value-0 read fixed (`c19cb96`).
- **The DMA + storage seams are shared, arbitrated singletons** (`nd_dma_engine`,
  `nd_storage_queue`) — SMD and the streamer plug into the SAME instances (see
  `docs/design/DMA-STORAGE-CONCURRENCY.md`; concurrency across controllers is a tracked item).
- **The sim wiring pattern exists** and is the template to copy: `DEVICECORE_FLOPPY` +
  `addFloppyCore()` + `NDCoreBlockBackend` + `test-floppy-core-iox` / `test-floppy-core-boot`.

So every phase below is "clone the floppy path for the next device", not new bus work.

---

## Phase A — SMD: complete implementation (DMA + full boot)

`nd_smd.c` already implements the SMD command/DMA data path (register-loaded, GO = control
word `+5` bit 2, C/H/S→LBA, DMA move; 73-check host test). It has **no boot/autoload path**.
Image: `~/repos/nd100x/SMD0.IMG` (75 MB, Ronny's).

### A1. Derive the SMD `&` boot contract from the microcode (like the floppy)
- Source: `nd-120/Code/Microcode/nd-120-delilah-K.uc` (+ `-L-from-K.uc`, the LISTING). The floppy
  contract lives in `NDDeviceCore/docs/floppy-autoload-microcode-contract.md`; write the SMD
  equivalent `docs/smd-autoload-microcode-contract.md`.
- KEY DIFFERENCE from the floppy: `1560&` (floppy) took the **PIO/BPUN byte-server** path
  (`LOAD1` bit 13 = 0 → `ETLO1`). A mass-storage disk boot (`1540&` SMD) is expected to take the
  **MASS/DMA** path (bit 13 = 1 → `MASS`), i.e. the microcode programs the controller and DMAs a
  boot sector into memory rather than polling bytes. CONFIRM which path `1540&` actually drives
  and the exact register/GO sequence + where the boot sector lands. Mark every UNVERIFIED
  assumption (the floppy doc's discipline).
- Cross-check against the oracle `~/repos/nd100x/src/devices/.../deviceSMD*` and the
  SMD-CONTROLLER-PROGRAMMING-GUIDE (NDInsight). NB the oracle may stub autoload (the floppy's
  did) — the microcode is the authority.

### A2. Implement SMD autoload in `nd_smd.c` (host-test FIRST)
- Add the boot path behind the same seams (no new bus code). If MASS/DMA: on the boot GO, DMA the
  boot sector(s) from `SMD0.IMG` (via `nd_storage_queue`) into ND memory (via `nd_dma_engine`),
  then raise ready/interrupt — the microcode jumps to it.
- Extend `test/test_smd.c`: feed the boot sequence, assert the DMA/storage requests and the
  loaded words. Keep 100% green under `-Werror`. No stdio in the core.

### A3. Sim wiring (mirror the floppy exactly)
- `runSim/Makefile`: add `DEVICECORE_SMD ?= 0` → `-DND120_DEVICECORE_SMD`, add `nd_smd.c`, set
  `DEVICECORE_BUSMASTER := 1`, `$(error)` if `VERILOG_TAPE != 0` (no Verilog SMD on the window).
- `NDDeviceCoreAdapter.cpp`: `addSmdCore()` mirroring `addFloppyCore()` — `NDCoreBlockBackend`
  over `ND120_SMDCORE_IMG` (default `SMD0.IMG`), `nd_storage_queue`, the shared `ndcore_shim_hal()`
  bus master, `nd_smd_init(thumbwheel 0 → base 01540, ident 017, level 11)`; print the
  `registered:` line a gate greps. Guard so no C++ SMD model is also registered.
- `NDBus.cpp`: SMD registration under `ND120_DEVICECORE_SMD` (additive, like the floppy).

### A4. IOX-level validation FIRST (cheapest gate — prove the command/DMA path)
- Before boot, drive the SMD register sequence by hand from OPCOM `IO/` (the technique that
  proved the floppy): load address/CHS registers, GO, poll status — over the real bus + fixed
  arbiter. `make test-smd-core-iox`. This isolates the SMD command/DMA path from the boot loader.

### A5. Full boot
- `1540&` (`SCRIPT_CMD_SBOOT` already exists) → SMD autoloads + the loaded program runs. Assert
  the `no BPUN pre-deposit` banner + an executed-program landmark, mirroring `test-floppy-core-boot`.
- `make test-smd-core-boot`, `ND120_SMDCORE_IMG=~/repos/nd100x/SMD0.IMG`.

### A6. Gate + regression
- Add `test-smd-core-iox` / `test-smd-core-boot` to `Verilog/Makefile` (heavy gates, `test-full`,
  NOT the fast `run_all_tests.sh`). Keep `verify-devicecore-c-only` as layer 3.

**Risk:** the SMD boot path is the real unknown (the microcode may not autoload SMD the way we
expect; the 75 MB image geometry must match `nd_smd.c`'s C/H/S→LBA). A4 de-risks by proving the
data path before the loader.

---

## Phase B — Tape streamer (QIC-02): NET-NEW device

There is **no streamer code anywhere** (the done "tape" = TAPE-400 papertape, a different device).
This is a new device core, not a wiring job.

### B1. Source the contract
- `NDInsight/SINTRAN/Devices/FloppyDMA/08-streamer-tape.md` (QIC-02 streamer, previously "not
  emulated"), the oracle `~/repos/nd100x`, and the microcode. Write
  `NDDeviceCore/docs/streamer-contract.md`.

### B2. New core `NDDeviceCore/src/nd_streamer.{c,h}` + `test/test_streamer.c`
- QIC-02 is a DMA framing/streaming tape controller. Decide block vs char seam (likely block-ish
  DMA over `nd_dma_engine` + `nd_storage_queue`, streaming semantics). Host-test to 100%.
- Register it in `CMakeLists.txt` + `tests/`.

### B3. Sim wiring + validation
- `DEVICECORE_STREAMER` + `addStreamerCore()` + a streamer image; IOX-level gate then, if it has a
  boot path, a boot gate. Same pattern as A3–A6.

**Risk:** highest-effort item; the streamer contract is the least-documented. Scope B1 before
committing to B2.

---

## Phase C — Validate the Verilog device cores (floppy / SMD / streamer)

These RTL cores (`ND_FLOPPY_DMA.v`, `ND_SMD.v`, and a streamer that does NOT yet exist) are the
**other session's work** — guardrail: we do not modify them. "Validate" here = build an
**equivalence gate**: the same stimulus into the Verilog core AND the portable C core, assert
identical bus behaviour (the seam-gate pattern already used for `ND_BUS_SLAVE` vs the C cores).

- Reuse the `Verilog/ND-BUS-DEVICES/BUS-IF/gate/` harness shape.
- KNOWN: `ND_FLOPPY_DMA.v` rejects Ronny's real bootable diskette (the C core now boots it) — so
  the floppy equivalence gate will DIVERGE; that divergence IS the finding to hand back to the
  Verilog-floppy owner, not something to "fix" on our side.
- Coordinate with the Verilog-floppy session (shared-file / boundary agreements in
  `nddevicecore-oracle` memory). Do NOT edit the `.v` cores.

---

## Phase D — Hand over to the Tang-Nano FPGA session

Deliver to that session (it runs the C on RP2350 against the Tang rig / real ND-100):
- The validated portable C cores (floppy done; SMD after Phase A; streamer after B) — via the
  `NDDeviceCore` submodule (`Verilog/ND-BUS-DEVICES/portable`, now wired).
- The bus-master + arbitration facts: the raw ND120_TOP pin set the C master drives/reads, and the
  arbiter fix (the FPGA CPU must carry the corrected `PAL_44801A`). The Tang rig's pin map is in
  the `ndmodule-pico-ndbus` skill; the bring-up ladder is `fpga/tang-nano-20k/nd-bus-test`.
- The signal list that MUST reach FPGA pins for an external master to arbitrate correctly (from
  the arbitration analysis: `BREQ_n`, `OUTGRANT_n`, `BMEM_n`, `BAPR/BDAP/BINPUT/BDRY`, `BD` — and
  the open question of whether `INGRANT_n` needs a top-level input; see the arbitration findings).
- A short handoff doc: what's proven in Verilator, what needs real-silicon proof (5V shifting,
  backplane loading, the 50/100 ns windows — Verilator can't prove these; validation ladder D→E).

---

## Order, and why

1. **Phase A (SMD)** first — the core exists, the image exists, it clones the proven floppy path;
   highest value / lowest risk. Do A4 (IOX) before A5 (boot) to de-risk the loader.
2. **Phase C floppy equivalence gate** can run in parallel (independent of A) — cheap, and it
   documents the known ND_FLOPPY_DMA.v divergence for the other owner.
3. **Phase B (streamer)** — net-new; scope B1 before building.
4. **Phase D (Tang handoff)** — after each device is Verilator-validated; incremental (hand off
   floppy now, SMD after A, streamer after B).

## Guardrails (unchanged)
- Never modify the Verilog device cores (`ND_*.v`) — other session's work; additive-only on
  shared files (`runSim/Makefile`, `Verilog/Makefile`, `NDBus.cpp`, `NDDevices.*`, `Run120.cpp`).
- No stdio / pico-sdk / FreeRTOS / Verilator in `NDDeviceCore`.
- Every gate: `verify-devicecore-c-only` (no Verilog IO device elaborated) + a negative assertion.
- Log files ≤ 500 MB (`ulimit -f 512000`); latch repeating diagnostics.
- Don't mention the assistant in commits.

## Cross-references
- `NDDeviceCore/docs/floppy-autoload-microcode-contract.md`, `floppy-1560-boot-trace.md`
- `docs/design/DMA-STORAGE-CONCURRENCY.md` (shared engine/queue + PSRAM cache, still TODO)
- memory: `nd120-bus-arbiter-fix`, `nddevicecore-oracle`, `ndmodule-firmware`
- `ndmodule-pico-ndbus` skill (Tang rig, pin map, bring-up ladder)
