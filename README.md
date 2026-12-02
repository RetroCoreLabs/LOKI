<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="assets/LOKI-logo.png">
    <source media="(prefers-color-scheme: light)" srcset="assets/LOKI-logo-dark.png">
    <img alt="LOKI — ND-100 Controller Emulator" src="assets/LOKI-logo-dark.png" width="640">
  </picture>
</p>

# LOKI — ND Controller card Emulator

*(formerly NDModulE)*

An **RP2350**-based card that plugs into the Norsk Data **ND-100 / ND-110 / ND-120**
backplane and emulates peripherals (papertape TAPE-400, floppy DMA, SMD disk).
KiCad hardware, design documentation, and FreeRTOS firmware.

## The board (rev1)

**[Open the interactive BOM](https://retrocorelabs.github.io/LOKI/loki-rev1-ibom.html)** — the board
front and back with every part, track and net; click a row in the parts list to light up its parts.

[![Interactive BOM of LOKI rev1](docs/hardware/loki-rev1-ibom.png)](https://retrocorelabs.github.io/LOKI/loki-rev1-ibom.html)

- Board documents on github.io: <https://retrocorelabs.github.io/LOKI/>
- Gerbers, placement file and bill of materials for JLCPCB:
  [`hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/`](hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/)
- What was checked and what to confirm before ordering: [`docs/hardware/README.md`](docs/hardware/README.md)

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
| **LOKI** (this) | the card: firmware, HALs, KiCad PCB, docs |
| [NDDeviceCore](https://github.com/RetroCoreLabs/NDDeviceCore) | portable device cores + the seam (submodule at `lib/`) |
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

**FreeRTOS SMP on both cores (`configNUMBER_OF_CORES 2`). The bus loop is a FreeRTOS task
pinned to core 1** — top priority and never-blocking, so it *owns* core 1 in practice, but
it's a real managed task (heap stack, stack-overflow checking), not bare metal.

The hard constraint is the **8 µs total bus cycle** (the BCU's timeout); the tighter **50 ns
BAPR hold** and **~100 ns IDENT drive** are PIO/hardware's job, not the core's. Because the
bus task is top-priority and pinned, nothing else is scheduled on core 1, so it is never
descheduled and meets 8 µs with margin.

> **Pivoted 2026-07-19 — the bus loop used to be bare-metal on core 1 (`configNUMBER_OF_CORES
> 1`).** That was an attempt to dodge kernel latency on the 8 µs deadline, but it bought no
> timing benefit it could cash (PIO owns the truly tight windows) and cost the whole cross-core
> tax — and it's what carried the corruption/wedge bug (a layout-sensitive stray write). Moving
> to a pinned SMP task deleted that tax and closed the bug. The "core 1 is bare-metal" text in
> older docs/commits is history. **Do not cite "the 100 ns IDENT window" as a hard deadline
> either** — it's a *soft target* (open issue #1); earlier README revisions were wrong by 80×.

| Core | Runs | Rules |
|---|---|---|
| 1 | PIO, bus protocol, the `nd_device` cores | FreeRTOS task, pinned + top-priority + never-blocking → owns core 1. Avoids the kernel on the hot path (latency), not because it "can't" |
| 0 | FreeRTOS: console/menu, SD, USB CDC, config, LEDs, diagnostics | everything with slack |
| — | lock-free SPSC ring buffer between them | **not** a FreeRTOS queue — a kernel lock on the 8 µs hot path costs latency |

Both 1- and 2-core builds are supported by the RP2350 SMP port; this project ships the
2-core (`configNUMBER_OF_CORES 2`) configuration.

### Variants: CMake selects sources — `#ifdef` is for tweaks only

Two implementations of one header is **not** duplication — it's the opposite. The
interface is shared; the implementations differ because the *hardware* differs. Putting
both HALs in one file behind `#ifdef` means the unbuilt path never compiles, so it rots
silently.

```
lib ndmodule_core            built once, linked by the firmware
  src/hal/rig-tang/          }  same nd_bus_if.h
  src/hal/rp2350-card/       }  CMake picks one:  -DNDM_HAL=rig|card
  src/bus/                   core-1-pinned bus-loop task (FreeRTOS)
  src/app/                   core-0 FreeRTOS tasks (console, SD, ...)

src/main.c   ->   ONE firmware:  ndmodule  ->  ndmodule.uf2
```

**One firmware, not a ladder of programs.** The same base is built with compile-time
features on/off (`NDM_ENABLE_FAT/DOS/DEBUG/…`) — no `file(GLOB)` (it needs a reconfig to
notice new files).

### Bring-up stages (compile-time, not separate executables)

Bus contention is rated **Critical** in the design doc, so nothing drives the bus until
capture is proven. The former bring-up rungs are now **compile-time stages** of the single
`ndmodule` firmware, and the bus stage defaults **off** — the same safety, as a flag:

| Stage (flag) | Proves |
|---|---|
| default (bus off) | LED + USB CDC + FreeRTOS boots. **Prints the RP2350 chip stepping** (see E9 below); console/`dos`/`date`/`debug`/`led`. The on-board LED runs a keepalive-vs-disk-I/O-activity machine (`led auto\|keepalive\|io\|on\|off`); `debug`'s `iolog` traces disk block ops to `/log.txt` or the console — see [`docs/firmware/`](docs/firmware/) |
| gpio-walk | latch `/OE` `/LE` strobes, on a scope |
| sniff | `IN PINS,12` capture from core 1, **all drivers disabled**, decoded over USB (the `debug` logger is the read-out) |
| full bus | device cores: IOX + IDENT + interrupt on the real bus |

## Documentation

**Firmware** (the software under `src/`): [**`docs/firmware/`**](docs/firmware/) — a
chaptered set with its own index (architecture, bus harness, storage/DMA/cache, media
manager, observability, console reference, testing).

**Hardware** and bus protocol:

| | |
|---|---|
| [`docs/design/CONTROLLER-DESIGN.md`](docs/design/) | architecture, pin map, PIO, timing, power (5,300 lines) |
| [`docs/design/ND-100-BUS-C-CONNECTOR.md`](docs/design/) | ND-BUS C connector: 60 signals, protocols, daisy chains |
| [`docs/design/SCHEMATIC-CAPTURE.md`](docs/design/) | every pin, every net, verified LCSC part numbers |
| [`docs/design/BUS-SCENARIOS.md`](docs/design/) | per-scenario bus-interface behaviour (mermaid sequence + flowchart) |
| [`docs/olimex/`](docs/olimex/) | BB48 user manual, pinout, schematic, BOM; RP2350 + Pico 2 datasheets |
| [`docs/design/TANG-LATCH-EMULATION.md`](docs/design/) | Tang Nano 20K bring-up rig: emulated latch layer + simPico plan, and the physical seam |
| [`docs/design/nd120_tang20k_rig.cst` / `.v` / `-BUILD.md`](docs/design/) | Tang rig pin-lock (Gowin), top skeleton (emulated 574/245 latches; ND-120 CPU stubbed), and build notes. 32 wires: `LE_INT` on Pico GPIO3, BERROR on Tang ball 85. The Tang drives every bus input wire **inverted** (1 = line asserted, idle 0), as the card's 74LVC14A does. Wire list: nd-120 `Verilog/fpga/tang-nano-20k/rig/wiredef.json` |
| [`src/hal/rp2350-card/nd_bus_pins.h`](src/hal/rp2350-card/nd_bus_pins.h) | the pin map, with the polarity of every pin at the top: inputs 1 = asserted, bus control outputs 0 = asserted, BD not inverted |
| [`docs/design/PIO-BUS-ENGINE.md`](docs/design/PIO-BUS-ENGINE.md) | the PIO bus engine: IOX, IDENT, DMA and both daisy chains timed in PIO. Simulated on the host, **not run on hardware** |
| [`docs/firmware/07-testing.md`](docs/firmware/07-testing.md) | the tests: host suite, how the PIO bus engine test works and what it does not prove (§7.7), and the first tests on hardware with the figures to compare (§7.8) |
| [`hardware/kicad/`](hardware/kicad/README.md) | the card's KiCad projects, one folder per board revision (`rev1/` is current) |
| [`docs/hardware/`](docs/hardware/README.md) | LOKI rev1 board documents: interactive HTML BOM ([live](https://retrocorelabs.github.io/LOKI/)), and the gerbers, placement file and bill of materials for JLCPCB |

> All LOKI design docs and the KiCad project live in this repo. Reference material (ND manuals,
> backplane photos, datasheets) stays in `NDInsight/SINTRAN/Devices/BusSignals/` — see
> [`docs/EXTERNAL-SOURCES.md`](docs/EXTERNAL-SOURCES.md).

## Open issues — do not silently resolve these

1. **IDENT — RESOLVED 17-JUL-2026. No CPLD. And there is no 100 ns deadline.**

   `CONTROLLER-DESIGN.md`'s "Critical Issues" table still says *"IDENT 100 ns timing |
   CRITICAL | Add CPLD comparator"*. **That text is stale and it is a trap** — it was
   superseded twice and never deleted. `git log -S` on the doc proves the order (all
   2026-04-10): `beddab3` added the CPLD position → `2b5ed6d` added the no-CPLD
   solutions → `47f30d6` **"Reframe IDENT as a normal 8us bus cycle, not a 100ns hard
   deadline"**. The current truth is §"IDENT Cycle Reality Check: It's Just a Bus Cycle"
   (line 3235): *"the 100 ns 'be ready' window is a design target, not a hard deadline…
   bounded by the 8 us total cycle limit, and the bus is fully asynchronous."* The
   Decision Matrix (line 3649) concludes: *"Avoid CPLD unless future flexibility is
   required."*

   **Locked-in design — one PIO SM + a pending-levels mask** (supersedes the doc's
   Solutions A/B/C/D):

   ```
   firmware updates a 4-bit mask only when pending-interrupt state changes (rare)
   PIO SM:  mask == 0        -> pass-through enabled, never blocks, zero latency
            /BAPR + match    -> block chain, IRQ firmware, decide within 8 µs
            /BAPR + no match -> forward (few ns)
   ```

   A card with no interrupt pending cannot be the IDENT target, so the common case needs
   no analysis at all. That reframes the question from "which level is it" (the doc's
   Solution C burned 4 PIO SMs, one per level) to "do I have anything pending" — a 4-bit
   mask and **one** SM. No CPLD, no comparator, no last-slot constraint.

   It is also *more correct*, not merely faster: the apparent race between the mask
   update and BAPR is the bus's own specified behaviour. Per
   `nd-120/Verilog/ND-BUS-DEVICES/README.md`, *"interrupt status for IDENT freezes at
   BAPR… A request/interrupt raised after the freeze edge waits for the next round."*
   The mask **is** the frozen status. `ND_TAPE_400.v` samples pending identically, so
   `make test-tape-core` will enforce the match.

   Residual risk: firmware dying with a stale non-zero mask leaves the chain blocked →
   pull-down default + watchdog. Note that pull-down is an **E9** pull-down — 4.7 kΩ,
   see issue #3.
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
