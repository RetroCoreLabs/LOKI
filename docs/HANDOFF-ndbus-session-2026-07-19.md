# Handoff — ND-BUS session, 2026-07-19

Covers the RP2350 controller (NDModulE) + the new nd-120 RTL seam gate. The
skill `ndmodule-pico-ndbus` has the deep detail; this is the "where we are / what
next" snapshot.

## TL;DR

- **Phase D done + terminals done + PIVOTED to a core-1 FreeRTOS SMP task.**
- **Phase E** (real pins) has a **compiling bit-bang scaffold** (default OFF).
- **First RTL seam gate PASSES** in Verilator (C core through real `ND_BUS_SLAVE.v`).
- **One open blocker:** a timing-sensitive core-1 memory-corruption **race**,
  currently *masked* by a guard. Needs an SWD watchpoint (probe → morning).

## Repo / branch / commit state

| Repo | Branch | Key commits |
|---|---|---|
| LOKI (this repo, then named NDModulE) | `main` | `94b9530` Phase D SPSC + terminals · `4ab6e5e` SMP pivot + guard · `aaa24f6` Phase E scaffold |
| [nd-120](https://github.com/RetroCoreLabs/nd-120) | `nd-bus-seam-gate` | `56512bb` the seam gate (branched off `clock-enable-fix`, gate files only) |

NDModulE default `ninja` build is clean. The bench board (COM7) is running the
stable guard build. nd-120 `clock-enable-fix` and its uncommitted work are untouched.

## What each piece is

1. **Core-1 bus loop = FreeRTOS SMP task** (`src/bus/nd_busloop.c`,
   `include/FreeRTOSConfig.h` `configNUMBER_OF_CORES=2`). Retired bare-metal
   `multicore_launch_core1`. Justified by re-verified timing: 50 ns latch / 100 ns
   IDENT are PIO/hardware windows no CPU meets; the core only sees the 8 µs cycle.
   Cross-core bridges (`nd_core1_bridge`, `nd_terminal_backend`) kept so FatFs/
   printf stay on core 0. All core0↔core1 channels are lock-free SPSC rings
   (`nd_spsc.h`), NOT pico `queue_t` (which deadlocked core 1).
2. **Terminals** (`nd_terminal_backend.c` + 4 lines in `nd_devices.c`):
   console-multiplexed RX/TX, `connect <n>` (Ctrl-\ detach). Validated.
3. **Phase E scaffold** (`NDM_ENABLE_BUSGPIO`, default OFF): `nd_bus_pins.h`,
   `nd_bus_gpio.{c,h}` (bit-bang first cut), `docs/design/PHASE-E-PIO-BACKEND.md`.
   UNVALIDATED (no pins). Bring-up ladder + PIO plan + 5 open hw questions in the doc.
4. **RTL seam gate** (nd-120 `Verilog/ND-BUS-DEVICES/BUS-IF/gate/`): Verilator
   harness drives `ND_BUS_SLAVE.v` CPU-side and bridges the device side to a real
   `nd_lineprinter` core. `make` → `TB_RESULT: PASS` (6/6). See its README.

## THE OPEN BLOCKER — core-1 memory-corruption race (task #4)

- Symptom: under DMA-heavy bursts the core-1 loop wedges (heartbeat frozen),
  faulting on a **corrupted device/DMA pointer** at *different* locations each
  time (bare-metal substage 1005 = `g_devs[].vt`; SMP substage 1300 =
  `g_dma_engine`). Independent of stack size (only ~208 B used) and of
  bare-metal-vs-task. So it is a **timing race, not a stray OOB**.
- Ruled out: stack depth, SPSC index bugs (all bounded), `nd_ndmem` (bounds-
  checked), `block_buf` overflow (clamped to 1024 words).
- Current mitigation (SHIPPED, `4ab6e5e`): `nd_devices_check_integrity()` +
  `GUARD_AT()` in the bus loop snapshot the invariant pointers and re-verify each
  loop stage; on a break they **park core 1** (no fault) and report what/when/
  value in `info`. Its slight per-iteration slowdown *masks* the race — survived
  953 samples + 60 DMAs where the un-guarded loop wedged in ~120 injects.
- **Next (needs the SWD probe):** attach the dap-debugger, set a hardware WRITE
  watchpoint on `g_devs` (0x2000fbb4) / `g_dma_engine`, reproduce the burst,
  catch the offending instruction. That names the racing writer.

## Reproduce / validate

- Firmware: build `ninja -C build`; flash `picotool load -f -x build\ndmodule.uf2`;
  read COM7 at 115200 (DTR on, drain continuously). `info` shows CORE1
  heartbeat/sampled/stage + GUARD line. Stress: `debug` → `filter clear` →
  loop `iox write`/`ident`/`floppytest`.
- Seam gate: in the gate dir, `make VERILATOR=verilator_bin.exe NDDEVICECORE=<path to this repo>/lib/NDDeviceCore`
  (Windows/oss-cad-suite env — see the gate README for the exact PATH/VERILATOR_ROOT).
- Host device tests: `cmake -S lib/NDDeviceCore -B <b> -G "MinGW Makefiles"` +
  `ctest` — 9/9 pass in <1 s.

## Next steps (priority order)

1. **SWD watchpoint → root-cause the race** (task #4). Probe in the morning.
2. **Grow the seam gate**: terminal + IDENT + `ND_DMA_MASTER` (DMA) coverage;
   wire the nd-120 `portable` submodule so `NDDEVICECORE=` isn't needed; register
   in the machine-checkable test harness.
3. **Phase E on hardware**: wire the Tang-20K rig, walk the bring-up ladder rung 1
   (sniff) using the bit-bang backend, resolve the 5 open hw questions.
4. Only THEN add new controllers (SCSI/HDLC/…) — Ronny: validate existing first.
