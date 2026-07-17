# NDModulE — ND Controller card Emulator

An **RP2350**-based card that plugs into the Norsk Data **ND-100 / ND-110 / ND-120**
backplane and emulates peripherals (papertape TAPE-400, floppy DMA, SMD disk).
KiCad hardware, design documentation, and FreeRTOS firmware.

## The idea

Device logic is written **once**, in portable C, and proven against the real ND-120 CPU
RTL in simulation *before* it ever touches hardware:

```
        NDDeviceCore  (lib/NDDeviceCore, its own repo)
        nd_tape400.c · nd_floppy_dma.c · nd_smd.c
        no pico-sdk, no FreeRTOS, no stdio
   ──────────────── nd_bus_if.h  (THE SEAM) ────────────────
   ┌──────────────┬────────────────────┬────────────────────┐
   ▼              ▼                    ▼
 nd-120 sim    rig HAL (Tang)      card HAL (this board)
 ND_BUS_SLAVE  direct pins,        PIO + 74LVC574 latches
 ND_DMA_MASTER 3.3V, no latches    + 5V level shifters
 real CPU+RAM  Tang Nano 20K       real ND-100 backplane
```

The C core sits **above** the bus plumbing — exactly where a real ND card's logic sits
above its bus driver chips and handshake PAL. A Z80 on a real 3106 doesn't wiggle BAPR
either. That's what lets the identical `.c` run in Verilator and on the card.

## Repos

| Repo | Role |
|---|---|
| **NDModulE** (this) | the card: firmware, HALs, KiCad PCB, docs |
| [NDDeviceCore](https://github.com/HackerCorpLabs/NDDeviceCore) | portable device cores + the seam (submodule at `lib/`) |
| [nd-120](https://github.com/RonnyA/nd-120) | ND-120 CPU in Verilog + the Verilator gates that prove the cores |

## The board — Olimex RP2350-PICO2-BB48R

**Product page:** <https://www.olimex.com/Products/RaspberryPi/PICO/RP2350-PICO2-BB48/open-source-hardware>
**Open-source hardware repo:** <https://github.com/OLIMEX/RP2350-PICO2-BB48>

RP2350B (Cortex-M33), all 48 GPIO exposed, 16 MB flash, 8 MB PSRAM, on-board microSD,
USB-C, BOOT/RESET buttons, 3.3 V @ 2 A DCDC, 69 × 18 mm, 0.6" row spacing.

### Raspberry Pi C/C++ SDK

- **C SDK documentation:** <https://www.raspberrypi.com/documentation/microcontrollers/c_sdk.html>
- **pico-sdk:** <https://github.com/raspberrypi/pico-sdk> — **2.3.0** (2026-07-03)
- **picotool:** <https://github.com/raspberrypi/picotool> — 2.3.0
- **FreeRTOS-Kernel (Raspberry Pi fork):** <https://github.com/raspberrypi/FreeRTOS-Kernel>
- **RP2350 datasheet / Pico 2 datasheet:** see [`docs/olimex/`](docs/olimex/)

> **Use the Raspberry Pi FreeRTOS fork — it is not a preference.** Upstream
> `FreeRTOS/FreeRTOS-Kernel` (V11.3.0) has **no RP2350 port**. The fork's
> `portable/ThirdParty/GCC/RP2350_ARM_NTZ` is it. The fork has **no tags** and has not
> been pushed since 2024-11-13 — **pin it by commit SHA**, never by branch.

## Firmware architecture

**FreeRTOS on core 0 only. The bus loop is bare-metal on core 1.** Both physical cores
are used; the kernel just doesn't own core 1.

`CONTROLLER-DESIGN.md` rates the **IDENT decision window at 100 ns**; the PIO trigger
read is ~7 ns. FreeRTOS scheduling latency is microseconds — three orders of magnitude
too slow. Even a max-priority task pinned with core affinity still takes the tick ISR on
its core, so IDENT would be lost intermittently to a timer interrupt.

| Core | Runs | Rules |
|---|---|---|
| 1 | PIO, bus protocol, the `nd_device` cores | bare metal. Never blocks, never takes a mutex, never calls a FreeRTOS API |
| 0 | FreeRTOS: console/menu, SD, USB CDC, config, LEDs, diagnostics | everything with slack |
| — | lock-free SPSC ring buffer between them | **not** a FreeRTOS queue — core 1 must not enter the kernel |

`configNUMBER_OF_CORES 1` is officially supported and shipped as
`pico-examples/freertos/hello_freertos_one_core`.

### Variants: CMake selects sources — `#ifdef` is for tweaks only

Two implementations of one header is **not** duplication — it's the opposite. The
interface is shared; the implementations differ because the *hardware* differs. Putting
both HALs in one file behind `#ifdef` means the unbuilt path never compiles, so it rots
silently.

```
lib ndmodule_core            built once, shared by every target
  src/hal/rig-tang/          }  same nd_bus_if.h
  src/hal/rp2350-card/       }  CMake picks one:  -DNDM_HAL=rig|card
  src/bus/                   core-1 bare-metal bus loop
  src/app/                   core-0 FreeRTOS tasks (console, SD, ...)

targets/t01_blink   t02_gpio_walk   t03_sniff   fw_main
  -> separate executables, each its own main.c, all link ndmodule_core
```

No `file(GLOB)`: it compiles every app into every target and needs a reconfig to notice
new files.

### Bring-up ladder

Bus contention is rated **Critical** in the design doc, so nothing drives the bus until
capture is proven:

| Target | Proves |
|---|---|
| `t01_blink` | LED + USB CDC + FreeRTOS boots. **Prints the RP2350 chip stepping** (see E9 below) |
| `t02_gpio_walk` | latch `/OE` `/LE` strobes, on a scope |
| `t03_sniff` | `IN PINS,12` capture from core 1, **all drivers disabled**, decoded over USB |
| `fw_main` | tape400 core: IOX + IDENT + interrupt |

## Documentation

| | |
|---|---|
| [`docs/design/CONTROLLER-DESIGN.md`](docs/design/) | architecture, pin map, PIO, timing, power (5,300 lines) |
| [`docs/design/ND-100-BUS-C-CONNECTOR.md`](docs/design/) | ND-BUS C connector: 60 signals, protocols, daisy chains |
| [`docs/design/SCHEMATIC-CAPTURE.md`](docs/design/) | every pin, every net, verified LCSC part numbers |
| [`docs/olimex/`](docs/olimex/) | BB48 user manual, pinout, schematic, BOM; RP2350 + Pico 2 datasheets |
| [`hardware/kicad/controller/`](hardware/) | the card's KiCad project |

> Design docs are being migrated here from `NDInsight/SINTRAN/Devices/BusSignals/`.
> Until that completes, check both.

## Open issues — do not silently resolve these

1. **IDENT 100 ns window.** `CONTROLLER-DESIGN.md`'s issues table says *add a CPLD
   (ATF1502)*; a later section says *make the card last in the daisy chain and skip it*.
   They contradict. **Resolve before schematic capture** — it changes the chip count.
2. **BD drive abstraction.** The doc drives a full 24-bit value in one `pio_sm_put`, but
   the hardware is 8-bit latched (3 chunks via `LE_OUT_0/1/2` + `/BD_OE_BUS`). Whether
   `BD_DRIVE_CMD` hides the chunking inside the PIO SM is **not stated**.
3. **RP2350-E9 — CONFIRMED PRESENT. Not a risk; a measured fact.**

   **The BB48R on this bench reports stepping A2** (`chip` on 17-JUL-2026: board id
   `8C15A713EC7AED4E`, `SYSINFO_CHIP_ID revision = 2`). The board was newly bought, so
   **"new" does not imply A3/A4 — Olimex is shipping A2 stock. Design for A2.**

   E9: an RP2350 GPIO as input with a pull-down can latch at **~2.0-2.2 V** instead of 0.
   There is **no software mitigation** — pico-sdk maintainer, closing issue #1914:
   *"We won't be providing a software workaround… The user can use an external
   resistor."* Fixed only in A3/A4 silicon. Documented mitigation: external pull-down
   **≤ 8.2 kΩ**. `CONTROLLER-DESIGN.md` specifies **10 kΩ** (line 5117, "0603 4x10K
   array") on exactly the safety-critical defaults:

   | Pin | Intended safe state | On A2 with 10 kΩ |
   |---|---|---|
   | `/OE_DAISY_GRANT` `/OE_DAISY_IDENT` (GPIO46-47) | LOW = pass-through enabled | may latch HIGH → **daisy chain blocked**; downstream cards never see GRANT/IDENT |
   | `BUS_DRIVE_OK` | LOW = drivers off | may latch HIGH → **bus drivers enabled before firmware boots** |

   During reset these pins are high-Z inputs — precisely when the pull-down is
   load-bearing. So `CONTROLLER-DESIGN.md`'s claim that *"even a hardware fault that
   crashes the MCU still leaves the card in a safe state"* is **FALSE on A2 with 10 kΩ**,
   and the second row is the bus-contention scenario the same doc rates *Critical*.

   **ACTION (before schematic capture): change every pull-DOWN to 4.7 kΩ.** Pull-ups are
   unaffected — E9 is pull-down only. Do this regardless of stepping: the BOM must not
   depend on which silicon happened to be in stock.

   (`PICO_RP2350_A2_SUPPORTED` is *not* an E9 mitigation — that's erratum E3, the
   activity LED. A common and expensive misreading.)
4. **The BB48R BOM is not in the Olimex repo.** `PICO2-BB48_Rev_A_BOM.csv` is the
   **base BB48**: `U1 W25Q16` (2 MB) assembled, while `U4 W25Q128` (16 MB flash),
   `U5 APS6404L` (8 MB PSRAM) and `R19-R23` (10 k SD pull-ups) are all `NA` — not
   assembled. One schematic covers both variants. So `CONTROLLER-DESIGN.md`'s claim that
   the BB48R has *"pull-ups already populated (R19-R23)"* is **unverified** — the only
   BOM we have says otherwise. Check the actual board before relying on it for SD.

## Licence

MIT — see [LICENSE](LICENSE). Olimex hardware files under `docs/olimex/` are Olimex's,
redistributed under their own licence from the OSHW repo linked above.
