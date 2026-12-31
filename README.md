<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/LOKI-logo.png">
    <source media="(prefers-color-scheme: light)" srcset="assets/LOKI-logo-dark.png">
    <img alt="LOKI — ND-100 Controller Emulator" src="assets/LOKI-logo-dark.png" width="640">
  </picture>
</p>

# LOKI

**LOKI is a plug-in controller card that emulates Norsk Data peripherals (tape, floppy, SMD, Winchester and SCSI disks)
for a real ND-100 / ND-110 / ND-120 computer, using an RP2350 microcontroller.**

*(Formerly NDModulE — the old name is still in code identifiers such as `ndmodule` and `NDM_*`.)*

[![release](https://img.shields.io/github/v/release/RetroCoreLabs/LOKI)](https://github.com/RetroCoreLabs/LOKI/releases/latest)
[![firmware](https://github.com/RetroCoreLabs/LOKI/actions/workflows/release.yml/badge.svg)](https://github.com/RetroCoreLabs/LOKI/actions/workflows/release.yml)
[![docs](https://github.com/RetroCoreLabs/LOKI/actions/workflows/docs.yml/badge.svg)](https://retrocorelabs.github.io/LOKI/)
[![Licence: MIT](https://img.shields.io/badge/licence-MIT-blue.svg)](LICENSE)

[Status](#status) · [Quick start](#quick-start) · [Building from source](#building-from-source) ·
[Repository layout](#repository-layout) · [Documentation](#documentation)

This repository holds the card's **firmware** (C, FreeRTOS, pico-sdk), its **KiCad hardware**, and
its design documents.

Documentation site, with search and every document in a menu: <https://retrocorelabs.github.io/LOKI/>.
Source and issues: <https://github.com/RetroCoreLabs/LOKI>. Ready-made firmware:
[the newest release](https://github.com/RetroCoreLabs/LOKI/releases/latest), and how to [load it](#quick-start).

![LOKI rev1: the card in 3D, with the DIN 41612 backplane connector, the bus latches and the sockets for the two modules](docs/hardware/loki-rev1-3d.png)

**[Open the interactive BOM](https://retrocorelabs.github.io/LOKI/docs/hardware/loki-rev1-ibom.html)** — board
front and back with every part, track and net. Files to order the board and what it is estimated to
cost are under [The board (rev1)](#the-board-rev1).

## Why it exists

The ND-100 family is a Norwegian 16-bit minicomputer range from the 1970s and 1980s. The machines
that survive need disc, floppy and tape controllers that are hard to find and harder to keep
running. LOKI replaces them with one modern card: it sits on the ND bus like a real controller and
keeps the media as image files on a microSD card.

The device logic is written **once**, in portable C, and proven against the real ND-120 CPU (in
Verilog, in simulation) *before* it touches hardware:

<p align="center">
  <img alt="NDDeviceCore: one portable C core above the bus HAL seam, running in the nd-120 simulation, on the Tang rig and on this card" src="assets/nddevicecore-layers.png" width="820">
</p>

The C core sits **above** the bus plumbing, where a real ND card's logic sits above its bus driver
chips and handshake PAL — a Z80 on a real 3106 doesn't wiggle BAPR either. That is what lets the
same `.c` run in Verilator and on the card.

## What you can use it for

- Emulating a TAPE-400 papertape reader, a floppy controller with DMA, an SMD and a Winchester
  disc controller, and a SCSI controller with discs and a tape drive on an ND-100 bus (device cores in `lib/NDDeviceCore`).
- Keeping disc and floppy images as files on a microSD card, mounting them from a USB console
  (`floppy`, `dos`, `ndfs` commands — see [the console reference](docs/CONSOLE-REFERENCE.md)).
- Looking inside ND filesystem images on the card (embedded `norskdata-ndfs`).
- Watching bus traffic: a debug event stream, a dashboard and a log file on the SD card.

## Status

Only what has been checked:

- **Firmware runs on the rev1 board** (Olimex RP2350-PICO2-BB48R module and ESP32-S3) on the bench, with no
  bus attached: USB console, SD card, Wi-Fi, updates from GitHub, media manager, NDFS, and the virtual bus
  harness (devices driven from the console, no pins). See [Testing](docs/TESTING.md) for what was proven where.
- **Real bus pins: not run on hardware.** Two pin back ends exist, both off by default and marked
  unvalidated in `CMakeLists.txt`: `NDM_ENABLE_BUSGPIO` (polled gpio, for the slow Tang rig) and
  `NDM_BUS_PIO` (the PIO bus engine, for a real ND-100; simulated on the host only).
- **Tang Nano 20K rig:** 33 wires between the Olimex module and an ND-120 in a Tang Nano 20K
  ([Tang rig](docs/TANG-RIG.md)). Nothing is wired yet.
- **Board rev1:** made, with both modules running in it. It has not been in a backplane yet. See
  [Hardware](docs/HARDWARE.md).

## Prerequisites

| # | Requirement | Needed for | How to check |
|---|---|---|---|
| 1 | pico-sdk **2.3.0** (needs `hardware_psram`; do not downgrade) | firmware | the Raspberry Pi Pico VS Code extension installs it under `~/.pico-sdk/` |
| 2 | Arm GCC toolchain, CMake ≥ 3.13, Ninja | firmware | `cmake --version`, `ninja --version` |
| 3 | picotool | flashing | `picotool version` |
| 4 | Submodules | everything | `git submodule status` |
| 5 | Host gcc + CMake | host tests | `gcc --version` |
| 6 | KiCad 9 | hardware | opens `hardware/kicad/rev1/LOKI.kicad_pro` |

## Quick start

Load the [newest release](https://github.com/RetroCoreLabs/LOKI/releases/latest): `loki-slots.uf2` and `loki.uf2`.
You need [picotool](https://github.com/raspberrypi/picotool). Hold the module's BOOT button while you plug in its USB
cable, then:

```sh
picotool load -f loki-slots.uf2    # once: divides the flash in two places for a program
picotool reboot -f -u
picotool load -f -x loki.uf2
```

Open the board's USB serial port in a terminal and type `help`. Later versions need no cable: with an SD card in and
[Wi-Fi set up](docs/COMPANION-LINK.md), type `update install`. This release is for the bench: it does not
drive the ND-100 bus.

To build it yourself:

```sh
git clone --recursive https://github.com/RetroCoreLabs/LOKI.git
cd LOKI
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
ninja -C build                     # makes build/ndmodule.uf2
picotool load -fx build/ndmodule.uf2   # board in BOOTSEL mode
```

## Building from source

- **Firmware.** One firmware, `ndmodule` (`build/ndmodule.uf2`), from one base (`src/main.c`).
  CMake options pick features and whole source sets; `#ifdef` is for small tweaks only. The bus
  HAL is chosen with `-DNDM_HAL=card` (default, the PCB) or `-DNDM_HAL=rig` (the Tang rig). The
  board is `olimex_rp2350_pico2_bb48r` (local header in `boards/`), platform `rp2350-arm-s`.

  | Option | Default | Effect |
  |---|---|---|
  | `NDM_ENABLE_FAT` | ON | FatFs on the microSD |
  | `NDM_ENABLE_DOS` | ON | `dos` console mode |
  | `NDM_ENABLE_DEBUG` | ON | bus debug logger |
  | `NDM_ENABLE_BUSSIM` | ON | virtual bus harness: devices driven from the console, no pins |
  | `NDM_ENABLE_NDFS` | ON | `ndfs` command (embedded `norskdata-ndfs`) |
  | `NDM_ENABLE_BUSGPIO` | OFF | real pins, polled gpio back end — unvalidated |
  | `NDM_BUS_PIO` | OFF | real pins through the PIO bus engine — simulated only |
  | `NDM_DMA_VIA_MASTER` | OFF | device DMA through the bus master against a virtual bus controller |
  | `NDM_DMA_VIA_PINS` | OFF | device DMA over the real pins — unvalidated |

  A default build drives **no bus pin**: bus contention is rated critical, so the real-pin stages
  are opt-in.

- **Host tests, firmware layer** (`test/host/`, host gcc):
  ```sh
  cmake -S test/host -B build-host && cmake --build build-host
  ctest --test-dir build-host --output-on-failure
  ```
- **Host tests, device cores** (in NDDeviceCore):
  ```sh
  cmake -S lib/NDDeviceCore -B lib/NDDeviceCore/build -DNDDEVICECORE_BUILD_TESTS=ON
  cmake --build lib/NDDeviceCore/build
  ctest --test-dir lib/NDDeviceCore/build --output-on-failure
  ```
  A test passes only if it prints `TB_RESULT: PASS`.

- **FreeRTOS: use the Raspberry Pi fork — it is not a preference.** Upstream
  `FreeRTOS/FreeRTOS-Kernel` (V11.3.0) has **no RP2350 port**; the fork's
  `portable/ThirdParty/GCC/RP2350_ARM_NTZ` is it. The fork has **no tags** and has not been pushed
  since 2024-11-13 — it is **pinned by commit SHA** (`external/FreeRTOS-Kernel`), never by branch.

## Repository layout

| Path | What is there |
|---|---|
| `src/main.c` | the one firmware entry point |
| `src/bus/` | the core-1 bus-loop task, virtual / gpio / PIO transports, device registry, SPSC ring |
| `src/app/` | core-0 tasks: console, commands, `dos` shell, settings, timekeeping, chip info |
| `src/fs/`, `src/ndfs/`, `src/dbg/` | SD card and media, embedded NDFS, bus debug logger |
| `src/hal/rp2350-card/`, `src/hal/rig-tang/` | the two bus HALs; `nd_bus_pins.h` is the pin map |
| `boards/`, `include/` | board header, FreeRTOS config |
| `lib/NDDeviceCore`, `lib/norskdata-ndfs` | submodules: device cores, ND filesystem library |
| `lib/libxmsg`, `lib/LibSSH-ESP32` | submodules for the network side: HDLC framing, users and login; SSH for the ESP32-S3 |
| `src/link/`, `src/net/`, `esp32/loki-esp/` | the link to the ESP32-S3, the network protocols (tested on the PC), the ESP32-S3's program |
| `external/` | FreeRTOS kernel (submodule), FatFs (vendored) |
| `test/host/` | host tests for the firmware layer |
| `hardware/kicad/` | KiCad projects, one folder per board revision (`rev1/` is current) |
| `docs/` | the documents below; `docs/design/` keeps the Tang rig `.cst`/`.v`; `docs/hardware/` is the published board site; `docs/olimex/` the module's datasheets |

## The module — Olimex RP2350-PICO2-BB48R

RP2350B (Cortex-M33), all 48 GPIO exposed, 16 MB flash, 8 MB PSRAM, on-board microSD, USB-C,
BOOT/RESET buttons, 3.3 V @ 2 A DCDC, 69 × 18 mm, 0.6" row spacing. Product page:
<https://www.olimex.com/Products/RaspberryPi/PICO/RP2350-PICO2-BB48/open-source-hardware>,
open-source hardware: <https://github.com/OLIMEX/RP2350-PICO2-BB48>. Datasheets and the module's
schematic and BOM are in [`docs/olimex/`](docs/olimex/). The bench board is **A2 silicon**, so
erratum RP2350-E9 applies — see [Bus interface hardware](docs/BUS-INTERFACE-HW.md). The BB48R's
own BOM is not published (the Olimex BOM is the base BB48) — see [Hardware](docs/HARDWARE.md).

Raspberry Pi SDK and tools used:

- C SDK documentation: <https://www.raspberrypi.com/documentation/microcontrollers/c_sdk.html>
- pico-sdk: <https://github.com/raspberrypi/pico-sdk> — **2.3.0** (2026-07-03)
- picotool: <https://github.com/raspberrypi/picotool> — 2.3.0
- FreeRTOS-Kernel (Raspberry Pi fork): <https://github.com/raspberrypi/FreeRTOS-Kernel>

## The board (rev1)

**[Open the interactive BOM](https://retrocorelabs.github.io/LOKI/docs/hardware/loki-rev1-ibom.html)** — board
front and back with every part, track and net. **[Board files](docs/FILES.md)** — everything to
download in one place.

[![Interactive BOM of LOKI rev1](docs/hardware/loki-rev1-ibom.png)](https://retrocorelabs.github.io/LOKI/docs/hardware/loki-rev1-ibom.html)

Gerbers, placement file and BOM for JLCPCB:
[`hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/`](hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/).

JLCPCB's quote for five boards (green, Economic PCBA, 2026-12-26): PCB 8.00 + PCBA 128.19 =
**136.19 USD, 27.24 USD a board** assembled; roughly 50 USD for a finished card with its two modules,
before shipping and tax. Every fee and every part: [docs/COST.md](docs/COST.md).

### Testing a new board (`hwtest`)

Power a new board up step by step with the [power-up checklist](docs/BRINGUP-REV1.md) first. Then,
**on the bench only** (never in a running ND), test the logic from the USB console with the default
firmware:

```
advanced on        hwtest is an advanced command
hwtest bench       allow the tests that drive the board (once per boot)
hwtest all         BD loopback (all 24 bits, latches and drivers) + control lines: PASS/FAIL
hwtest help        the single tests: pins, watch, loop, ctl, bd, assert, int, daisy, esp
```

Put 1 kΩ to 5 V on J1 A20 (BAPR) for `hwtest loop`, and on A18, A19, A20 and C18 for `hwtest ctl`.
Failures are reported per bit or line with the J1 pin to look at.

## About the ND-100 bus

The ND-100 bus is asynchronous: a cycle must finish within **8 µs** (the bus controller's
timeout). The card's firmware runs FreeRTOS on both RP2350 cores; the bus loop is a task pinned to
core 1 at top priority, and PIO handles the short windows. Disc and terminal work is done on core 0,
so the bus never waits for it. Interrupts are answered with IDENT cycles
through a daisy chain; LOKI uses one PIO state machine and a mask of pending levels, with no CPLD.
Details: [Bus protocol](docs/BUS-PROTOCOL.md) and [Firmware architecture](docs/ARCHITECTURE.md).

## Documentation

| Document | What it covers |
|---|---|
| [Firmware architecture](docs/ARCHITECTURE.md) | design idea, cores and tasks, CMake source sets, crash reports |
| [Bus protocol](docs/BUS-PROTOCOL.md) | ND-100 bus phases, IOX, IDENT, DMA; links to the C-connector signal reference in NDInsight |
| [Bus scenarios](docs/BUS-SCENARIOS.md) | what the card does in every kind of bus cycle |
| [Bus interface hardware](docs/BUS-INTERFACE-HW.md) | glue logic, latches, drive review, DBUS bit order, IDENT and E9 decisions |
| [PIO bus engine](docs/PIO-BUS-ENGINE.md) | the PIO engine, the ownership arbiter, the gpio back end |
| [Hardware](docs/HARDWARE.md) | board rev1: files to order, chips and why, pin list, connectors, mechanics, BOM |
| [Cost](docs/COST.md) | what a batch of five rev1 boards costs at JLCPCB: the quote, every fee and every part |
| [Storage and media](docs/STORAGE-AND-MEDIA.md) | SD card, DMA and cache, media manager, NDFS, what ND's disc test asks of the SMD controller |
| [Configuration](docs/CONFIGURATION.md) | devices, thumbwheels, memory card, disc images; kept in flash and on the SD card |
| [Observability](docs/OBSERVABILITY.md) | debug stream, dashboard, log file, timekeeping, LEDs |
| [Console reference](docs/CONSOLE-REFERENCE.md) | every console command |
| [Testing](docs/TESTING.md) | host tests, bus harness, hardware tests, driving the board |
| [First-board bring-up](docs/BRINGUP-REV1.md) | power-up checklist for a new board and the `hwtest` bench tests |
| [Tang rig](docs/TANG-RIG.md) | the Tang Nano 20K bring-up rig |
| [Facts and sources](docs/FACTS-AND-SOURCES.md) | checked facts with their proof, where outside sources live |
| [KiCad projects](hardware/kicad/README.md) | how the KiCad folders are laid out |

Reference material (ND manuals, backplane photos, datasheets) lives in the NDInsight repository —
see [Facts and sources](docs/FACTS-AND-SOURCES.md).

### Related repositories

| Repo | Role |
|---|---|
| [NDDeviceCore](https://github.com/RetroCoreLabs/NDDeviceCore) | portable device cores (submodule at `lib/NDDeviceCore`) |
| [norskdata-ndfs](https://github.com/RetroCoreLabs/norskdata-ndfs) | ND filesystem library (submodule at `lib/norskdata-ndfs`) |
| [nd-120](https://github.com/RetroCoreLabs/nd-120) | ND-120 CPU in Verilog, the Verilator gates that prove the cores, and the Tang rig gateware |
| [ODIN](https://github.com/RetroCoreLabs/ODIN) | the CPU card: the ND-120 in an FPGA, for slot 1 |
| [Bifrost](https://github.com/RetroCoreLabs/Bifrost) | a four-slot ND-100 backplane |
| RetroWire | the wiring helper for the Tang rig's 33 wires |

## Documentation site

<https://retrocorelabs.github.io/LOKI/> is built from the Markdown files of this repository by
MkDocs with the Material theme, on every push to `main` (`.github/workflows/docs.yml`). The page
tree on the left is made from the folders: a new `.md` file under `docs/` is on the site without
further work. What is on the site and what is left out, and the addresses of the earlier site that
are forwarded, are in `docs-site/mkdocs.yml`.

Build it before pushing a change to a document, from the repository root, into a folder outside the
checkout. It must end without a warning:

```
python -m venv ../loki-site-venv
../loki-site-venv/bin/pip install -r docs-site/requirements.txt
../loki-site-venv/bin/mkdocs build --strict -f docs-site/mkdocs.yml -d ../loki-site-out
```

On Windows the two programs are in `..\loki-site-venv\Scripts\`.

## Contributing

Issues and pull requests are welcome. The device cores in `lib/NDDeviceCore` stay free of
pico-sdk, FreeRTOS and stdio, and a change to a bus pin, a polarity or a default is named in the pull request.

## Licence

MIT — see [LICENSE](LICENSE). Olimex hardware files under `docs/olimex/` are Olimex's,
redistributed under their own licence from the OSHW repo linked above.
