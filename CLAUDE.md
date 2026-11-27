# CLAUDE.md

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## What this is

NDModulE is the firmware + KiCad hardware for an **RP2350** (Olimex PICO2-BB48R) card that
plugs into a Norsk Data **ND-100 / ND-110 / ND-120** backplane and emulates ND peripherals
(papertape TAPE-400, floppy DMA, SMD disk, terminal, line printer). See `README.md` for the
full board/architecture story; there is a matching skill **`ndmodule-pico-ndbus`** — invoke it
when working here. C style is governed by the **`embedded-c-style`** skill (snake_case, banner
file headers, Allman braces, dense WHY comments) — follow it for all `nd_*`/`ndm_*` C.

## The central design idea (do not violate)

Device logic is written **once**, in dependency-free portable C99, in the `lib/NDDeviceCore`
submodule (its own repo). The **exact same `.c` files** compile into two places:

1. The **ND-120 Verilator simulation** (repo `nd-120`), where they are proven against the
   real CPU RTL via equivalence gates (`make test-tape-core`, etc.) *before* touching hardware.
2. This **RP2350 firmware**, linked as the `nddevicecore` static library.

The seam is the header `lib/NDDeviceCore/include/nd_bus_hal.h` + the `nd_device` vtable in
`nd_device.h` (five entry points: `reset` / `tick` / `read` / `write` / `ident`).

**Absolute rule:** nothing under `lib/NDDeviceCore/` may include pico-sdk, FreeRTOS, Verilator,
or stdio. Pull any of those in and the equivalence gate dies and the firmware loses its only
proof of correctness. That library builds with `-Wall -Wextra -Wpedantic -Werror` — a warning
is a defect there.

## Firmware runtime architecture

**FreeRTOS SMP on BOTH cores (`configNUMBER_OF_CORES 2`); the bus loop is a FreeRTOS task
pinned to core 1.** (Pivoted 2026-07-19 — the old "core 1 is bare-metal, `configNUMBER_OF_CORES
1`" design is retired. See README for the reasoning history.)

| Core | Runs | Rules |
|---|---|---|
| 1 | PIO, bus protocol, the `nd_device` cores | A FreeRTOS task, but PINNED to core 1 at top priority and never-blocking, so it OWNS core 1. Managed stack + overflow checking. Avoids the kernel on the hot path (latency), so it still does not block/take a mutex there — a *choice* for the 8 µs deadline, not a hard limit |
| 0 | FreeRTOS: console/menu, SD, USB CDC, config, LEDs, diagnostics | Everything with slack |
| — | lock-free SPSC ring (`src/bus/nd_spsc.h`) between them | **Not** a FreeRTOS queue — kept because a kernel lock on the 8 µs hot path costs latency, not because core 1 "can't" enter the kernel |

The hard constraint is the **8 µs total bus cycle** (PIO owns the tighter 50/100 ns windows). The console is **USB CDC only** (UART stdio
is off — GPIO0/1 carry companion-chip INT lines). A fatal fault records a reason code in a
watchdog SCRATCH register and reboots (never halts — a halt bricks USB); the console self-reports
the crash reason on the next boot.

## Source layout

- `lib/NDDeviceCore/` — the portable cores (submodule). `src/nd_*.c` cores, host tests in `test/`.
- `src/bus/` — the core-1-pinned bus-loop task, the virtual/gpio transports, device registry, SPSC ring, watchpoint.
- `src/app/` — core-0 FreeRTOS tasks: console, command table, DOS shell, settings, timekeeping, chip/build info.
- `src/fs/` — FatFs (vendored in `external/FatFs`) over microSD SPI; `dos` shell rides this.
- `src/ndfs/` — embedded `norskdata-ndfs` (submodule) for inspecting ND filesystem images; runs on a dedicated PSRAM heap.
- `src/dbg/` — bus debug logger (`debug` command + `/log.txt` sink).
- `src/hal/rp2350-card/` and `src/hal/rig-tang/` — two implementations of one bus HAL; **CMake picks one**, there is no `#ifdef` choosing between them.
- `boards/olimex_rp2350_pico2_bb48r.h` — local board header (pico-sdk ships none; `PICO_BOARD=pico2` would be wrong).

## Build & test

Build system is CMake + Ninja via the Raspberry Pi Pico VS Code extension. `PICO_PLATFORM` is
`rp2350-arm-s`, pico-sdk **2.3.0** (needs `hardware_psram`; do not downgrade). Toolchain, ninja,
and picotool live under `~/.pico-sdk/`.

Firmware build (the `build/` dir is already configured):
```powershell
& "$env:USERPROFILE/.pico-sdk/ninja/v1.13.2/ninja.exe" -C build
```
Reconfigure (e.g. after changing a `NDM_*` option). Note this is a **cross build** — the output
is `build/ndmodule.uf2`, not a host binary:
```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
```
Flash: use the VS Code "Run Project" task (picotool `load -fx`) or the "Flash" task (openocd).
**Never kill a running build/app or ask to reset the board without explicit permission** — ask the
user to put the board in BOOTSEL / relaunch instead.

Host unit tests live in **NDDeviceCore** (they are the portable cores' tests, run on the host, not
on the RP2350). They are off in firmware builds (`NDDEVICECORE_BUILD_TESTS OFF`). To run them,
configure that library standalone with tests on and use CTest:
```powershell
cmake -S lib/NDDeviceCore -B lib/NDDeviceCore/build -DNDDEVICECORE_BUILD_TESTS=ON
cmake --build lib/NDDeviceCore/build
ctest --test-dir lib/NDDeviceCore/build --output-on-failure
```
A test passes only if it prints `TB_RESULT: PASS` (CTest enforces the regex — a silent test is a
failure). **Never create standalone test programs outside this unit-test setup** — clean up after.

**Host tests for the firmware layer** live in `test/host/` (separate CMake project, host gcc, same
`TB_RESULT: PASS` convention). They lift pure firmware logic off the Pico using a header shim
(`test/host/shim/` stands in for `hardware/sync.h` / `pico/time.h`), so the *same* `src/` `.c`
compiles on the host with no `#ifdef`. Covers `nd_spsc`, `nd_ndmem`, and the device registry /
`nd_devices_dispatch()`. To extend, add an `ndm_host_test(...)` line and (for entangled files)
extract the pure function first. Full plan: `docs/design/HOST-TESTABILITY.md`.
```powershell
cmake -S test/host -B build-host; cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

## Compile-time configuration (CMake options, not `#ifdef` ladders)

One firmware (`ndmodule`), one base (`src/main.c`); features toggle via CMake, which selects
whole **source sets** — `#ifdef` is reserved for small tweaks only. Key options:

| Option | Default | Effect |
|---|---|---|
| `NDM_HAL` | `card` | Bus HAL: `card` (PCB, PIO+latches+5V) or `rig` (Tang Nano 20K, direct 3.3V pins) |
| `NDM_ENABLE_FAT` | ON | FatFs on microSD (SPI1) |
| `NDM_ENABLE_DOS` | ON | `dos` shell (requires FAT) |
| `NDM_ENABLE_DEBUG` | ON | bus debug logger + core1→core0 event queue |
| `NDM_ENABLE_BUSSIM` | ON | virtual bus harness: `iox`/`ident` inject → real cores, **no pins** |
| `NDM_ENABLE_BUSGPIO` | OFF | Phase E real-pins backend — **UNVALIDATED**, drives physical ND-bus pins (requires BUSSIM) |
| `NDM_ENABLE_NDFS` | ON | embed `norskdata-ndfs`: `ndfs <file>` (requires FAT) |

The physical bus stage defaults **off** — a default build drives no bus pin (bus contention is
rated *Critical*). Bring-up "stages" are compile-time flags, not separate executables.

## Submodules

`git submodule update --init --recursive` — `lib/NDDeviceCore` and `lib/norskdata-ndfs` are
required; the FreeRTOS kernel is the **Raspberry Pi fork** pinned by commit SHA (upstream has no
RP2350 port; the fork has no tags). FatFs is a vendored source drop in `external/FatFs`, not a
submodule.

## Hard rules (each one exists because it was broken once)

- **Never silently drop or change a bus signal, pin assignment, or default** to make something
  fit (a pin budget, a build, a test). Surface the trade-off and get a decision FIRST.
- **"Done" must state its verification level explicitly**: host-test / Verilator / real-board
  (Olimex HIL). Never word a report so it implies hardware verification that didn't happen.

## Ground-truth docs (read before assuming)

- `docs/VERIFIED-FACTS.md` — ND bus / SMD / RP2350 facts, each with its proof source.
- `docs/BENCH.md` — the physical bench: COM ports, the never-detach Tang FT2232, board rules.
- `docs/EXTERNAL-SOURCES.md` — where the truth lives outside this repo (RTL, oracles, manuals).
- `docs/AGENT-BOUNDARIES.md` — which agent owns which repo/files; commit rules.
- `docs/DRIVING-THE-RIG.md` — how to build/flash/drive the board and emulators yourself.

## Gotchas the README calls out (do not silently "fix")

- **No CPLD, no 100 ns IDENT deadline.** The IDENT decision is bounded by the 8 µs cycle; the
  "100 ns window" is a soft target. `CONTROLLER-DESIGN.md`'s "Critical Issues / add CPLD" text is
  stale and superseded — a trap. See README open issue #1.
- **RP2350-E9 is present (A2 silicon on the bench).** Every pull-**down** must be 4.7 kΩ (not the
  doc's 10 kΩ). Pull-ups are unaffected.
- All LOKI design docs are in `docs/design/` (main one: `docs/design/CONTROLLER-DESIGN.md`) and the
  KiCad projects are in `hardware/kicad/revN/`, one folder per board revision (`rev1/` is current). `NDInsight/SINTRAN/Devices/BusSignals/` keeps only
  reference material (ND manual PDF, backplane photos, datasheets) — see `docs/EXTERNAL-SOURCES.md`.

## House rules (from global instructions)

- Windows shell is PowerShell (or the Bash tool for POSIX) — never `cd E:\...` to change drive
  without actually switching drives. Give **full paths** for any created/modified markdown file.
- Keep and add comments generously; never delete a comment just for style. Only replace one that
  is factually wrong.
- Never mention Claude/AI in git commits. Always verify a change compiles before reporting success.
- Do not assume — when in doubt, ask (use the AskUserQuestion interview tool, recommended option first).
