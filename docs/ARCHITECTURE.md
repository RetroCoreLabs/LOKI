# Firmware architecture

## 1.1 The central design idea (do not violate)

Device logic is written **once**, in dependency-free portable C99, in the
`lib/NDDeviceCore` submodule (its own repo). The **exact same `.c` files** compile
into three places:

1. The **ND-120 Verilator simulation** (repo `nd-120`), where they are proven
   against the real CPU RTL via equivalence gates (`make test-tape-core`, etc.)
   *before* touching hardware.
2. This **RP2350 firmware**, linked as the `nddevicecore` static library.
3. The **host unit tests** (`lib/NDDeviceCore/test/` and `test/host/`), run on the
   build machine under CTest.

The seam is the header `lib/NDDeviceCore/include/nd_bus_hal.h` + the `nd_device`
vtable in `nd_device.h` — five entry points: `reset` / `tick` / `read` / `write` /
`ident`, plus the outward `nd_bus_hal { dma_start, dma_poll, dma_busy, ticks,
trace }` the core calls to reach memory/DMA.

> **Absolute rule:** nothing under `lib/NDDeviceCore/` may include pico-sdk,
> FreeRTOS, Verilator, or stdio. Pull any of those in and the equivalence gate
> dies and the firmware loses its only proof of correctness. That library builds
> with `-Wall -Wextra -Wpedantic -Werror` — a warning there is a defect.

The C core sits **above** the plumbing — exactly where a real ND card's logic sits
above its bus driver chips and handshake PAL. The seam is **non-blocking** by
force: C cannot block inside a Verilator `eval()`, so DMA is expressed as
`dma_start` / `dma_poll` / `dma_busy` (a state machine), not a blocking call —
which is what real DMA controllers are anyway.

## 1.2 The FreeRTOS-SMP runtime

**FreeRTOS SMP on BOTH cores (`configNUMBER_OF_CORES 2`). The bus loop is a
FreeRTOS task pinned to core 1** — top priority and never-blocking, so it *owns*
core 1 in practice, but it is a real managed task (heap stack, stack-overflow
checking), not bare metal.

| Core | Runs | Rules |
|---|---|---|
| 1 | PIO, bus protocol, the register side of the `nd_device` cores, every DMA word | A FreeRTOS task, PINNED to core 1 at top priority and never-blocking, so it OWNS core 1. Avoids the kernel on the hot path (latency) — a *choice* for the 8 µs deadline, not a hard limit. |
| 1, interrupts | the PIO bus engine's C state machine (`nd_bus_pio_event`): every answer to the ND-100 | Priority 0, above FreeRTOS: calls nothing of it. Does every register access, IDENT, DMA word and master clear itself, whatever core 0 is doing; waits only for `nd_dev_lock` (below) |
| 0, task `discs` | the work of the controllers: commands, sectors, characters, HDLC frames (`nd_devices_tick_step()`) | Since 2026-12-29. Woken by a register write, an ended DMA request or an SD answer, and every 1 ms. At most 600 µs of each ms, so the SD card and the console get their turn |
| 0 | FreeRTOS: console/menu, SD, USB CDC, config, media images, LEDs, diagnostics | Everything with slack. |
| — | lock-free SPSC ring (`src/bus/nd_spsc.h`) between them | **Not** a FreeRTOS queue and **not** a pico `queue_t` — a kernel/spinlock on the 8 µs hot path costs latency. |

**Core 1 and the PIO own the ND bus, core 0 does the work of the controllers** (Ronny, 2026-12-29).
They share the controllers' data in SRAM; there are no messages between them for a register access. The
address picks the controller from a table with one look (`g_dev_at` in `nd_devices.c`), and its register
function runs at once on core 1.

What both cores change is guarded by one lock (`src/bus/nd_dev_lock.c`): core 1 holds it for one register
access or DMA word, core 0 for a few stores, never for a piece of work. Core 0 stands back while core 1
wants it. On the rev1 board, with disc commands running and no real bus, core 1 waited at most 1.8 µs for
it, and the longest register access was 4.1 µs. `buspass` on the console shows both.

A status read does not wake the disc task unless that controller has something to do. An ND-100 that waits
for a sector polls the status all the time, and the task would hold up the SD card work it waits for.

Delays of the controllers (seek, end of a transfer, HDLC receive) are counted in time, not in rounds of
the disc task: that task sleeps when there is nothing to do.

### The timing budget

| Window | Budget | Hard? | Whose job |
|---|---|---|---|
| BAPR address latch | **~50 ns** | HARD | **PIO / hardware latch** |
| IDENT response (place code on BD) | **~100 ns** | SOFT target | **PIO** (pending-levels mask SM) |
| Total bus cycle (BAPR → BDRY release) | **8000 ns (8 µs)** | HARD (BCU timeout) | the core, easily |

The 50/100 ns windows are unreachable by ANY CPU loop — one C iteration + branch +
pin-drive is already tens of ns — so they were ALWAYS PIO/hardware's job. The core
only ever works at the ~8 µs cycle scale, which fits a FreeRTOS task with margin.
Because the bus task is top-priority and pinned, nothing else is scheduled on core
1, so it is never descheduled and meets 8 µs with margin.

> **Do NOT cite "the 100 ns IDENT window" as a hard deadline** — it is a *soft
> target*; earlier docs were wrong by ~80×. The only hard core-level limit is the
> 8 µs cycle.

### The pivot (history, kept on purpose)

> **PIVOTED 2026-07-19: the bus loop used to be bare-metal on core 1
> (`configNUMBER_OF_CORES 1`, `multicore_launch_core1_with_stack`).** That was an
> attempt to dodge kernel latency on the 8 µs deadline, but it bought no timing
> benefit it could cash (PIO owns the truly tight windows) and cost the whole
> cross-core tax — SPSC bridges, a `queue_t` core-1 deadlock, and an unexplained
> memory-corruption hang. Moving to a pinned SMP task deleted that tax and closed
> the hang. The "core 1 is bare-metal / never calls FreeRTOS" text in older
> commits is history; the pinned task simply *avoids* the kernel on the hot path as
> a latency choice.

The bare-metal experiment is what proved the tax was real, and two lessons carried
over verbatim to the SMP design:

- **`queue_t` does NOT work as a core0→core1 transport here.** The first build used
  a pico `queue_t` for the inject ring; core 1 received ZERO cycles (`sampled`
  stuck at 0). A `queue_t` (hardware spinlock + `save_and_disable_interrupts()` per
  op) deadlocked core 1 against core 0's spinlocks. Switching to a lock-free SPSC
  ring (`src/bus/nd_spsc.h`, `__dmb()` barriers — a plain volatile ring is not
  enough cross-core on the M33) fixed delivery instantly.
- **The core-1 hang was NOT stack-depth overflow.** With a 4 KB stack core 1
  locked up faulting on a trivial vtable call (`floppy_tick` = `return
  interrupt_bits`) — the signature of a corrupted `.bss`/vtable, i.e. memory
  corruption, not a hang. A stack canary showed only ~208 bytes ever used, so
  enlarging the stack merely *relocated* the stack away from a layout-sensitive
  out-of-bounds writer. A FreeRTOS-managed task stack with
  `configCHECK_FOR_STACK_OVERFLOW=2` sidesteps this class entirely. (The corruptor
  is believed dead on SMP — see chapter 3, GAP B.)

### The core-1 SRAM rule (for a future gpio backend)

The hot core-1 loop is timing-critical against real ND-bus handshakes, so it must
not stall on flash-XIP cache misses (a QSPI fetch is hundreds of ns) and must
**never** execute from PSRAM (data-only, slower still).

- **Code:** wrap every hot per-cycle function in `__time_critical_func(name)` /
  `__not_in_flash_func(name)` — the linker copies it into SRAM at boot. That means
  the gpio backend's `sample()`/`drive()`, the pin decode, the DMA/engine ticks,
  the dispatch fast-path.
- **Hot data:** per-cycle state in the RP2350's per-core single-cycle scratch banks
  via `__scratch_x`/`__scratch_y`; all other loop data in SRAM, **never PSRAM**.
- **Already correct:** `g_mem` (virtual ND memory) and pin state are SRAM; PSRAM
  holds only ndfs metadata, the log ring, and the block cache — none of which the
  bus loop touches on the hot path.

The console is **USB CDC only** (UART stdio is off — GPIO0/1 carry companion-chip
INT lines).

## 1.3 Build & flash

Build system is CMake + Ninja via the Raspberry Pi Pico VS Code extension.
`PICO_PLATFORM` is `rp2350-arm-s`, pico-sdk **2.3.0** (needs `hardware_psram`; do
not downgrade). Toolchain, ninja and picotool live under `~/.pico-sdk/`. This is a
**cross build** — the output is `build/ndmodule.uf2`, not a host binary.

Firmware build (the `build/` dir is already configured):
```powershell
& "$env:USERPROFILE/.pico-sdk/ninja/v1.13.2/ninja.exe" -C build
```
Reconfigure (after changing an `NDM_*` option or adding a source file):
```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Debug
```
Flash: the VS Code "Run Project" task (picotool `load -fx`) or "Flash" task
(openocd); or directly `picotool load -fx build/ndmodule.uf2` (force-reboots into
BOOTSEL, loads, executes). **Never kill a running build/app or reset the board
without explicit permission** — ask for BOOTSEL / relaunch instead.

## 1.4 Compile-time configuration (CMake options, not `#ifdef` ladders)

One firmware (`ndmodule`), one base (`src/main.c`); features toggle via CMake,
which selects whole **source sets** — `#ifdef` is reserved for small tweaks only.

| Option | Default | Effect |
|---|---|---|
| `NDM_HAL` | `card` | Bus HAL: `card` (PCB, PIO+latches+5V) or `rig` (Tang Nano 20K, direct 3.3V pins) |
| `NDM_ENABLE_FAT` | ON | FatFs on microSD (SPI1) |
| `NDM_ENABLE_DOS` | ON | `dos` shell (requires FAT) |
| `NDM_ENABLE_DEBUG` | ON | bus debug logger + core1→core0 event queue |
| `NDM_ENABLE_BUSSIM` | ON | virtual bus harness: inject cycles → real cores, **no pins** |
| `NDM_ENABLE_BUSGPIO` | OFF | Phase E real-pins backend, polled — **UNVALIDATED**, drives physical ND-bus pins (requires BUSSIM). For the slow Tang rig |
| `NDM_BUS_PIO` | OFF | real-pins backend through the PIO bus engine — **simulated only, UNVALIDATED on hardware** (requires BUSSIM; an alternative to BUSGPIO). See `docs/PIO-BUS-ENGINE.md` |
| `NDM_ENABLE_NDFS` | ON | embed `norskdata-ndfs`: `ndfs <file>` (requires FAT) |
| `NDM_DMA_VIA_MASTER` | OFF | device DMA via `nd_bus_master` against a virtual bus controller (requires FAT + BUSSIM) |
| `NDM_DMA_VIA_PINS` | OFF | device DMA over the real bus pins (requires FAT + BUSGPIO or BUS_PIO) — **UNVALIDATED** |
| `NDM_DBG_RING_LEN` | 512 | debug event ring depth (power of two) |

The physical bus stage defaults **off** — a default build drives no bus pin (bus
contention is rated *Critical*). Bring-up "stages" are compile-time flags, not
separate executables (see chapter 2).

**Why CMake picks source sets instead of `#ifdef`** (moved from the README): two
implementations of one header is **not** duplication — the interface is shared, the
implementations differ because the *hardware* differs. With both HALs in one file behind
`#ifdef`, the unbuilt path never compiles, so it rots silently. Source lists are explicit,
never `file(GLOB)`: GLOB needs a reconfigure to notice new files (`CMakeLists.txt` says the
same).

```
lib ndmodule_core            built once, linked by the firmware
  src/hal/rig-tang/          }  same bus HAL header
  src/hal/rp2350-card/       }  CMake picks one:  -DNDM_HAL=rig|card
  src/bus/                   core-1-pinned bus-loop task (FreeRTOS)
  src/app/                   core-0 FreeRTOS tasks (console, SD, ...)

src/main.c   ->   ONE firmware:  ndmodule  ->  ndmodule.uf2
```

**The bring-up stages** (moved from the README). Bus contention is rated *Critical*, so
nothing drives the bus until capture is proven. The old bring-up programs became stages of
the one `ndmodule` firmware (Ronny's decision, 2026-07-18). The stage names below are the
original plan; there is no CMake option called `gpio-walk` or `sniff` — today the stages map
onto `NDM_ENABLE_BUSSIM` (no pins), `NDM_ENABLE_BUSGPIO` and `NDM_BUS_PIO` (real pins):

| Stage | Proves |
|---|---|
| default (bus off) | LED + USB CDC + FreeRTOS boots; prints the RP2350 chip stepping (E9); console, `dos`, `date`, `debug`, `led` |
| gpio-walk | latch `/OE` `/LE` strobes, on a scope |
| sniff | `IN PINS,12` capture from core 1, **all drivers disabled**, decoded over USB (the `debug` logger is the read-out) |
| full bus | device cores: IOX + IDENT + interrupt on the real bus |

Both 1- and 2-core builds are supported by the RP2350 SMP port of FreeRTOS; this project
ships the 2-core (`configNUMBER_OF_CORES 2`) configuration.

## 1.5 Source layout

```
lib/NDDeviceCore/      the portable device cores (submodule). src/nd_*.c cores, host tests in test/.
src/
  main.c               ONE firmware entry: crash post-mortem, task creation, scheduler start.
  bus/                 the core-1-pinned bus-loop task, the virtual/gpio transports, the device
                       registry, the shared DMA engine + storage queue, the SPSC ring, the
                       core1↔core0 bridge, the watchpoint, the interrupt-level map.
  app/                 core-0 FreeRTOS tasks: console, command table, DOS shell, floppy sub-shell,
                       settings, timekeeping, chip/build info, the on-board LED machine.
  fs/                  FatFs (vendored in external/FatFs) over microSD SPI; ndm_media image
                       manager; the PSRAM block cache; SD-over-SPI protocol.
  ndfs/                embedded norskdata-ndfs (submodule) for inspecting ND filesystem images;
                       runs on a dedicated PSRAM heap.
  dbg/                 bus debug logger (debug command + /log.txt sink) + event body formatter.
  hal/rp2350-card/ and hal/rig-tang/    two implementations of one bus HAL; CMake picks one —
                       there is no #ifdef choosing between them.
boards/olimex_rp2350_pico2_bb48r.h      local board header (pico-sdk ships none; PICO_BOARD=pico2
                       would be wrong). Sets PICO_PSRAM_* (8 MB), the SD pins, GPIO25 User_Led.
```

**Two implementations of one header is not duplication — it is the opposite.** The
interface is shared; the implementations differ because the *hardware* differs.
Behind `#ifdef` the unbuilt path never compiles, so it rots silently; as separate
files, CMake `-DNDM_HAL=rig|card` picks one and both keep compiling.

## 1.6 Submodules

`git submodule update --init --recursive` — `lib/NDDeviceCore` and
`lib/norskdata-ndfs` are required; the FreeRTOS kernel is the **Raspberry Pi fork**
pinned by commit SHA (upstream has no RP2350 port; the fork has no tags). FatFs is
a vendored source drop in `external/FatFs`, not a submodule.

## 1.7 Crash post-mortem

A fatal fault (stack overflow, hard fault, malloc-fail) records a reason code in a
watchdog **SCRATCH** register — which survives a watchdog reboot — then reboots
instead of halting with interrupts off (a halt kills USB and bricks the board until
a physical power cycle). On the next boot `main()` reads the code and the console
self-reports it. Reason magic `0x4E44xxxx` ('ND'): `|1` STACK OVERFLOW, `|2` HARD
FAULT (also captures faulting PC / CFSR / BFAR), `|3` MALLOC FAILED. `info` prints
both the LIVE scratch (this boot) and the previous-boot `LASTBOOT` line; a frozen
core 1 is a **HANG**, not a fault (no scratch code) — the core-1 heartbeat in
`info` is the tripwire for that.

## 1.8 What the original design study still says

The firmware notes of the original controller design (`docs/design/CONTROLLER-DESIGN.md`, deleted
in commit `e11eda8`; read it with `git show e11eda8^:docs/design/CONTROLLER-DESIGN.md`) were
written before the board and the PIO engine existed. Most of it is now covered by newer documents:

| Topic in the old notes | Now in |
|---|---|
| Chips, drivers, pull resistors | [HARDWARE.md](HARDWARE.md) (chips §1–11, GPIO map), [BUS-INTERFACE-HW.md](BUS-INTERFACE-HW.md) |
| PIO state machines, tag bits, DMA drain, timing of IOX and DMA cycles | [PIO-BUS-ENGINE.md](PIO-BUS-ENGINE.md) |
| IOX, IDENT and DMA cycle handlers, bus phases, several devices at once | [BUS-SCENARIOS.md](BUS-SCENARIOS.md), [BUS-PROTOCOL.md](BUS-PROTOCOL.md) |
| IDENT timing and the CPLD question | [BUS-INTERFACE-HW.md](BUS-INTERFACE-HW.md), "IDENT: no CPLD" |
| LED design with a 74HC595 | not built; rev1 has no 74HC595 |
| Memory emulation | `NDM_ENABLE_MEMCARD`: LOKI's own controllers reach it directly; the ND-100's memory cycles are answered by the PIO engine ([PIO-BUS-ENGINE.md](PIO-BUS-ENGINE.md)), simulated only |

What follows is the part that still holds and that code comments point to.

### Read Sequence

How a 24-bit BD word reaches the RP2350 (U1–U3 are the input latches, chips §3):

1. When BAPR falls, U10 inverts it and U19 passes it on as `LATCH_CLK`; the rising edge makes all
   three input latches capture BD0–23 at once. No firmware is involved, and the bus may change
   afterwards.
2. For the data word, firmware pulses the CAPTURE bit of U16 (`CAP_STROBE`), which clocks the same
   latches again through U19 (chips §11).
3. The word is read as three bytes over DBUS (GPIO12–19): drive `OE_IN_0_n` low, read DBUS, drive
   it high; then the same with `OE_IN_1_n` and `OE_IN_2_n`. Only one input latch drives DBUS at a
   time, so they never fight. Value = byte2 << 16 | byte1 << 8 | byte0.

### Write Sequence

1. With DBUS as output, put byte0 on it and pulse `LE_OUT_0` (rising edge loads U7); then byte1 with
   `LE_OUT_1` (U8) and byte2 with `LE_OUT_2` (U9). The three bytes now wait at U4/U5's inputs.
2. Drive `BD_OE_BUS_n` low: U4/U5 drive BD0–23.
3. When the handshake is done, drive `BD_OE_BUS_n` high again: the drivers let go of the bus.

The bit-banged backend (`src/bus/nd_bus_gpio.c`) does exactly these steps; the PIO engine
(`src/bus/nd_bus_engine.pio`) writes the three bytes with `LE_OUT_0..2` as side-set strobes (see [PIO-BUS-ENGINE.md](PIO-BUS-ENGINE.md)).

### Bus Drive Enable Control

`BD_OE_BUS_n` (GPIO32, R3 4.7 kΩ pull-up) is the card's only switch for driving BD0–23:

| Situation | `BD_OE_BUS_n` |
|---|---|
| Power-up, before and while the firmware starts | high (pull-up): drivers off |
| CPU IOX read, not addressed to us | high |
| CPU IOX read, addressed to us | low in the data phase only |
| CPU IOX write | high: the CPU drives, we listen |
| Our DMA, address phase | low |
| Our DMA, writing to memory | low |
| Our DMA, reading from memory | high: memory drives |
| Fault or power-down | high (pull-up) |

### Critical Issues Summary

The old design's risk table, with its IDENT row corrected:

| Issue | Severity | Answer |
|---|---|---|
| ~~IDENT 100 ns timing~~ | ~~Critical~~ | **Superseded: a soft target, no CPLD** — see [BUS-INTERFACE-HW.md](BUS-INTERFACE-HW.md), "IDENT: no CPLD" |
| Bus contention damage | **Critical** | every driver is off by default (pull resistors), one drive path; a default build drives no bus pin (§1.4) |
| Bus phase races | High | one owner of the bus at a time (the arbiter in `src/bus/nd_bus_arbiter.h`) |
| Several devices on one card | High | one bus-loop task, one drive path |
| Memory emulation | Medium | answered by the PIO engine, simulated; about 6 of the 8 µs in the worst case; not run on a bus |
| DMA throughput at SMD rate | Medium | to be measured on hardware |
