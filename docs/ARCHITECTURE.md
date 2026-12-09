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
| 1 | PIO, bus protocol, the `nd_device` cores | A FreeRTOS task, PINNED to core 1 at top priority and never-blocking, so it OWNS core 1. Avoids the kernel on the hot path (latency) — a *choice* for the 8 µs deadline, not a hard limit. |
| 0 | FreeRTOS: console/menu, SD, USB CDC, config, media images, LEDs, diagnostics | Everything with slack. |
| — | lock-free SPSC ring (`src/bus/nd_spsc.h`) between them | **Not** a FreeRTOS queue and **not** a pico `queue_t` — a kernel/spinlock on the 8 µs hot path costs latency. |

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

## Original controller design: firmware notes

*Carried over from the original controller design document (`docs/design/CONTROLLER-DESIGN.md`) as it stood; not re-checked line by line in the merge. Where it disagrees with the rev1 schematic or `src/hal/rp2350-card/nd_bus_pins.h`, those win.*

### Design 2 Detailed Implementation -- Chip Selection, Read/Write, Memory Emulation

This section details exactly how Design 2 (8-bit Latched BD Interface) works at the chip level, including read/write sequences, bus drive control, timing verification for IOX and DMA, and an extension for emulating RAM on the bus.

#### Chip Selection

Design 2 uses three logical groups:

##### Input Latch Group (Capture from Bus)

**Function**: Capture the 24-bit BD bus state instantly when /BAPR asserts, so the MCU can read it later at its leisure.

**Recommended chip**: **74LVC574** -- octal D-type flip-flop with 3-state outputs.

| Feature | Value |
|---------|-------|
| Type | Octal positive-edge-triggered D flip-flop |
| Inputs | 5V tolerant (input pins accept 5V at 3.3V VCC) |
| Outputs | 3-state, controlled by /OE |
| Clock | Captures D on rising edge of CLK |
| Propagation delay | 3-7 ns |
| Supply | 1.65V - 3.6V |

**Why edge-triggered (574) instead of transparent latch (573)**:
- 574 captures on a clean edge (rising edge of CLK)
- 573 is transparent while LE is HIGH -- data tracks input
- We want to **freeze** the bus state at the moment /BAPR asserts, not track it

**Connection**:
```
  Bus side:    /BD 0-7    -> 74LVC574 #1 D inputs (8 lines)
               /BD 8-15   -> 74LVC574 #2 D inputs
               /BD 16-23  -> 74LVC574 #3 D inputs

  Clock:       /BAPR -> 74LVC14 inverter -> U19 XOR -> CLK pin (rising edge = falling edge of /BAPR)
                                            (all three latches share same CLK)
               LOKI rev1 (2026-11-30): the other XOR input is CAP_STROBE (U16 bit 5). Firmware
               pulses it in the data phase to re-clock the same latches with the DATA word.
               See BUS-INTERFACE-HW.md (was BUS-GLUE-LOGIC.md).

  MCU side:    /OE_IN_0 controlled by PIO -> 74LVC574 #1 /OE
               /OE_IN_1 controlled by PIO -> 74LVC574 #2 /OE
               /OE_IN_2 controlled by PIO -> 74LVC574 #3 /OE

               Q outputs of all three latches connect to shared 8-bit MCU data bus (only one /OE active at a time)
```

**Total**: 3x 74LVC574 + 1x 74LVC14 (the inverter is shared with other signal conditioning).

##### Output Drive Group (Drive to Bus)

**Function**: Hold a 24-bit value stable, then drive it onto the bus when commanded.

**Two-stage approach** (recommended):

1. **Output latches**: 3x 74LVC574 -- hold the 24-bit value the MCU wants to send
2. **Output transceivers**: 3x 74LVT245 -- level shift 3.3V to 5V, drive the bus with sufficient strength

| Stage | Chip | Function |
|-------|------|----------|
| Latch | 74LVC574 | Holds data, clocked by PIO when MCU writes |
| Driver | 74LVT245 | 3.3V to 5V level shift, /OE controlled by PIO |

**Connection**:
```
  MCU side:    Shared 8-bit bus -> 74LVC574 #4 D inputs
                                -> 74LVC574 #5 D inputs
                                -> 74LVC574 #6 D inputs

  Latch CLK:   PIO drives LE_OUT_0 -> 74LVC574 #4 CLK
               PIO drives LE_OUT_1 -> 74LVC574 #5 CLK
               PIO drives LE_OUT_2 -> 74LVC574 #6 CLK

  Latch -> Driver:
               74LVC574 #4 Q outputs -> 74LVT245 #1 A inputs
               74LVC574 #5 Q outputs -> 74LVT245 #2 A inputs
               74LVC574 #6 Q outputs -> 74LVT245 #3 A inputs

  Driver -> Bus:
               74LVT245 #1 B outputs -> /BD 0-7
               74LVT245 #2 B outputs -> /BD 8-15
               74LVT245 #3 B outputs -> /BD 16-23

  All three 74LVT245 DIR pins tied HIGH (always A->B = transmit)
  All three 74LVT245 /OE pins tied to /BD_OE_BUS (PIO control)
```

**Total**: 3x 74LVC574 (output latches) + 3x 74LVT245 (output drivers) = 6 chips.

##### Alternative: Registered Transceivers (74LVC646)

A more compact option uses **74LVC646** -- octal bus transceiver with built-in registers in BOTH directions and 3-state outputs.

| Feature | 74LVC646 |
|---------|----------|
| Type | Bus transceiver with internal D registers |
| Direction | Bidirectional (DIR pin) |
| Latches | One in each direction (8-bit each) |
| 3-state | Independent /OE for each direction |

Three 74LVC646 chips can replace the 3x 74LVC574 input + 3x 74LVC574 output + 3x 74LVT245 = **6 chips become 3 chips**. This saves PCB area and reduces routing complexity.

**Trade-off**: 74LVC646 is less common than 74LVC574 and 74LVT245. Stock and price may favor the discrete approach.

**Recommendation**: Start with discrete 74LVC574 + 74LVT245 for the prototype (easy to source, well documented). Migrate to 74LVC646 for the production board to reduce chip count.

##### Total Chip Count for Design 2 (Discrete)

| Chip | Quantity | Function |
|------|----------|----------|
| 74LVC574 | 3 | Input latches (BD bus -> MCU) |
| 74LVC574 | 3 | Output latches (MCU -> drive stage) |
| 74LVT245 | 3 | Output drivers (3.3V -> 5V, drive bus) |
| 74LVC14 | 1 | Schmitt-trigger inverters (/BAPR clock + signal conditioning) |
| 74LVC07 | 1 | Open-drain wired-OR drivers (BREQ, BINT, etc.) |
| 74LVC125 | 1 | Daisy-chain pass-through buffer |
| **Total** | **12** | |

(Plus pull resistors and bypass capacitors)

#### Read Sequence (24-bit BD Bus -> MCU)

The read happens in two phases: hardware capture (instant on /BAPR), then MCU reads via 3 chunks.

##### Phase 1: Hardware Capture (0 ns MCU time)

```
1. /BAPR asserts on bus (CPU drives address)
2. 74LVC14 inverts /BAPR -> CLK rising edge
3. All three 74LVC574 input latches capture BD 0-23 simultaneously
4. Address is now frozen in latches
5. Bus state can change without affecting captured data
```

##### Phase 2: MCU Reads via Shared 8-bit Bus

```
PIO state machine reads (typical timing at 150 MHz PIO clock):

  Cycle 1: Set /OE_IN_0 = LOW         (~7 ns)
  Cycle 2: Read GPIO 12-19 -> byte0   (~7 ns)
  Cycle 3: Set /OE_IN_0 = HIGH        (~7 ns)
  Cycle 4: Set /OE_IN_1 = LOW         (~7 ns)
  Cycle 5: Read GPIO 12-19 -> byte1   (~7 ns)
  Cycle 6: Set /OE_IN_1 = HIGH        (~7 ns)
  Cycle 7: Set /OE_IN_2 = LOW         (~7 ns)
  Cycle 8: Read GPIO 12-19 -> byte2   (~7 ns)
  Cycle 9: Set /OE_IN_2 = HIGH        (~7 ns)

  MCU value = (byte2 << 16) | (byte1 << 8) | byte0

  Total: ~63 ns (9 cycles @ 150 MHz)
  Plus latch /OE propagation delay: ~3-5 ns per chunk
  Total realistic: ~80-100 ns
```

The shared bus prevents bus contention because only one input latch has /OE active at a time.

#### Write Sequence (MCU -> 24-bit BD Bus)

##### Phase 1: MCU Loads Output Latches

```
PIO state machine writes:

  Cycle 1: Drive GPIO 12-19 = byte0  (~7 ns)
  Cycle 2: Pulse LE_OUT_0 (HIGH-LOW) (~14 ns, 2 cycles)
            -> 74LVC574 #4 captures byte0
  Cycle 3: Drive GPIO 12-19 = byte1  (~7 ns)
  Cycle 4: Pulse LE_OUT_1            (~14 ns)
  Cycle 5: Drive GPIO 12-19 = byte2  (~7 ns)
  Cycle 6: Pulse LE_OUT_2            (~14 ns)

  Total: ~63 ns to load all three output latches
  All 24 bits now sit on the 74LVT245 input pins, ready to drive
```

##### Phase 2: Enable Bus Drivers

```
  Cycle 7: Set /BD_OE_BUS = LOW      (~7 ns)
  Cycle 8: Wait for level shifter    (3-5 ns 74LVT245 propagation)

  Bus now shows the 24-bit value
  Driven by 3x 74LVT245 (each with mA-class drive strength)

  Total time from start of write to valid bus output: ~80 ns
```

##### Phase 3: Release the Bus

```
  When data is no longer needed (after /BDRY handshake):
  Cycle N: Set /BD_OE_BUS = HIGH     (~7 ns)

  74LVT245 outputs go high-Z within ~5 ns
  Bus is released, other devices may drive
```

#### Bus Drive Enable (/BD_OE_BUS) Control

The /BD_OE_BUS signal is the master enable for our card to drive the BD bus. Critical safety rules:

| Situation | /BD_OE_BUS State |
|-----------|------------------|
| Power-up (before MCU boot) | HIGH (pull-up resistor) -- bus drivers OFF |
| MCU initializing | HIGH (initial GPIO state) -- bus drivers OFF |
| CPU IOX read cycle, we are not target | HIGH -- not driving |
| CPU IOX read cycle, we are the target | LOW during data phase only |
| CPU IOX write cycle | HIGH -- CPU drives, we just listen |
| DMA we initiated, address phase | LOW (we drive address) |
| DMA we initiated, data phase write | LOW (we drive data) |
| DMA we initiated, data phase read | HIGH (memory drives data) |
| Power-down or fault | HIGH (pull-up brings it back) |

The PIO state machine carefully sequences /BD_OE_BUS based on the current bus cycle phase.

#### Timing Verification: IOX

##### IOX Read (CPU reads from us)

```
Time     Event
-------- ------------------------------------------------
   0 ns  CPU asserts /BAPR (address valid on bus)
   2 ns  Hardware: 74LVC14 inverts /BAPR
   5 ns  Hardware: 74LVC574 latches capture 24-bit address
   5 ns  RP2350 PIO sees /BAPR, starts reading address
  85 ns  PIO has read all 24 bits via 3 chunks
  85 ns  PIO decodes: is this our register?
 100 ns  YES -- prepare data response
 100 ns  CPU asserts /BIOXE
 105 ns  PIO sees /BIOXE
 110 ns  Interface decides: this is read (target reg is input)
 110 ns  PIO asserts /BINPUT
 130 ns  CPU sees /BINPUT, releases WDA buffer
 140 ns  CPU asserts /BINACK
 145 ns  PIO sees /BINACK, starts loading output latches
 220 ns  PIO has loaded 3 output latches (24 bits)
 220 ns  PIO asserts /BD_OE_BUS = LOW (drive bus)
 225 ns  Output transceivers driving bus
 230 ns  PIO asserts /BDRY
 245 ns  CPU strobes data into DBR
 250 ns  CPU releases /BIOXE and /BINACK
 255 ns  PIO releases /BD_OE_BUS, /BDRY, /BINPUT, BD lines
 255 ns  Bus free

TOTAL: ~255 ns from /BAPR to bus release
BUS LIMIT: 8000 ns (8 us)
MARGIN: 31x -- comfortable
```

##### IOX Write (CPU writes to us)

```
Time     Event
-------- ------------------------------------------------
   0 ns  CPU asserts /BAPR + address on BD
   5 ns  Hardware latches address
  85 ns  PIO has read address
  90 ns  PIO decodes: is this our register?
 100 ns  CPU asserts /BIOXE + data on BD
 105 ns  Hardware: but wait, our latches still hold the ADDRESS
        We need to either re-latch on /BIOXE, or use a SEPARATE data latch

 ** This requires either: **
   Option 1: Re-clock the input latches on /BIOXE OR /BAPR (combine via gate)
   Option 2: Add separate data input latches clocked by /BIOXE
   Option 3: Use 74LVC646 registered transceivers with two captures
```

> **Important design consideration**: For IOX write, the same input latches that captured the address must be **re-clocked** to capture the data, OR we need a second set of latches. See "IOX Write Latch Strategy" below.

##### IOX Write Latch Strategy

There are three ways to handle data capture during IOX write:

**Strategy A: Re-clock the same latches on /BIOXE**

Combine /BAPR and /BIOXE via a logic gate (e.g., AND of inverted signals = OR of asserted signals) to clock the same latches:

```
  CLK_LATCH = NOT(/BAPR) OR NOT(/BIOXE)
            = /BAPR LOW OR /BIOXE LOW

  74LVC02 NOR gate:
    /BAPR ----+
              |--NOR--> CLK_LATCH (inverted output)
    /BIOXE ---+

  Wait, this needs inverted output. Use 74LVC32 (OR):
    NOT(/BAPR) -+
                |--OR--> CLK_LATCH
    NOT(/BIOXE)-+

  Or use 74LVC02 NOR:
    /BAPR -+                          ____
           |--NOR--> CLK_LATCH = /BAPR + /BIOXE  (HIGH when either is LOW)
    /BIOXE-+

  When either /BAPR or /BIOXE goes LOW, CLK_LATCH goes HIGH
  Rising edge of CLK_LATCH triggers 74LVC574 capture
```

The PIO must read the latches **after the address phase but before the data phase** (to grab the address), then again after the data phase (to grab the data).

**Strategy B: Separate data input latches**

Add 2x more 74LVC574 (16-bit data is sufficient for IOX, but we can do 24 bits to match the bus):

| Latch Set | Trigger | Captures |
|-----------|---------|----------|
| Address latches (existing 3x 74LVC574) | /BAPR | 24-bit address |
| Data input latches (new 2x 74LVC574) | /BIOXE | 16-bit data (BD 0-15) |

PIO reads address from address latches, then later reads data from data latches via different chip selects.

**Cost**: +2 chips, +2 GPIO for separate /OE pins.

**Strategy C: Use 74LVC646 with two-step capture**

The 74LVC646 has independent latch enables. Trigger the AB latch on /BAPR (address) then trigger again on /BIOXE (data).

But the 74LVC646 has only ONE latch per direction, so you'd lose the address when capturing data. Unless we use the second direction (BA) for data capture. This is messy.

**Recommendation**: **Strategy B (separate data latches)**. Slightly more chips but cleaner logic and easier debugging.

#### Updated Chip Count for Design 2 (with Strategy B for IOX write)

| Chip | Quantity | Function |
|------|----------|----------|
| 74LVC574 | 3 | Address input latches (BD 0-23, /BAPR clock) |
| 74LVC574 | 2 | Data input latches (BD 0-15, /BIOXE clock) |
| 74LVC574 | 3 | Output latches (MCU -> drive stage) |
| 74LVT245 | 3 | Output drivers (3.3V -> 5V, drive bus) |
| 74LVC14 | 1 | Schmitt inverters (/BAPR, /BIOXE clock conditioning) |
| 74LVC07 | 1 | Open-drain wired-OR drivers |
| 74LVC125 | 1 | Daisy-chain pass-through buffer |
| **Total** | **14** | |

#### Timing Verification: DMA

For DMA, our card is the bus master. We drive everything.

##### DMA Output (Memory Read) Cycle

```
Time     Event
-------- ------------------------------------------------
   0 ns  PIO asserts /BREQ (we want the bus)
        (CPU/BCU completes current cycle)
 200 ns  BCU asserts /BMEM and /OUTGRANT
 205 ns  PIO sees /INGRANT
 215 ns  We have grant, prepare to drive bus
 215 ns  PIO loads memory address into output latches (~80 ns)
 295 ns  PIO asserts /BD_OE_BUS = LOW
 300 ns  Address valid on bus
 305 ns  PIO asserts /BAPR
 310 ns  /BINPUT remains HIGH (= read direction)
 360 ns  Address phase done, PIO releases /BD_OE_BUS (or holds for BDAP)
 360 ns  PIO asserts /BDAP ("BD free for memory data")
        (Wait for memory to respond)
 500 ns  Memory drives data on BD lines
 510 ns  Memory asserts /BDRY
 515 ns  Hardware: 74LVC574 input latches capture data on /BAPR... wait
        NO -- /BAPR is no longer being clocked

        We need ANOTHER capture trigger for the read data
        Use: /BDRY clocks the input latches for DMA read data
```

**Important**: For DMA read, we need to capture the data when memory asserts /BDRY. This is similar to the IOX write problem -- we need a second capture trigger.

**Solution**: Combine /BAPR + /BIOXE + /BDRY into the latch clock (any of them can trigger capture). Or use Strategy B with a third trigger source.

##### Updated Strategy B for DMA Read

| Latch Set | Trigger | Captures |
|-----------|---------|----------|
| Address latches (3x 74LVC574) | /BAPR | 24-bit address (CPU IOX or our DMA) |
| Data input latches (2x 74LVC574) | /BIOXE OR /BDRY (gated) | 16-bit data |

Use a 74LVC02 NOR gate to combine /BIOXE and /BDRY:
```
  CLK_DATA_LATCH = NOT(/BIOXE) OR NOT(/BDRY)
                 = HIGH when either is LOW
                 = capture when CPU writes IOX data OR memory responds with DMA data
```

This works because:
- IOX write: CPU asserts /BIOXE -> data latch captures
- IOX read: we don't need data latch (we're driving)
- DMA read: memory asserts /BDRY -> data latch captures
- DMA write: we don't need data latch (we're driving)

So one set of data latches serves both IOX write and DMA read.

##### DMA Cycle Total Time

```
Time     Event
-------- ------------------------------------------------
   0 ns  Assert /BREQ
 200 ns  Receive /INGRANT
 215 ns  Prepare and load address (~80 ns)
 305 ns  Assert /BAPR + /BMEM + drive bus
 360 ns  Address phase complete, assert /BDAP
 500 ns  Memory drives data
 515 ns  Hardware captures data
 600 ns  PIO reads data from latches (~80 ns)
 610 ns  PIO releases /BD_OE_BUS (if still asserted)
 620 ns  /BDRY trailing edge, bus free

TOTAL: ~620 ns per DMA word
THROUGHPUT: ~1.6 MB/s (one word every 620 ns)
SUFFICIENT FOR: Floppy, terminal, HDLC, SMD (marginal)
```

For DMA write, the timing is similar but we drive the data instead of capturing it.

#### Memory Emulation Extension

To make the controller card emulate memory (so the CPU sees it as part of the memory system), the card must respond to memory read/write cycles addressed to its memory range.

##### What Changes

1. **Sniff /BMEM** to detect memory cycles vs IOX cycles
2. **Capture address on /BAPR** (already done)
3. **Decode**: is the address in our memory range?
4. **For memory READ**: drive data from our internal RAM/PSRAM to the bus
5. **For memory WRITE**: capture data from the bus into our internal RAM/PSRAM
6. **Assert /BDRY** when ready

##### Memory Cycle Detection

The PIO state machine watches /BMEM and /BAPR:
- /BMEM HIGH + /BAPR HIGH = idle
- /BAPR LOW with /BMEM HIGH = IOX cycle (existing)
- /BAPR LOW with /BMEM LOW = memory cycle (new)

##### Memory READ Response

```
Time     Event
-------- ------------------------------------------------
   0 ns  CPU asserts /BAPR + /BMEM, address on BD
   5 ns  Address latches capture
  85 ns  PIO has read address
  90 ns  Decode: is this our memory range? YES
  90 ns  Look up data in internal SRAM/PSRAM
        (PSRAM access ~100-200 ns, SRAM ~10 ns)
 100 ns  CPU asserts /BDAP ("BD free for our data")
 200 ns  PIO has fetched data from PSRAM
 200 ns  Load data into output latches (~80 ns for 16-bit)
 280 ns  Assert /BD_OE_BUS = LOW
 285 ns  Drive 16-bit data on BD 0-15
 290 ns  Assert /BDRY
 305 ns  CPU reads data
 310 ns  CPU releases /BMEM
 315 ns  Release everything

TOTAL: ~315 ns per memory read
WITHIN 8 us: yes, 25x margin
```

##### Memory WRITE Capture

```
Time     Event
-------- ------------------------------------------------
   0 ns  CPU asserts /BAPR + /BMEM + /BINPUT, address on BD
   5 ns  Address latches capture
  85 ns  PIO has read address
  90 ns  Decode: is this our memory range? YES
 100 ns  CPU drives data on BD + asserts /BDAP
 105 ns  Data latches capture (clocked by /BDAP via gate)
 185 ns  PIO has read data
 200 ns  PIO writes data to internal SRAM/PSRAM
 250 ns  Assert /BDRY ("data accepted")
 270 ns  CPU releases /BMEM
 275 ns  Release everything

TOTAL: ~275 ns per memory write
```

##### Hardware Additions for Memory Emulation

The existing Design 2 hardware supports memory emulation with **one critical addition**: the data input latches must be clocked by /BDAP (not /BIOXE) for memory cycles, OR we add a third trigger:

| Signal | Source | When to Capture |
|--------|--------|-----------------|
| /BIOXE | CPU IOX cycle | Capture data for IOX write |
| /BDRY | Memory response in DMA | Capture data for DMA read |
| /BDAP | CPU memory write | Capture data for memory write to us |

Combine all three with a 3-input NOR gate (74LVC10) or two 2-input NOR gates:
```
  CLK_DATA_LATCH = NOT(/BIOXE) OR NOT(/BDRY) OR NOT(/BDAP)
                 = capture on any of the three triggers
```

**Cost**: +1 chip (74LVC02 NOR or 74LVC10 3-input NOR)

##### Memory Emulation Storage

For the memory emulation, internal RAM choices:

| Storage | Size | Speed | Use Case |
|---------|------|-------|----------|
| RP2350 internal SRAM | 520 KB | ~10 ns | Fastest, register-style memory |
| PSRAM (BB48R) | 8 MB | ~100-200 ns | Bulk memory, large emulated region |

For a small ROM emulation (boot loader, ~1 KB), use SRAM for fastest response. For emulating a large memory bank, use PSRAM with the SRAM as a sector cache.

##### Memory Emulation Timing Risk

Memory cycles on the ND-100 are fast in real hardware (~200-500 ns). Our emulated memory takes ~275-315 ns. This is **within spec but tight** if the rest of the system expects faster memory.

If memory emulation is needed for **performance-critical purposes** (e.g., emulating an extension memory bank used by SINTRAN), test carefully on real hardware. For diagnostic or boot purposes, the timing is fine.

##### Memory Emulation Limitations

- **PSRAM access latency** (~100-200 ns) eats into the bus cycle budget
- **No cache coherency** with real ND-100 memory -- our emulated memory is a separate region
- **Address space conflicts** must be avoided (CPU must not access the same physical address from both real memory and our card)

#### Summary: Is Design 2 Quick Enough?

| Cycle Type | Time | Bus Limit | Margin |
|-----------|------|-----------|--------|
| IOX read | ~255 ns | 8000 ns | 31x |
| IOX write | ~200 ns | 8000 ns | 40x |
| IDENT response | ~150 ns | 100 ns window for decision | ✓ if hardware pass-through |
| DMA word read | ~620 ns | 8000 ns | 13x |
| DMA word write | ~600 ns | 8000 ns | 13x |
| Memory emulation read | ~315 ns | 8000 ns | 25x |
| Memory emulation write | ~275 ns | 8000 ns | 29x |

**All operations fit comfortably** within the 8 us bus cycle limit. The IDENT 100 ns decision window requires hardware default pass-through (74LVC125), which Design 2 already includes.

#### Final Component List for Design 2 (Full Memory Emulation)

| Chip | Qty | Function | Approx Cost |
|------|-----|----------|-------------|
| 74LVC574 | 3 | Address input latches (24-bit, /BAPR clocked) | $1.50 |
| 74LVC574 | 2 | Data input latches (16-bit, /BIOXE+/BDRY+/BDAP clocked) | $1.00 |
| 74LVC574 | 3 | Output latches (24-bit, PIO clocked) | $1.50 |
| 74LVT245 | 3 | Output drivers (3.3V -> 5V, /BD_OE_BUS controlled) | $2.40 |
| 74LVC14 | 1 | Schmitt inverters for clock conditioning | $0.30 |
| 74LVC07 | 1 | Open-drain drivers (/BREQ, /BINT, /BDRY out, /BINPUT out, /BDAP out) | $0.30 |
| 74LVC02 or 74LVC10 | 1 | NOR gate for data latch clock combining | $0.30 |
| 74LVC125 | 1 | Daisy-chain pass-through buffer | $0.30 |
| **Total** | **15** | | **~$7.60** |

Plus pull resistors (~16 x 10K, ~$0.50 in arrays), bypass caps (~15 x 0.1uF, ~$0.50), connectors, PCB.

**BD interface chip count: 15** (modest)
**Total BD interface cost: ~$8** (plus passives)

---

### Firmware Architecture Reference

This section describes the firmware architecture in detail: PIO state machines, central registers, DMA, CPU-side handlers, and the bus drive API. This is the **definitive firmware design** for the controller card.

#### PIO Capture Speed Analysis

The PIO can capture bus state into its FIFO within ~40 ns, well inside the 50 ns BAPR address hold window. This means external hardware latches are still useful (Design 2 architecture), but PIO-based capture is also viable as a software pattern. The actual hardware uses Design 2 (8-bit latched), but the PIO-based timing analysis below shows the firmware can react to bus events in microsecond timeframes.

#### Why PIO Can Replace Hardware Latches (Theoretical)

##### PIO Latency Analysis

The RP2350 PIO runs at the system clock (up to 150 MHz on RP2350). One PIO cycle = ~6.67 ns.

A PIO program to capture BD on /BAPR LOW:

```pio
.wrap_target
    wait 0 pin BAPR_PIN     ; wait until /BAPR goes LOW (1 cycle when triggered)
    in pins, 24             ; read 24 BD GPIOs into ISR (1 cycle)
    push                    ; push to RX FIFO (1 cycle, or auto-push)
    wait 1 pin BAPR_PIN     ; wait for /BAPR HIGH (release for next cycle)
.wrap
```

**Timing breakdown**:

| Step | Time | Notes |
|------|------|-------|
| Bus /BAPR asserted | 0 ns | CPU drives /BAPR LOW on bus |
| Level shifter delay (74LVC245) | 3-6 ns | 5V to 3.3V translation |
| GPIO synchronizer | ~13 ns | 2 PIO cycles for input synchronization |
| `wait 0 pin` triggers | ~7 ns | 1 PIO cycle to detect |
| `in pins, 24` | ~7 ns | 1 PIO cycle to read 24 bits |
| `push` to FIFO | ~7 ns | 1 PIO cycle |
| **Total time to FIFO** | **~37-40 ns** | **Within 50 ns BAPR window** ✓ |

The critical path: **bus edge -> level shifter -> GPIO sync -> PIO read -> FIFO** completes well within the 50 ns address hold time. The 24 BD lines are captured BEFORE the CPU releases the address.

> **Validation**: This works because the RP2350 input synchronizers and PIO together react in ~3-4 cycles. At 150 MHz that's ~20-27 ns. Well below 50 ns.

##### Why FIFO Acts as Latch

Once the data is in the PIO RX FIFO, it stays there until the CPU reads it. The bus can change, the CPU can be busy doing other things -- the captured 24-bit value is safely held in the FIFO. This is functionally identical to a hardware latch.

The PIO RX FIFO is 4 words deep (or 8 deep when joined). Plenty for buffering multiple bus events.

#### PIO Trigger Signal Mapping

In Design 4, the PIO acts as the latch -- but **trigger signals** still need to reach the PIO state machines so they know **when** to read the BD lines. There are no external data latches; instead, PIO state machines wait on the trigger signals and read BD GPIOs directly.

Each PIO state machine watches one trigger signal and reads 24 BD bits when the trigger asserts:

| PIO SM | Trigger Signal | Trigger Direction | Action | FIFO Tag |
|--------|---------------|-------------------|--------|----------|
| **PIO0.SM0** -- ADDR_CAPTURE | /BAPR | Falling edge (asserted LOW) | Read 24 BD bits, push to RX FIFO | "ADDR" event |
| **PIO0.SM1** -- IOX_DATA | /BIOXE | Falling edge | Read 24 BD bits, push to RX FIFO | "IOX_DATA" event |
| **PIO0.SM2** -- MEM_DATA | /BDAP | Falling edge | Read 16 BD bits, push to RX FIFO | "MEM_DATA" event |
| **PIO0.SM3** -- DMA_READ | /BDRY (incoming) | Falling edge during our DMA | Read 16 BD bits, push to RX FIFO | "DMA_DATA" event |

> **Important**: All 4 PIO state machines share the **same input pin set** (BD 0-23). Multiple PIO SMs can read the same GPIO pins simultaneously without conflict because they're all reading, not driving. Each SM has its own wait condition and its own FIFO.

##### Why Separate State Machines per Trigger

A PIO `wait` instruction can only watch **one pin (or a Y register condition)** at a time. We have three different events that can trigger a data read:

- **/BIOXE asserted**: CPU IOX cycle, capture data on the bus
- **/BDAP asserted**: CPU memory write or our DMA write phase, capture data
- **/BDRY asserted (incoming)**: Memory responding to our DMA read, capture data

Each event requires a different PIO state machine because each `wait` is single-pin. The RP2350B has 12 PIO state machines (4 per PIO block x 3 blocks), so dedicating 4 to bus capture is fine.

##### PIO Program Examples

**SM0 -- Address Capture**:
```pio
.program addr_capture
.wrap_target
    wait 0 pin BAPR_PIN     ; wait for /BAPR LOW
    in pins, 24             ; read 24 BD bits
    push                    ; push to FIFO (CPU drains)
    wait 1 pin BAPR_PIN     ; wait for /BAPR HIGH (release)
.wrap
```

**SM1 -- IOX Data Capture**:
```pio
.program iox_data_capture
.wrap_target
    wait 0 pin BIOXE_PIN    ; wait for /BIOXE LOW
    in pins, 24             ; read 24 BD bits (data driven by CPU on IOX write)
    push                    ; push to FIFO
    wait 1 pin BIOXE_PIN    ; wait for /BIOXE HIGH
.wrap
```

**SM2 -- Memory Data Capture**:
```pio
.program mem_data_capture
.wrap_target
    wait 0 pin BDAP_PIN     ; wait for /BDAP LOW
    in pins, 16             ; read lower 16 BD bits (data is 16-bit on memory cycles)
    push                    ; push to FIFO
    wait 1 pin BDAP_PIN     ; wait for /BDAP HIGH
.wrap
```

**SM3 -- DMA Read Data Capture**:
```pio
.program dma_read_capture
.wrap_target
    wait 0 pin BDRY_PIN     ; wait for /BDRY LOW (memory responding)
    in pins, 16             ; read lower 16 BD bits
    push                    ; push to FIFO
    wait 1 pin BDRY_PIN     ; wait for /BDRY HIGH
.wrap
```

> **Note on SM3**: This SM should only be ARMED when our card has initiated a DMA read cycle. Otherwise it would trigger on every /BDRY assertion (including ones from CPU IOX cycles). The CPU enables/disables this SM as needed.

##### Trigger Signals as GPIO Inputs

The trigger signals are normal RP2350 GPIO inputs (after level shifting through 74LVC14). They are not connected to any external latch -- the PIO directly senses them and reacts.

| Signal | RP2350 GPIO | Buffer | Used by PIO SM |
|--------|------------|--------|----------------|
| /BAPR | GP26 | 74LVC14 | PIO0.SM0 (ADDR_CAPTURE) |
| /BIOXE | GP27 | 74LVC14 | PIO0.SM1 (IOX_DATA) |
| /BDAP | GP31 | 74LVC14 | PIO0.SM2 (MEM_DATA) |
| /BDRY | GP30 | 74LVC14 | PIO0.SM3 (DMA_READ) |

These pins are also readable by software via normal GPIO read for state checks (e.g., the bus protocol handler can check /BIOXE state directly).

##### Event Tagging

Since multiple SMs push to separate FIFOs, the CPU drains each FIFO and knows which kind of event it is by which FIFO it came from. No tag bits needed.

If using a single FIFO (joined), the SM would need to push a tag along with the data:

```pio
    in pins, 24
    set y, 1                ; tag = 1 for "address"
    in y, 8                 ; shift tag into ISR
    push                    ; push 32-bit value: [tag][data]
```

But with 4 separate FIFOs, this is unnecessary.

#### Unified Single-State-Machine Architecture (Recommended)

A more elegant approach uses **one state machine** that handles BOTH address and data capture, and uses **bit 24 (or bit 31)** to tag whether each FIFO entry is an address or data word. The CPU consumer (or DMA) reads from a single FIFO and dispatches based on the tag bit.

This works because address capture (/BAPR) and data capture (/BIOXE, /BDAP, /BDRY) are **sequential** within a bus cycle:

1. /BAPR asserts first (address phase)
2. /BIOXE / /BDAP / /BDRY asserts later (data phase)

A single PIO state machine can wait for /BAPR, capture address, then wait for the data trigger, capture data, push both -- all sequentially.

##### Tag Bit Convention

Use **bit 24** (or bit 31 for 32-bit alignment) to distinguish:

| Tag bit | Meaning | Lower bits |
|---------|---------|-----------|
| `0` | Address | 24-bit BD address value |
| `1` | Data | 24-bit BD data value (or 16-bit padded) |

CPU side dispatches:
```c
uint32_t fifo_word = pio_sm_get(pio, sm);
if (fifo_word & (1u << 24)) {
    handle_data(fifo_word & 0x00FFFFFF);
} else {
    handle_address(fifo_word & 0x00FFFFFF);
}
```

##### Single-SM PIO Program (Unified Capture)

```pio
.program bus_capture
.wrap_target

    ; --- Address phase ---
    wait 0 pin BAPR_PIN     ; wait for /BAPR LOW
    in pins, 24             ; read 24 BD bits (address)
    set y, 0                ; tag = 0 (address)
    in y, 8                 ; shift tag into ISR -> bit 24-31
    push                    ; push to FIFO: [00000000][address]
    wait 1 pin BAPR_PIN     ; wait for /BAPR HIGH

    ; --- Data phase ---
    ; The next strobe could be /BIOXE, /BDAP, or /BDRY
    ; We use IRQ-driven dispatch via a helper state machine
    irq wait 4              ; wait for IRQ4 (raised by helper SM)
    in pins, 24             ; read 24 BD bits (data)
    set y, 1                ; tag = 1 (data)
    in y, 8                 ; shift tag into ISR
    push                    ; push to FIFO: [00000001][data]

.wrap
```

##### Helper State Machine for Multi-Trigger Detection

Since PIO `wait` can only watch one pin, we need a helper SM that watches **all three** data trigger signals (/BIOXE, /BDAP, /BDRY) and raises an IRQ to wake the main SM:

```pio
.program data_trigger
.wrap_target
    mov osr, ~null          ; load 0xFFFFFFFF
    out pins, 1             ; configure pin direction (one-time setup)

    ; Watch /BIOXE
    jmp pin_low_check
pin_low_check:
    in pins, 3              ; read /BIOXE, /BDAP, /BDRY (3 pins, contiguous)
    mov x, isr              ; save to X
    jmp x-- not_zero        ; if all 3 pins HIGH (X = 7), no trigger
    irq set 4               ; one of the pins is LOW, signal main SM
not_zero:
.wrap
```

Or more simply, run **3 helper SMs** in parallel, each watching one signal:

```pio
.program iox_trigger
.wrap_target
    wait 0 pin BIOXE_PIN
    irq set 4               ; signal main SM
    wait 1 pin BIOXE_PIN
.wrap

.program bdap_trigger
.wrap_target
    wait 0 pin BDAP_PIN
    irq set 4               ; same IRQ
    wait 1 pin BDAP_PIN
.wrap

.program bdry_trigger
.wrap_target
    wait 0 pin BDRY_PIN
    irq set 4               ; same IRQ
    wait 1 pin BDRY_PIN
.wrap
```

All three trigger SMs raise the same IRQ4. The main capture SM waits for IRQ4 and reads data when any trigger fires.

##### Updated Architecture (Unified Capture with IRQ Dispatch)

| PIO SM | Role | Watches | Raises |
|--------|------|---------|--------|
| **PIO0.SM0** -- BUS_CAPTURE | Main capture (address + data, push with tag bit) | /BAPR direct, IRQ4 for data | Pushes to RX FIFO |
| **PIO0.SM1** -- IOX_TRIGGER | Helper -- detect /BIOXE assertion | /BIOXE | IRQ4 |
| **PIO0.SM2** -- BDAP_TRIGGER | Helper -- detect /BDAP assertion | /BDAP | IRQ4 |
| **PIO0.SM3** -- BDRY_TRIGGER | Helper -- detect /BDRY assertion (DMA only) | /BDRY | IRQ4 |

Only **one FIFO** needs to be drained by the CPU, simplifying the consumer logic. The tag bit indicates whether the entry is an address or data event.

##### Why Tag the Data on the PIO Side

Tagging on the PIO side (rather than tracking state in CPU code) has key advantages:

1. **Atomic event ordering**: The FIFO order is the bus cycle order. No race conditions between separate FIFOs.
2. **Simpler CPU code**: Single dispatch loop, no FIFO arbitration.
3. **DMA-friendly**: The CPU can configure a hardware DMA to drain the single FIFO into a circular buffer in RAM. The DMA sees a continuous stream of tagged events.
4. **Lower latency**: No CPU intervention needed to read multiple FIFOs in sequence.

##### DMA-Driven FIFO Drain

Instead of CPU polling, configure a hardware DMA channel to continuously transfer from the PIO RX FIFO to a circular buffer in SRAM/PSRAM:

```
  PIO0.SM0 RX FIFO --[DMA]--> Circular buffer in RAM
                                    ^
                                    |
                              CPU drains buffer
                              and dispatches based
                              on tag bit
```

The DMA fires automatically whenever the FIFO has data, without any CPU intervention. The CPU processes events from the buffer at its own pace, decoupled from the bus timing.

#### Detailed Tag Bit Format

Using bit 24 leaves bits 25-31 for additional metadata:

| Bits | Content | Notes |
|------|---------|-------|
| 0-23 | BD bus value | 24-bit address or data |
| 24 | Tag: 0 = address, 1 = data | Set by PIO SM |
| 25 | Trigger source bit 0 | (optional) which signal triggered |
| 26 | Trigger source bit 1 | (optional) |
| 27-31 | Reserved | Future use |

If we want to know **which trigger** caused the data event (BIOXE vs BDAP vs BDRY), encode 2 bits in positions 25-26:

| Bit 26 | Bit 25 | Trigger |
|--------|--------|---------|
| 0 | 0 | /BAPR (address) |
| 0 | 1 | /BIOXE (IOX data) |
| 1 | 0 | /BDAP (memory data) |
| 1 | 1 | /BDRY (DMA data) |

Each helper SM would need to set a different value before raising the IRQ. This costs more PIO instructions but fully identifies the bus cycle type from the FIFO entry alone.

#### Output Latch + Output Enable in One Chip

For driving the bus, the ideal chip combines:
1. **Latch** (D flip-flop or transparent latch) -- holds 8 bits stable
2. **3-state output** with **output enable** -- chip can be tristated until commanded

Several chip families provide this in a single package:

##### Recommended Output Latch+OE Chips

| Chip | Type | Trigger | OE | Speed | Notes |
|------|------|---------|----|----|-------|
| **74LVC574** | Octal D flip-flop | Edge (rising CLK) | /OE pin | 3-7 ns | **Most common, recommended** |
| **74LVC573** | Octal transparent latch | Level (LE high = transparent) | /OE pin | 3-7 ns | Latches on LE falling edge |
| **74LVT574** | Octal D flip-flop, low voltage | Edge | /OE pin | 2-5 ns | Faster, higher drive |
| **74LVT373** | Octal transparent latch, LV | Level | /OE pin | 2-5 ns | Faster than 573 |
| **74AHC574** | Octal D flip-flop, advanced HC | Edge | /OE pin | 4-8 ns | 5V tolerant |
| **74LVC16374** | 16-bit D flip-flop | Edge | 2x /OE pins | 3-7 ns | One chip for 16 bits |
| **74LVC16374A** | 16-bit version (faster) | Edge | 2x /OE pins | 2-5 ns | Saves PCB space |

##### How They Work (74LVC574 Example)

The 74LVC574 has:

| Pin | Function |
|-----|----------|
| D0-D7 | 8 data inputs (from MCU) |
| Q0-Q7 | 8 data outputs (to bus) |
| CLK | Clock input -- captures D on rising edge |
| /OE | Output enable -- HIGH = high-Z, LOW = drive Q outputs |

**Sequence to drive 24 bits to the bus**:

```
Start: All /OE pins HIGH (outputs high-Z, bus released)

1. PIO drives shared 8-bit bus = byte 0
2. PIO pulses CLK on chip 1 (rising edge captures byte 0)
3. PIO drives shared 8-bit bus = byte 1
4. PIO pulses CLK on chip 2 (captures byte 1)
5. PIO drives shared 8-bit bus = byte 2
6. PIO pulses CLK on chip 3 (captures byte 2)

Now all three chips hold the desired values, but outputs are still high-Z.

7. PIO drives /OE LOW on all three chips simultaneously
   (single GPIO connected to all three /OE pins)
8. All 24 bits appear on the bus instantly (~3-7 ns propagation)

Bus is now driven with the prepared 24-bit value.

When done:
9. PIO drives /OE HIGH on all three chips
   Outputs go high-Z within ~3-7 ns
   Bus is released
```

**Key feature**: The data is loaded into the latches **before** the bus is driven. The bus only sees the value when /OE is asserted, not during the loading phase. This avoids glitches and bus contention.

##### 74LVC574 Direct to Bus (No Separate Transceiver)

The 74LVC574 is a 3.3V CMOS chip. To drive a 5V bus directly, we need:

| Approach | Chips | Notes |
|----------|-------|-------|
| **74LVC574 + 74LVT245 transceiver** | 6 chips | Latch + level shifter, 2-stage |
| **74LVC574 alone** (if 3.3V output is enough) | 3 chips | Works ONLY if bus accepts 3.3V signals as logic HIGH |
| **74AHC574** alone | 3 chips | 5V supply with 3.3V tolerant inputs from MCU side |
| **74LVC16374** | 2 chips | 16-bit version, 3 chips for 24 bits but bigger pads |

**Critical detail**: The ND-100 bus uses 5V TTL. A 3.3V signal **may be interpreted as HIGH** by the receiving 5V logic if the threshold is below 2.0V. **Standard TTL VIH is 2.0V**, so a 3.3V output is well above this and should work. **However**, this is borderline -- some 5V parts have higher VIH or are sensitive to noise.

**Recommendation**: For maximum reliability, use the **2-stage approach**:
- **74LVC574** as latch (3.3V CMOS, accepts MCU outputs)
- **74LVT245** as output transceiver (3.3V to 5V, drives the bus with proper levels)

This guarantees correct 5V signaling and provides higher drive strength.

**Alternative single-chip**: **74AHC574** runs from 5V and accepts 3.3V inputs. It provides 5V CMOS output levels directly to the bus. Saves chips but verify the 5V variant supports 3.3V input thresholds.

##### Updated Output Stage for Design 2

| Option | Chips | Complexity | 5V output reliability |
|--------|-------|------------|----------------------|
| **74LVC574 + 74LVT245** (2-stage) | 6 chips | Medium | **Best** -- proper 5V levels |
| 74AHC574 (single stage, 5V supply) | 3 chips | Simple | Good -- verify VIH input compatibility |
| 74LVC574 alone (3.3V output) | 3 chips | Simple | Marginal -- works but borderline TTL HIGH |
| 74LVC16374 + level shifter | 2+2 chips | Medium | Best -- 16-bit per chip |

**Recommendation for Design 2**: **74LVC574 + 74LVT245** for guaranteed 5V signaling and higher drive strength. Total 6 chips for the output path (already counted in Design 2 chip list).

##### Why This is Important

The user's question highlights a key design pattern: **load the latches first, then enable the output**. This is called "deferred drive" and provides several benefits:

1. **No glitches**: Bus sees only the final value, not intermediate bytes during loading
2. **Atomic update**: All 24 bits appear simultaneously when /OE asserts
3. **Easy timing**: PIO can take its time loading; the bus only sees the result
4. **Clean release**: /OE deassert tristates the output cleanly

This pattern is essential for any bus interface with multi-byte loading.

#### Central Bus Drive API -- Single Source of Truth

**Critical safety section.** All BD bus driving and bus control signal manipulation MUST go through this centralized API. Direct GPIO writes or PIO commands for these signals are **forbidden** in handler code.

This rule prevents bus contention which can damage the CPU and our 74LVT245 drivers. By having a single code path for bus driving, we can audit and verify the rule in one place.

##### The Single Rule

**We can drive BD 0-23 ONLY in these five states. In any other state, BD MUST be high-Z (/BD_OE_BUS HIGH).**

| # | State | Start condition | End condition | What we drive |
|---|-------|----------------|---------------|---------------|
| **1** | `BD_DRIVE_IOX_READ` | CPU asserts `/BINACK` (after we asserted `/BINPUT` in response to `/BIOXE`) | CPU releases `/BIOXE` | Read register data |
| **2** | `BD_DRIVE_IDENT` | `/INIDENT` active AND our active interrupt mask matches level on BD 0-5 | CPU releases `/INIDENT` | Ident code |
| **3** | `BD_DRIVE_MEM_READ_RESPONSE` | CPU asserts `/BDAP` during memory read cycle to our memory range | CPU releases `/BMEM` | Memory read data |
| **4** | `BD_DRIVE_DMA_ADDRESS` | We captured `/INGRANT` after asserting `/BREQ` | ~50 ns after we assert `/BAPR` | Memory address |
| **5** | `BD_DRIVE_DMA_WRITE_DATA` | DMA write cycle, address phase complete, `/BINPUT` LOW | Memory asserts `/BDRY` | Write data |

**We NEVER drive BD when**:
- `/BAPR` is asserted by the CPU (CPU is driving the address)
- `/BIOXE` is active during a write to us (CPU drives the write data)
- `/BDAP` is active during a CPU memory read (memory drives the data)
- IDENT cycle but our level doesn't match
- DMA read data phase (memory drives, not us)
- We have not been explicitly granted by one of the 5 conditions
- **Power-up, reset, or any unknown state** (default = high-Z)

##### Central Module Layout

```
controller_bus.h          // Public API for handlers
controller_bus.c          // Implementation, state machine, PIO commands

bus_handlers.c            // IOX, IDENT, memory, DMA handlers (USE the API)
device_emulators.c        // Floppy, SMD, terminal, HDLC (USE the API)

(handlers NEVER touch GPIO or PIO directly for bus signals)
```

##### Public API (controller_bus.h)

```c
#ifndef CONTROLLER_BUS_H
#define CONTROLLER_BUS_H

#include <stdint.h>
#include <stdbool.h>

// === BD Bus Drive State (single source of truth) ===

typedef enum {
    BD_DRIVE_NONE = 0,              // Default - high-Z, NOT driving
    BD_DRIVE_IOX_READ,              // State 1
    BD_DRIVE_IDENT,                 // State 2
    BD_DRIVE_MEM_READ_RESPONSE,     // State 3
    BD_DRIVE_DMA_ADDRESS,           // State 4
    BD_DRIVE_DMA_WRITE_DATA,        // State 5
} bd_drive_state_t;

// === Central Registers (DMA-updated, read-only for handlers) ===

extern volatile uint32_t bus_address_latest;   // Last captured address from /BAPR
extern volatile uint32_t bus_data_latest;      // Last captured data from /BIOXE/BDAP/BDRY
extern volatile uint32_t bus_event_seq;        // Increments on each new event

// === BD Bus Drive Control (the ONLY way to drive BD) ===

// Acquire the BD bus and drive a 24-bit value.
// Returns true if acquired successfully, false if already held.
// Asserts /BD_OE_BUS LOW after the data is valid on the GPIOs.
bool bd_drive_begin(bd_drive_state_t reason, uint32_t value);

// Update the BD value while holding the bus.
// Must be called between bd_drive_begin and bd_drive_end.
void bd_drive_update(uint32_t value);

// Release the BD bus.
// De-asserts /BD_OE_BUS HIGH (high-Z) and clears state.
void bd_drive_end(void);

// Query current state (for debugging/asserts)
bd_drive_state_t bd_drive_get_state(void);

// === Control Signal API (centralized open-drain assertions) ===

// Bus Data Ready (we drive when responding to IOX/IDENT/MEM-read or DMA-write completion)
void bus_assert_bdry(void);
void bus_release_bdry(void);

// Bus Input (we assert during IOX read response or DMA write)
void bus_assert_binput(void);
void bus_release_binput(void);

// Bus Data Present (we assert during DMA cycles)
void bus_assert_bdap(void);
void bus_release_bdap(void);

// Bus Memory cycle (we assert during DMA cycles when accessing memory)
void bus_assert_bmem(void);
void bus_release_bmem(void);

// Bus Address Present (we pulse during DMA cycles)
void bus_pulse_bapr(void);              // Asserts ~50ns then releases

// Bus Request (we assert to request DMA grant)
void bus_assert_breq(void);
void bus_release_breq(void);

// === Daisy-Chain Pass-Through Control ===

void daisy_ident_passthrough_enable(void);    // Allow INIDENT -> OUTIDENT
void daisy_ident_passthrough_block(void);     // Block forwarding (we're capturing)
void daisy_grant_passthrough_enable(void);
void daisy_grant_passthrough_block(void);

// === Interrupt Output Control ===

void int_assert(int level);                   // 10, 11, 12, or 13
void int_release(int level);
uint8_t int_get_active_mask(void);            // Returns bits set for active levels

// === Bus Phase Tracking ===

typedef enum {
    PHASE_IDLE = 0,
    PHASE_IOX_READ_RESPOND,
    PHASE_IOX_WRITE_CAPTURE,
    PHASE_IDENT_RESPOND,
    PHASE_MEM_READ_RESPOND,
    PHASE_MEM_WRITE_CAPTURE,
    PHASE_DMA_REQUEST,
    PHASE_DMA_ADDR,
    PHASE_DMA_READ_WAIT,
    PHASE_DMA_WRITE_DRIVE,
} bus_phase_t;

extern volatile bus_phase_t bus_phase;

#endif // CONTROLLER_BUS_H
```

##### Implementation Sketch (controller_bus.c)

```c
#include "controller_bus.h"
#include "hardware/gpio.h"
#include "hardware/pio.h"
#include <assert.h>

// State variables
volatile bd_drive_state_t bd_drive_state = BD_DRIVE_NONE;
volatile bus_phase_t bus_phase = PHASE_IDLE;
volatile uint32_t bus_address_latest = 0;
volatile uint32_t bus_data_latest = 0;
volatile uint32_t bus_event_seq = 0;

// Internal interrupt mask
static uint8_t int_active_mask = 0;

// === BD Drive Implementation ===

bool bd_drive_begin(bd_drive_state_t reason, uint32_t value) {
    // Enforce: only one driver at a time
    if (bd_drive_state != BD_DRIVE_NONE) {
        // Already driving -- this is a bug, log it
        log_error("bd_drive_begin called while state = %d", bd_drive_state);
        return false;
    }
    
    // Enforce: reason must be valid
    assert(reason != BD_DRIVE_NONE);
    
    // Set state
    bd_drive_state = reason;
    
    // Drive value via PIO output SM
    pio_sm_put(pio1, SM_BD_DRIVE, BD_DRIVE_CMD(value));
    
    // /BD_OE_BUS asserted LOW by PIO state machine on the same command
    return true;
}

void bd_drive_update(uint32_t value) {
    assert(bd_drive_state != BD_DRIVE_NONE);
    pio_sm_put(pio1, SM_BD_DRIVE, BD_UPDATE_CMD(value));
}

void bd_drive_end(void) {
    if (bd_drive_state == BD_DRIVE_NONE) {
        // Not driving -- nothing to do
        return;
    }
    
    // Release BD bus
    pio_sm_put(pio1, SM_BD_DRIVE, BD_RELEASE_CMD);
    
    // Clear state
    bd_drive_state = BD_DRIVE_NONE;
}

bd_drive_state_t bd_drive_get_state(void) {
    return bd_drive_state;
}

// === Control Signal Implementation ===

void bus_assert_bdry(void)    { gpio_put(BDRY_DRIVE_PIN, 0); }    // Open-drain LOW
void bus_release_bdry(void)   { gpio_put(BDRY_DRIVE_PIN, 1); }    // Released HIGH

void bus_assert_binput(void)  { gpio_put(BINPUT_DRIVE_PIN, 0); }
void bus_release_binput(void) { gpio_put(BINPUT_DRIVE_PIN, 1); }

void bus_assert_bdap(void)    { gpio_put(BDAP_DRIVE_PIN, 0); }
void bus_release_bdap(void)   { gpio_put(BDAP_DRIVE_PIN, 1); }

void bus_assert_bmem(void)    { gpio_put(BMEM_DRIVE_PIN, 0); }
void bus_release_bmem(void)   { gpio_put(BMEM_DRIVE_PIN, 1); }

void bus_assert_breq(void)    { gpio_put(BREQ_DRIVE_PIN, 0); }
void bus_release_breq(void)   { gpio_put(BREQ_DRIVE_PIN, 1); }

void bus_pulse_bapr(void) {
    // Atomic pulse via PIO output SM (50 ns hold guaranteed)
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_PULSE_BAPR);
}

// === Daisy-Chain Implementation ===

void daisy_ident_passthrough_enable(void)  { gpio_put(OE_DAISY_IDENT_PIN, 0); }
void daisy_ident_passthrough_block(void)   { gpio_put(OE_DAISY_IDENT_PIN, 1); }

void daisy_grant_passthrough_enable(void)  { gpio_put(OE_DAISY_GRANT_PIN, 0); }
void daisy_grant_passthrough_block(void)   { gpio_put(OE_DAISY_GRANT_PIN, 1); }

// === Interrupt Output Implementation ===

void int_assert(int level) {
    assert(level >= 10 && level <= 13);
    int_active_mask |= (1 << (level - 10));
    update_int_outputs();
}

void int_release(int level) {
    assert(level >= 10 && level <= 13);
    int_active_mask &= ~(1 << (level - 10));
    update_int_outputs();
}

uint8_t int_get_active_mask(void) {
    return int_active_mask;
}

static void update_int_outputs(void) {
    // LATCHED drive (see DESIGN UPDATE banner): the 4-bit mask (bit0=/BINT10 ..
    // bit3=/BINT13) is written onto DBUS and captured into the 4th 74LVC574 by a
    // LE_INT strobe; the latch outputs drive /BINT 10..13 via 74LVC06 inverting open-drain (rev1 U13);
    // the latch outputs are only enabled once /OE_INT (GPIO40) is driven LOW at init.
    // (Shipping firmware: nd_bus_gpio_set_int() / int_latch_flush() in nd_bus_gpio.c.)
    dbus_put(int_active_mask & 0x0F);   // low nibble = the 4 levels
    gpio_put(LE_INT_PIN, 1);            // rising edge captures the mask
    gpio_put(LE_INT_PIN, 0);
    dbus_dir_in();                      // free the shared DBUS afterwards
}
```

##### Handler Code MUST Use the API

Every bus cycle handler must use `controller_bus.h` and never touch GPIOs/PIO directly for bus signals.

**WRONG** (bypasses the central API):
```c
void bad_iox_read_handler(uint32_t addr, uint32_t data) {
    // DON'T DO THIS -- bypasses safety checks
    gpio_put(BD_OE_BUS_PIN, 0);
    pio_sm_put(pio1, SM_BD_DRIVE, data);
    gpio_put(BDRY_DRIVE_PIN, 0);
    // ...
}
```

**RIGHT** (uses the API):
```c
void handle_iox_read(uint32_t addr) {
    int reg = decode_register(addr);
    if (reg < 0) return;  // Not for us
    
    uint32_t data = read_register(reg);
    
    // Wait for /BIOXE
    while (gpio_get(BIOXE_PIN)) tight_loop_contents();
    
    // Assert BINPUT (we are responding to a read)
    bus_assert_binput();
    
    // Wait for BINACK
    while (gpio_get(BINACK_PIN)) tight_loop_contents();
    
    // Now we can drive BD (state 1: BD_DRIVE_IOX_READ)
    if (!bd_drive_begin(BD_DRIVE_IOX_READ, data)) {
        log_error("bd_drive busy during IOX read");
        return;
    }
    
    // Assert BDRY
    bus_assert_bdry();
    
    // Wait for CPU to release /BIOXE
    while (!gpio_get(BIOXE_PIN)) tight_loop_contents();
    
    // Release everything via API
    bd_drive_end();
    bus_release_bdry();
    bus_release_binput();
}
```

##### Why This Matters

| Risk | Without API | With API |
|------|-------------|----------|
| Bus contention damaging CPU | High -- handlers can fight | Eliminated -- single drive state machine |
| Forgetting to release BD | Easy -- state lost | Caught by `bd_drive_get_state()` audit |
| Mixed up direction | Easy -- wrong PIO command | Single function with explicit reason |
| Multi-device contention | High -- floppy and SMD can race | Mediated through shared state |
| Power-up state | Undefined | API initializes to BD_DRIVE_NONE |
| Debugging | Hard -- spread across files | Easy -- single state variable |

##### Audit Checklist

Before merging any handler code:
- [ ] Does the handler call `bd_drive_begin()` with correct `reason` for the cycle type?
- [ ] Does the handler call `bd_drive_end()` exactly once for every `bd_drive_begin()`?
- [ ] Does the handler use `bus_assert_*` / `bus_release_*` for control signals (no direct GPIO)?
- [ ] Does the handler check `bd_drive_state == BD_DRIVE_NONE` before claiming the bus?
- [ ] Are all error paths (return early) accompanied by cleanup?

Add a runtime watchdog: if `bd_drive_state != BD_DRIVE_NONE` for more than 5 us, force release and log an error.

```c
void bus_drive_watchdog(void) {
    static uint64_t drive_start_us = 0;
    
    if (bd_drive_state != BD_DRIVE_NONE) {
        if (drive_start_us == 0) {
            drive_start_us = time_us_64();
        } else if (time_us_64() - drive_start_us > 5) {
            log_error("BD drive watchdog: state %d held > 5us, forcing release", bd_drive_state);
            bd_drive_end();
            drive_start_us = 0;
        }
    } else {
        drive_start_us = 0;
    }
}
```

This runs from a 1 us timer interrupt or in the main loop.

---

#### State Machine Architecture (Complete)

The full design uses **PIO state machines** for low-level bus operations and **CPU-side state machines** (running on Cortex-M33 cores) for high-level bus cycle protocol logic.

##### PIO State Machines (Hardware Layer)

**PIO0 -- Input/Capture (already designed above)**:

| SM | Role | Input |
|----|------|-------|
| PIO0.SM0 | BUS_CAPTURE -- main capture | /BAPR + IRQ4 |
| PIO0.SM1 | IOX_TRIGGER helper | /BIOXE -> IRQ4 |
| PIO0.SM2 | BDAP_TRIGGER helper | /BDAP -> IRQ4 |
| PIO0.SM3 | BDRY_TRIGGER helper | /BDRY -> IRQ4 |

Output: single tagged-event RX FIFO (drained by DMA into circular buffer in PSRAM).

**PIO1 -- Output/Drive**:

| SM | Role | Output |
|----|------|--------|
| PIO1.SM0 | BD_DRIVE -- drives 24 BD lines | BD 0-23 + /BD_OE |
| PIO1.SM1 | CTRL_DRIVE -- drives bus control signals | /BAPR, /BDRY, /BDAP, /BINPUT, /BMEM, /BREQ |
| PIO1.SM2 | INT_LATCH -- strobes the /BINT mask into the 4th 74LVC574 via LE_INT | /BINT 10..13 (latched, DESIGN UPDATE banner) |
| PIO1.SM3 | DAISY_CTRL -- controls daisy-chain bypass | /OE_DAISY_PASS |

Each output SM has its own TX FIFO. The CPU pushes commands to the appropriate FIFO.

##### BD_DRIVE State Machine (PIO1.SM0)

This SM is **always running**, waiting for commands from its TX FIFO. Each command tells it to drive specific data or release the bus.

**Command word format** (32 bits):

| Bits | Field | Meaning |
|------|-------|---------|
| 0-23 | DATA | 24-bit value to drive on BD |
| 24 | DRIVE | 1 = drive bus, 0 = release (high-Z) |
| 25-31 | Reserved | Future use |

**Behavior**:
1. Pull 32-bit command from TX FIFO (blocks if empty)
2. If DRIVE bit set:
   a. Set BD pindirs to OUTPUT (24 bits)
   b. Write DATA to BD pins
   c. Assert /BD_OE LOW (via 74LVT245 OE)
3. If DRIVE bit clear:
   a. De-assert /BD_OE HIGH (74LVT245 outputs go high-Z)
   b. Set BD pindirs to INPUT
4. Loop back to wait for next command

The CPU pushes "drive 0x123456" then later pushes "release" (drive bit = 0). The bus is held in the driven state between commands.

**Pseudocode** (PIO assembly conceptual):
```
loop:
    pull                ; wait for command
    out x, 1            ; extract DRIVE bit
    jmp !x release
    out pins, 24        ; write DATA to BD
    set sideset, 0      ; /BD_OE LOW
    jmp loop
release:
    set sideset, 1      ; /BD_OE HIGH
    set pindirs, 0      ; BD as input
    jmp loop
```

##### CTRL_DRIVE State Machine (PIO1.SM1)

Drives bus control signals individually via bitmask commands.

**Command word format** (32 bits):

| Bits | Field | Meaning |
|------|-------|---------|
| 0-7 | SET_MASK | Signals to assert (1 = drive LOW) |
| 8-15 | CLR_MASK | Signals to release (1 = let go HIGH) |
| 16-23 | Reserved | |

**Signal bit assignments** (within SET_MASK and CLR_MASK):

| Bit | Signal |
|-----|--------|
| 0 | /BAPR |
| 1 | /BMEM |
| 2 | /BDAP |
| 3 | /BDRY |
| 4 | /BINPUT |
| 5 | /BREQ |
| 6 | /BINACK (if we ever drive it -- normally CPU output) |
| 7 | Reserved |

**Behavior**:
1. Pull command word
2. For each bit in SET_MASK: drive corresponding signal LOW (assert)
3. For each bit in CLR_MASK: release corresponding signal (let pull-up bring HIGH)
4. Loop

This allows atomic multi-signal updates: e.g., assert /BAPR + /BMEM + /BINPUT in one command.

##### INT_LATCH State Machine (PIO1.SM2)

Drives the interrupt outputs based on a level mask, via the LE_INT latch (DESIGN
UPDATE banner) — the mask is placed on DBUS and captured into the 4th 74LVC574,
whose outputs drive /BINT 10..13. (Formerly "INT_DRIVE", four dedicated GPIO.)

**Command word format**:

| Bits | Field | Meaning |
|------|-------|---------|
| 0 | /BINT 10 enable | 1 = assert (LOW), 0 = release |
| 1 | /BINT 11 enable | |
| 2 | /BINT 12 enable | |
| 3 | /BINT 13 enable | (if used in future) |
| 4-31 | Reserved | |

**Behavior**: Pull command, drive the 4-bit mask onto DBUS, pulse LE_INT to capture it into the latch, release DBUS, loop.

This allows the controller to atomically assert/release multiple interrupt levels.

##### DAISY_CTRL State Machine (PIO1.SM3)

Controls the daisy-chain pass-through buffer (74LVC125 /OE).

**Command word format**:

| Bits | Meaning |
|------|---------|
| 0 | /OE_IDENT_PASS (1 = block pass-through, 0 = pass through) |
| 1 | /OE_GRANT_PASS (1 = block, 0 = pass through) |

When the controller wants to **capture** an INIDENT or INGRANT (because it has an interrupt or DMA request active), it pushes a command to block the pass-through. After the cycle, it pushes a command to re-enable pass-through.

---

#### CPU-Side Bus Cycle Handlers

The CPU runs **state machines** that consume events from the RX FIFO (filled by PIO0) and dispatch commands to the PIO1 output state machines.

These are software state machines, typically implemented as a main loop on **Core 0** (bus protocol handler), with **Core 1** running device emulation logic (floppy, SMD, terminal, HDLC).

##### Bus Cycle Identification

When an ADDR event arrives in the FIFO, the bus protocol handler reads the current state of /BMEM and /BINPUT (via direct GPIO read) to determine the cycle type:

| /BMEM | /BINPUT (at ADDR time) | Cycle Type |
|-------|------------------------|------------|
| HIGH (inactive) | -- | IOX cycle (CPU programmed I/O) |
| LOW (active) | HIGH (read) | Memory READ cycle (CPU reading memory) |
| LOW (active) | LOW (write) | Memory WRITE cycle (CPU writing memory) |

For IDENT cycles, the handler also checks /INIDENT state (which is the trigger).

##### Handler 1: IOX Read (CPU reads from us)

**Purpose**: CPU executes IOXT instruction reading from one of our device registers.

**State diagram**:

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> AddrReceived: ADDR event<br/>(/BMEM HIGH = IOX)
    AddrReceived --> NotOurAddr: address not ours
    NotOurAddr --> Idle
    AddrReceived --> WaitBIOXE: address matches
    WaitBIOXE --> AssertBINPUT: /BIOXE detected
    AssertBINPUT --> WaitBINACK: send drive /BINPUT
    WaitBINACK --> DriveBD: /BINACK detected
    DriveBD --> AssertBDRY: send drive BD=data
    AssertBDRY --> WaitRelease: send drive /BDRY
    WaitRelease --> ReleaseAll: /BIOXE released
    ReleaseAll --> Idle: send release BD, /BINPUT, /BDRY
```

**Pseudocode** (CPU-side):
```c
void handle_iox_read(uint32_t addr) {
    if (!is_our_register(addr)) return;
    
    // Wait for /BIOXE assertion (event from FIFO or GPIO poll)
    wait_for_signal(BIOXE_PIN, LOW);
    
    // Assert /BINPUT (signal "this is a read")
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_SET(BINPUT));
    
    // Wait for /BINACK from CPU
    wait_for_signal(BINACK_PIN, LOW);
    
    // Drive data on BD
    uint32_t data = read_emulated_register(addr);
    pio_sm_put(pio1, SM_BD_DRIVE, BD_DRIVE(data));
    
    // Assert /BDRY
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_SET(BDRY));
    
    // Wait for CPU to release /BIOXE
    wait_for_signal(BIOXE_PIN, HIGH);
    
    // Release everything
    pio_sm_put(pio1, SM_BD_DRIVE, BD_RELEASE);
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_CLR(BINPUT | BDRY));
}
```

##### Handler 2: IOX Write (CPU writes to us)

**Purpose**: CPU executes IOX instruction writing to one of our device registers.

**State diagram**:

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> AddrReceived: ADDR event
    AddrReceived --> WaitData: address matches
    WaitData --> ProcessWrite: DATA event<br/>(captured on /BIOXE)
    ProcessWrite --> AssertBDRY: store data in emulated register
    AssertBDRY --> WaitRelease: send drive /BDRY
    WaitRelease --> ReleaseAll: /BIOXE released
    ReleaseAll --> Idle: send release /BDRY
```

**Pseudocode**:
```c
void handle_iox_write(uint32_t addr) {
    if (!is_our_register(addr)) return;
    
    // Wait for DATA event (PIO captures BD on /BIOXE)
    uint32_t data = wait_data_event();
    
    // Store the write
    write_emulated_register(addr, data);
    
    // Assert /BDRY ("data accepted")
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_SET(BDRY));
    
    // Wait for CPU to release /BIOXE
    wait_for_signal(BIOXE_PIN, HIGH);
    
    // Release /BDRY
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_CLR(BDRY));
}
```

##### Handler 3: IDENT (interrupt identification)

**Purpose**: CPU executes IDENT PLxx instruction. Card responds with ident code if it has interrupt active on the specified level.

**State diagram**:

```mermaid
stateDiagram-v2
    [*] --> Idle
    Idle --> AddrReceived: ADDR event<br/>(IDENT cycle = /INIDENT triggered)
    AddrReceived --> CheckInterrupts: extract level from address
    CheckInterrupts --> NotForUs: no active interrupt on this level
    NotForUs --> Idle
    CheckInterrupts --> CaptureChain: have active interrupt
    CaptureChain --> DriveIdent: block daisy-chain pass-through
    DriveIdent --> AssertBDRY: send drive BD=ident_code
    AssertBDRY --> ResetInterrupt: send drive /BDRY
    ResetInterrupt --> WaitRelease: clear interrupt enable bit
    WaitRelease --> Cleanup: cycle complete
    Cleanup --> Idle: re-enable pass-through, release BD/BDRY
```

**Pseudocode**:
```c
void handle_ident(uint32_t addr) {
    int level = extract_int_level(addr);
    int device = find_device_with_interrupt(level);
    if (device < 0) {
        // Pass-through happens automatically via 74LVC125 hardware default
        return;
    }
    
    // Block hardware pass-through
    pio_sm_put(pio1, SM_DAISY_CTRL, DAISY_BLOCK_IDENT);
    
    // Drive ident code on BD
    uint32_t ident_code = devices[device].ident_code;
    pio_sm_put(pio1, SM_BD_DRIVE, BD_DRIVE(ident_code));
    
    // Assert /BDRY
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_SET(BDRY));
    
    // Reset device interrupt enable bit (per ND-100 spec)
    devices[device].int_enable = 0;
    
    // Wait for cycle release
    wait_for_signal(BAPR_PIN, HIGH);
    
    // Cleanup: release everything
    pio_sm_put(pio1, SM_BD_DRIVE, BD_RELEASE);
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_CLR(BDRY));
    pio_sm_put(pio1, SM_DAISY_CTRL, DAISY_PASS_IDENT);
}
```

##### Handler 4: Memory Read from CPU (CPU reads our emulated memory)

**Purpose**: CPU does a memory read at an address in our emulated memory range.

**Pseudocode**:
```c
void handle_mem_read_from_cpu(uint32_t addr) {
    if (!is_our_memory_range(addr)) return;
    
    // Look up data in emulated memory (SRAM or PSRAM)
    uint16_t data = emulated_memory[addr];
    
    // Wait for CPU to assert /BDAP (signaling "BD free for memory data")
    wait_for_signal(BDAP_PIN, LOW);
    
    // Drive data on BD 0-15
    pio_sm_put(pio1, SM_BD_DRIVE, BD_DRIVE(data));
    
    // Assert /BDRY (data valid)
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_SET(BDRY));
    
    // Wait for cycle release
    wait_for_signal(BMEM_PIN, HIGH);
    
    // Release
    pio_sm_put(pio1, SM_BD_DRIVE, BD_RELEASE);
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_CLR(BDRY));
}
```

##### Handler 5: Memory Write from CPU (CPU writes to our emulated memory)

**Purpose**: CPU does a memory write at an address in our emulated memory range.

**Pseudocode**:
```c
void handle_mem_write_from_cpu(uint32_t addr) {
    if (!is_our_memory_range(addr)) return;
    
    // Wait for DATA event (captured by PIO on /BDAP)
    uint16_t data = wait_data_event();
    
    // Store in emulated memory
    emulated_memory[addr] = data;
    
    // Assert /BDRY ("data accepted")
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_SET(BDRY));
    
    // Wait for cycle release
    wait_for_signal(BMEM_PIN, HIGH);
    
    // Release /BDRY
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_CLR(BDRY));
}
```

##### Handler 6: DMA Read from Real Memory (we initiate, read from CPU memory or another card)

**Purpose**: Our card needs to read data from real memory at a specific address.

**Pseudocode**:
```c
uint16_t dma_read(uint32_t mem_addr) {
    // Step 1: Request the bus
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_SET(BREQ));
    
    // Step 2: Wait for /INGRANT (with our /BREQ active at /BMEM leading edge)
    wait_for_signal(INGRANT_PIN, LOW);
    pio_sm_put(pio1, SM_DAISY_CTRL, DAISY_BLOCK_GRANT);
    
    // Step 3: Drive memory address on BD
    pio_sm_put(pio1, SM_BD_DRIVE, BD_DRIVE(mem_addr));
    
    // Step 4: Assert /BAPR (address strobe)
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_SET(BAPR));
    delay_ns(60);
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_CLR(BAPR));
    
    // Step 5: /BINPUT remains HIGH (= read direction)
    
    // Step 6: Release BD lines (memory will drive)
    pio_sm_put(pio1, SM_BD_DRIVE, BD_RELEASE);
    
    // Step 7: Assert /BDAP ("BD free for memory data")
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_SET(BDAP));
    
    // Step 8: Wait for memory's /BDRY response (DMA_DATA event from PIO)
    uint16_t data = wait_dma_read_event();
    
    // Step 9: Release everything
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_CLR(BDAP | BREQ));
    pio_sm_put(pio1, SM_DAISY_CTRL, DAISY_PASS_GRANT);
    
    return data;
}
```

##### Handler 7: DMA Write to Real Memory (we initiate, write to CPU memory or another card)

**Purpose**: Our card writes data to real memory at a specific address.

**Pseudocode**:
```c
void dma_write(uint32_t mem_addr, uint16_t data) {
    // Step 1: Request the bus
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_SET(BREQ));
    
    // Step 2: Wait for /INGRANT
    wait_for_signal(INGRANT_PIN, LOW);
    pio_sm_put(pio1, SM_DAISY_CTRL, DAISY_BLOCK_GRANT);
    
    // Step 3: Drive memory address + assert /BAPR + /BMEM + /BINPUT (write)
    pio_sm_put(pio1, SM_BD_DRIVE, BD_DRIVE(mem_addr));
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_SET(BAPR | BMEM | BINPUT));
    delay_ns(60);
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_CLR(BAPR));
    
    // Step 4: Drive data on BD
    pio_sm_put(pio1, SM_BD_DRIVE, BD_DRIVE(data));
    
    // Step 5: Assert /BDAP (data valid)
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_SET(BDAP));
    
    // Step 6: Wait for memory's /BDRY response
    wait_for_signal(BDRY_PIN, LOW);
    
    // Step 7: Release everything
    pio_sm_put(pio1, SM_BD_DRIVE, BD_RELEASE);
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_CLR(BAPR | BMEM | BINPUT | BDAP | BREQ));
    pio_sm_put(pio1, SM_DAISY_CTRL, DAISY_PASS_GRANT);
}
```

#### Top-Level Bus Protocol Handler (Main Loop)

The bus protocol handler runs on Core 0 in a tight loop, dispatching events from the RX FIFO:

```c
void bus_protocol_main_loop(void) {
    while (1) {
        // Read next event from FIFO (blocks until event arrives)
        uint32_t event = read_event_fifo();
        
        bool is_data = (event >> 24) & 1;
        uint32_t value = event & 0x00FFFFFF;
        
        if (!is_data) {
            // Address event -- dispatch based on cycle type
            uint32_t addr = value;
            
            // Read current state of cycle-type signals
            bool bmem = !gpio_get(BMEM_PIN);    // active LOW
            bool binput = !gpio_get(BINPUT_PIN);
            bool inident = !gpio_get(INIDENT_PIN);
            
            if (inident) {
                handle_ident(addr);
            } else if (bmem && !binput) {
                handle_mem_read_from_cpu(addr);
            } else if (bmem && binput) {
                handle_mem_write_from_cpu(addr);
            } else {
                // IOX cycle -- determine read or write later
                // (interface decides direction based on register type)
                handle_iox_cycle(addr);
            }
        } else {
            // Stale data event without preceding address?
            // Or DMA read response from our own DMA cycle?
            // Handled by DMA initiator code via wait_dma_read_event()
        }
    }
}
```

Core 1 runs the device emulation state machines (floppy, SMD, terminal, HDLC) which interact with the bus handler via shared memory and inter-core FIFOs.

#### Architecture Summary Diagram

```mermaid
flowchart TB
    subgraph BUS["ND-100 Bus"]
        direction LR
        BD["/BD 0-23"]
        CTL["/BAPR /BIOXE /BMEM /BDAP /BDRY /BINPUT"]
        INT["/BINT 10 11 12"]
        DMA["/BREQ /INGRANT /OUTGRANT /INIDENT /OUTIDENT"]
    end

    subgraph LS["Level Shifters (3.3V <-> 5V)"]
        TS["3x 74LVC245 (BD)<br/>74LVC14 (in)<br/>74LVC07 (out)<br/>74LVC125 (daisy)"]
    end

    subgraph PIO0["PIO0 - Capture"]
        SM00["SM0: BUS_CAPTURE<br/>(addr + data)"]
        SM01["SM1: IOX_TRIGGER"]
        SM02["SM2: BDAP_TRIGGER"]
        SM03["SM3: BDRY_TRIGGER"]
    end

    subgraph PIO1["PIO1 - Drive"]
        SM10["SM0: BD_DRIVE"]
        SM11["SM1: CTRL_DRIVE"]
        SM12["SM2: INT_LATCH (LE_INT)"]
        SM13["SM3: DAISY_CTRL"]
    end

    subgraph CPU["RP2350 Cores"]
        C0["Core 0:<br/>Bus Protocol Handler<br/>(IOX/IDENT/MEM/DMA)"]
        C1["Core 1:<br/>Device Emulation<br/>(floppy/SMD/term/HDLC)"]
        BUFFER["Circular event buffer<br/>(SRAM/PSRAM)"]
        DEVS["Emulated device state<br/>+ memory regions"]
    end

    BUS <--> LS
    LS <--> PIO0
    LS <--> PIO1
    SM00 -- "DMA" --> BUFFER
    SM01 -- "IRQ4" --> SM00
    SM02 -- "IRQ4" --> SM00
    SM03 -- "IRQ4" --> SM00
    BUFFER --> C0
    C0 -- "TX FIFO" --> SM10
    C0 -- "TX FIFO" --> SM11
    C0 -- "TX FIFO" --> SM12
    C0 -- "TX FIFO" --> SM13
    C0 <--> C1
    C1 <--> DEVS

    style BUS fill:#FFF3E0,stroke:#E65100,color:#E65100
    style LS fill:#E0F7FA,stroke:#00838F,color:#00838F
    style PIO0 fill:#E8F5E9,stroke:#2E7D32,color:#2E7D32
    style PIO1 fill:#F3E5F5,stroke:#7B1FA2,color:#7B1FA2
    style CPU fill:#E3F2FD,stroke:#0D47A1,color:#0D47A1
```

#### Why This Architecture Works

1. **Hardware (PIO) handles deterministic timing**: All time-critical bus capture and drive happens in PIO state machines with cycle-accurate timing.

2. **Software (CPU) handles protocol logic**: The CPU has plenty of time (microseconds) to make decisions and dispatch commands. No tight loops on individual GPIO pins.

3. **FIFOs decouple hardware from software**: PIO captures bus events into a FIFO. CPU drains it at its own pace. No race conditions.

4. **DMA decouples FIFO from CPU**: Hardware DMA continuously moves FIFO data into a circular buffer in PSRAM. CPU never directly polls the FIFO.

5. **Single-FIFO design simplifies dispatch**: Tagged events in one FIFO maintain bus cycle ordering and avoid multi-FIFO arbitration complexity.

6. **Two cores divide work cleanly**: Core 0 handles bus protocol, Core 1 handles device emulation. Inter-core communication via shared memory.

7. **All state machines are independent**: Each PIO SM has its own program and FIFO. Adding new functionality (e.g., new bus cycle type) means adding a new handler, not modifying existing ones.

#### LED Indicator Design

LEDs provide at-a-glance visual feedback without needing to attach to USB serial. The goal is **maximum visibility with minimum GPIO consumption**.

##### LED Categories

LEDs are divided into three classes based on how they are driven:

| Class | Driver | GPIO Cost |
|-------|--------|-----------|
| **Power indicators** | Direct from power rails | 0 |
| **Hardware-tapped indicators** | Tap from existing bus signals | 0 |
| **Software-controlled indicators** | Via 74HC595 shift register on SD SPI bus | 1 |

This scheme adds **15 LEDs while consuming only 1 GPIO pin**.

##### Class 1: Power Indicators (0 GPIO)

Wired directly to the power rails through current-limiting resistors.

| LED | Color | Indicates | Wiring |
|-----|-------|-----------|--------|
| PWR_5V | Green | +5V rail present | +5V -> 1K -> LED -> GND |
| PWR_3V3 | Green | +3.3V rail present | +3.3V -> 470R -> LED -> GND |

**Purpose**: Verify power supply integrity. If PWR_5V is dim or off, the bus connector or LDO has failed.

##### Class 2: Hardware-Tapped Indicators (0 GPIO)

Tapped from existing bus signals after the level shifters. The tap points add no electrical load and are visible only on signal assertion.

| LED | Color | Tap Point | Indicates |
|-----|-------|-----------|-----------|
| BINT10 | Amber | 74LVC07 output for /BINT 10 | We are asserting interrupt level 10 |
| BINT11 | Amber | 74LVC07 output for /BINT 11 | Interrupt level 11 active |
| BINT12 | Amber | 74LVC07 output for /BINT 12 | Interrupt level 12 active |
| BINT13 | Amber | 74LVC07 output for /BINT 13 | Interrupt level 13 active (HDLC) |
| BREQ | Yellow | 74LVC07 output for /BREQ | We are requesting the bus (DMA pending) |
| BD_DRIVE | Blue | 74LVT245 /OE_BUS | We are driving the BD bus (IOX response or DMA) |
| BAPR_RX | White | /BAPR after level shifter | Bus address strobe (ANY card driving BAPR) -- visible flicker = bus activity |
| BMCL | Red | /BMCL after level shifter | Bus master clear active (system reset) |

**Wiring example for active-LOW signal**:
```
  /BINT10 (after 74LVC07, active LOW = LED on)
       |
       +-- 1K -- LED -- +3.3V
```

When /BINT10 is HIGH (idle), no current flows, LED off.
When /BINT10 is LOW (asserted), current flows from +3.3V through LED through resistor to the open-drain output, LED on.

> **Critical**: Use **3.3V**-side signals (after level shifter), not 5V bus signals directly. Keeps current low and avoids loading the bus.

##### Class 3: Software-Controlled Indicators (1 GPIO via 74HC595)

A single **74HC595 8-bit shift register** drives 8 software LEDs. The 74HC595 shares the **SD card SPI bus** (SCK and MOSI) with a dedicated chip select pin.

```
  RP2350 SPI bus (shared with SD card):
    SCK   ──┬──> SD card
            └──> 74HC595 SCK
    MOSI  ──┬──> SD card MOSI
            └──> 74HC595 SER
    /SD_CS  ──> SD card /CS
    /LED_CS ──> 74HC595 /SS (latch enable)

  74HC595 outputs Q0-Q7 ──> 8x LEDs
```

| LED | Color | Q-pin | Indicates |
|-----|-------|-------|-----------|
| HEARTBEAT | Green | Q0 | 1 Hz blink -- firmware alive |
| FW_ERROR | Red | Q1 | Firmware fault / assertion failure |
| FLOPPY_ACT | Blue | Q2 | Floppy emulator active (read/write) |
| SMD_ACT | Blue | Q3 | SMD disk emulator active |
| TERM_ACT | Blue | Q4 | Terminal emulator active (data received/sent) |
| HDLC_ACT | Blue | Q5 | HDLC emulator active |
| SD_ACT | Yellow | Q6 | SD card read/write in progress |
| USB_CONN | Cyan | Q7 | USB host connected |

**Update**: The CPU shifts an 8-bit byte to the 74HC595 via SPI (~1 us at 25 MHz). LEDs update once per main loop iteration, more than fast enough for visual feedback.

##### Total LED Count

| Class | Count | GPIO Cost |
|-------|-------|-----------|
| Power | 2 | 0 |
| Hardware-tapped | 8 | 0 |
| Software-controlled (74HC595) | 8 | 1 |
| **Total** | **18 LEDs** | **1 GPIO + 1 shift register chip** |

##### LED Layout on PCB

Suggest grouping LEDs visually on the PCB edge or top-side for easy viewing:

```
  +-------------------------------------------+
  |                                           |
  |  PWR  HEARTBEAT  FW_ERR    FLOPPY  SMD    |   <- Top row: status
  |   *      *         *         *      *     |
  |                                           |
  |  TERM  HDLC  SD_ACT  USB_CONN             |   <- Top row continued: devices
  |   *     *      *        *                 |
  |                                           |
  |  BINT10 BINT11 BINT12 BINT13              |   <- Mid row: interrupts
  |    *      *      *      *                 |
  |                                           |
  |  BREQ  BD_DRIVE  BAPR_RX  BMCL            |   <- Mid row: bus activity
  |   *       *        *        *             |
  |                                           |
  |  PWR_5V  PWR_3V3                          |   <- Bottom row: power
  |    *       *                              |
  |                                           |
  +-------------------------------------------+
```

##### Cost and Component Addition

| Item | Quantity | Cost |
|------|----------|------|
| 0805 LEDs (assorted colors) | 18 | ~$1.50 |
| 1K current-limiting resistors (0805) | 18 | ~$0.20 |
| 74HC595 shift register (SOIC-16) | 1 | ~$0.30 |
| **Total LED system** | | **~$2.00** |

##### Software API

Simple LED update function on the CPU side:

```c
typedef enum {
    LED_HEARTBEAT  = 0,
    LED_FW_ERROR   = 1,
    LED_FLOPPY_ACT = 2,
    LED_SMD_ACT    = 3,
    LED_TERM_ACT   = 4,
    LED_HDLC_ACT   = 5,
    LED_SD_ACT     = 6,
    LED_USB_CONN   = 7,
} led_id_t;

static volatile uint8_t led_state = 0;

void led_set(led_id_t led, bool on) {
    if (on) led_state |= (1u << led);
    else    led_state &= ~(1u << led);
    led_update_hw();  // Shift to 74HC595
}

void led_update_hw(void) {
    gpio_put(LED_CS_PIN, 0);            // Latch low
    spi_write_blocking(SPI0, &led_state, 1);
    gpio_put(LED_CS_PIN, 1);            // Latch high to update outputs
}
```

The `led_update_hw()` is called whenever a state changes, or on a 10-100 Hz timer for periodic updates (heartbeat blink).

##### Heartbeat LED Pattern

The HEARTBEAT LED uses a distinctive pattern to show MCU health:

| Pattern | Meaning |
|---------|---------|
| Off | MCU not running |
| 1 Hz blink | Normal operation |
| 4 Hz blink | High bus activity |
| Solid on | Stuck (no main loop iteration) |
| 0.25 Hz blink | Initialization in progress |

##### Debugging Workflow

With LEDs available:

1. **Power up**: PWR_5V, PWR_3V3 should be solid green
2. **MCU boot**: HEARTBEAT starts at 0.25 Hz, then 1 Hz when ready
3. **USB connect**: USB_CONN turns on
4. **CPU activity on bus**: BAPR_RX flickers
5. **IOX to our card**: Brief BD_DRIVE flash
6. **Floppy access**: FLOPPY_ACT blinks while servicing
7. **Interrupt assertion**: BINT* LED stays on until IDENT serviced
8. **DMA cycle**: BREQ flashes briefly, then BD_DRIVE during data
9. **Error**: FW_ERROR turns red, USB serial has details

USB serial gives the **detail** (logs, debug prints, register dumps), while LEDs give the **at-a-glance state**.

---

#### Software Architecture: Central Registers with DMA

The recommended firmware architecture is:

1. **PIO state machines**: Pure capture only -- no decision logic. Simply read bus state on triggers and push to FIFO.
2. **DMA**: Always running, continuously transfers FIFO entries to **central registers** in SRAM.
3. **Central registers**: Two volatile globals updated by DMA: `bus_address_latest` and `bus_data_latest`.
4. **C code**: Polls (or is woken by IRQ) when central registers update. Makes all decisions. Controls outputs via PIO output SMs and direct GPIOs.

This architecture is simple, robust, and gives the C code full control over the bus protocol without trying to encode complex logic in PIO.

##### Central Register Layout

```c
// Updated by DMA from PIO RX FIFO
volatile uint32_t bus_address_latest;   // Latest captured address (from /BAPR)
volatile uint32_t bus_data_latest;      // Latest captured data (from /BIOXE/BDAP/BDRY)
volatile uint32_t bus_event_seq;        // Increments on each new event (for change detection)

// Driven by software, controls output stage
volatile bool boutident_enable;         // Controls 74LVC125 daisy-chain pass-through
volatile bool boutgrant_enable;         // Controls 74LVC125 grant pass-through
volatile uint32_t bd_output_value;      // Latest value driven on BD bus (when active)
volatile bool bd_output_enable;         // Controls /BD_OE_BUS
```

##### DMA Configuration

A single DMA channel continuously drains the BUS_CAPTURE PIO RX FIFO into a circular buffer or directly into the central registers.

```c
// DMA channel setup (RP2350 SDK style)
dma_channel_config c = dma_channel_get_default_config(dma_chan);
channel_config_set_read_increment(&c, false);    // Always read from FIFO
channel_config_set_write_increment(&c, false);   // Always write to same address
channel_config_set_dreq(&c, pio_get_dreq(pio0, sm_capture, false));
channel_config_set_transfer_data_size(&c, DMA_SIZE_32);

dma_channel_configure(
    dma_chan, &c,
    &bus_address_latest,                          // dest = central register
    &pio0->rxf[sm_capture],                       // src = PIO RX FIFO
    UINT32_MAX,                                   // transfer count = infinite
    true                                          // start immediately
);
```

The DMA continuously transfers each FIFO push into `bus_address_latest`. Whenever PIO captures, the central register updates within ~30 ns.

For separating address vs data updates, use two DMA channels with two FIFOs (or use the tag bit in the captured word and let software dispatch).

##### IDENT Handling with Central Registers

Now the IDENT flow becomes very clean:

```c
void main_loop_ident_handler(void) {
    static uint32_t last_seq = 0;
    
    while (1) {
        // Check if a new bus event occurred
        if (bus_event_seq == last_seq) continue;
        last_seq = bus_event_seq;
        
        // Read latest bus address (always up to date via DMA)
        uint32_t addr = bus_address_latest;
        
        // Decode bus cycle type from current GPIO state
        bool bmem_active = !gpio_get(BMEM_PIN);
        bool inident_active = !gpio_get(INIDENT_PIN);
        
        if (!bmem_active && !inident_active) {
            // Normal IOX cycle (handle elsewhere)
            handle_iox_cycle(addr);
        } else if (bmem_active) {
            // Memory cycle (handle elsewhere)
            handle_memory_cycle(addr);
        } else if (inident_active || is_ident_cycle(addr)) {
            // IDENT cycle
            handle_ident_central(addr);
        }
    }
}

void handle_ident_central(uint32_t addr) {
    int level = extract_int_level(addr);
    int device = find_device_with_interrupt(level);
    
    if (device < 0) {
        // === Case A/B: Not for us, forward ===
        // Enable 74LVC125 buffer to forward BINIDENT -> BOUTIDENT
        gpio_put(OE_DAISY_PASS_PIN, 0);     // /OE LOW = buffer enabled = forward
        boutident_enable = true;
        
        // The 74LVC125 buffer now mirrors BINIDENT to BOUTIDENT
        // Next card will see INIDENT and process it
        // We don't need to do anything else
        return;
    }
    
    // === Match: We respond ===
    // Disable forwarding (block BINIDENT from reaching BOUTIDENT)
    gpio_put(OE_DAISY_PASS_PIN, 1);     // /OE HIGH = buffer disabled = blocked
    boutident_enable = false;
    
    // Drive ident code on BD bus
    uint32_t ident_code = devices[device].ident_code;
    pio_sm_put(pio1, SM_BD_DRIVE, BD_DRIVE_CMD(ident_code));
    bd_output_value = ident_code;
    bd_output_enable = true;
    
    // Assert BDRY
    gpio_put(BDRY_DRIVE_PIN, 0);         // 74LVC07 input LOW = BDRY pulled LOW on bus
    
    // Wait for CPU to release BINIDENT (poll the input pin)
    while (gpio_get(INIDENT_PIN) == 0) {
        // BINIDENT still LOW (active)
        tight_loop_contents();
    }
    
    // BINIDENT released -- release BD bus and BDRY
    pio_sm_put(pio1, SM_BD_DRIVE, BD_RELEASE_CMD);
    bd_output_enable = false;
    gpio_put(BDRY_DRIVE_PIN, 1);         // 74LVC07 input HIGH = BDRY released
    
    // Restore default forwarding state
    gpio_put(OE_DAISY_PASS_PIN, 0);     // Re-enable pass-through for next cycle
    boutident_enable = true;
    
    // Mark device as serviced
    devices[device].int_active = false;
    update_active_levels_mask();
}
```

##### Key Architecture Points

1. **PIO does ONE thing**: capture bus state on triggers and push to FIFO
2. **DMA does ONE thing**: continuously copy FIFO to central registers
3. **C code does decisions**: reads central registers, decides, drives outputs
4. **Direct GPIO for fast control**: Some signals (like /OE_DAISY_PASS, /BDRY drive) are controlled directly by GPIO writes from C code, not via PIO commands. This is faster than queuing PIO commands.

##### Timing Analysis (Central Register Architecture)

| Step | Time | Cumulative |
|------|------|-----------|
| /BAPR asserted on bus | 0 ns | 0 ns |
| Level shifter (74LVC14) | 5 ns | 5 ns |
| PIO sync + capture | 21 ns | 26 ns |
| DMA transfer FIFO -> central register | 30 ns | 56 ns |
| C code polls and detects update | 50-200 ns | 106-256 ns |
| C decodes cycle type and level | 50 ns | 156-306 ns |
| **Forwarding case (no match)**: | | |
| C writes /OE_DAISY_PASS = LOW | 20 ns | 176-326 ns |
| 74LVC125 buffer enables, INIDENT propagates | 5 ns | 181-331 ns |
| **Forwarding total** | **~200-330 ns** | -- |
| **Capture case (match)**: | | |
| C writes BD output value via PIO | 50 ns | 206-356 ns |
| C asserts /BDRY drive | 20 ns | 226-376 ns |
| Bus sees response | 5 ns | 231-381 ns |
| **Capture total** | **~230-380 ns** | -- |

Both forwarding and capture complete in **under 400 ns**, well within the 8 us bus cycle limit.

##### Why This Architecture is Better

| Aspect | PIO-managed (previous design) | Central register + C (this design) |
|--------|-------------------------------|------------------------------------|
| PIO complexity | High (multiple SMs, sideset, IRQs) | Low (capture only) |
| C code complexity | Medium (commands to PIO) | Low (direct decisions) |
| Decision flexibility | Limited (PIO can only do simple ops) | Unlimited (full C code logic) |
| Multi-device support | Hard (PIO can't easily look up tables) | Easy (C code does lookups) |
| Debugging | Harder (PIO state hidden) | Easier (visible C variables) |
| Modification | Requires PIO reflash | Just edit C code |
| Total response time | ~50-100 ns (PIO direct) | ~200-400 ns (C dispatch) |
| Within 8 us budget? | Yes (huge margin) | Yes (huge margin) |

The C-driven architecture is much cleaner and the timing margin is more than sufficient.

##### Direct GPIO vs PIO Output for Control Signals

For very fast control signals, **direct GPIO writes** from C code are sometimes faster than queuing PIO commands:

| Signal | Method | Latency |
|--------|--------|---------|
| /OE_DAISY_PASS (forward enable) | Direct GPIO | ~5 ns |
| /BDRY drive (open-drain) | Direct GPIO | ~5 ns |
| /BREQ drive | Direct GPIO | ~5 ns |
| /BINT 10..13 | LE_INT latch strobe (DBUS mask) | ~5 ns strobe |
| BD bus 24-bit drive | PIO output SM | ~50 ns |
| Coordinated multi-signal (BAPR + BMEM + BINPUT for DMA) | PIO output SM | ~50 ns |

Direct GPIO is fine for single-signal updates. PIO output SMs are needed when you need atomic multi-signal updates or to drive 24 bits at once.

---

#### IDENT Cycle Reality Check: It's Just a Bus Cycle

Re-reading the ND-100 manual carefully, the 100 ns "be ready" window is a **design target**, not a hard deadline. The IDENT cycle is a normal bus cycle bounded by the **8 us total cycle limit**, and the bus is fully **asynchronous** -- it waits for signals to settle.

What actually matters:

| Constraint | Value | Hard? |
|------------|-------|-------|
| Total bus cycle (BAPR to BDRY release) | 8000 ns | **Hard** -- BCU timeout |
| BAPR address hold | 50 ns | **Hard** -- need hardware latch (PIO is fast enough) |
| BAPR -> "interface ready to forward or capture" | ~100 ns | **Soft** -- target, not enforced |
| INIDENT propagation through chain | varies | **Soft** -- limited only by total cycle time |

The 100 ns figure is the manufacturer's expected response time. Bus cycles can take longer if needed -- the BCU only fails on the 8 us timeout.

**Practical implication**: We can do IDENT decision and forwarding in software within **a few hundred ns**, and the system will work. With a typical 5-10 cards in the chain, even 500 ns per card sums to 2.5-5 us -- well under the 8 us budget.

#### IDENT State Machine Design (Block-First Approach)

The cleanest design uses **block-first** pass-through control: by default forward, but immediately block when /BAPR asserts so we have time to decide. Software then either:
- Releases the block (no match, signal continues to OUTIDENT)
- Keeps the block and drives the response (match)

This eliminates the race condition where INIDENT might arrive before software has decided.

##### Sequence Diagram (BLOCK-FIRST IDENT)

```mermaid
sequenceDiagram
    participant CPU as ND-100 CPU
    participant BUS as NORD-100 Bus
    participant PIO as PIO State Machines
    participant SW as Pi Pico Software
    participant DEV as Emulated Device

    Note over CPU,BUS: IDENT PLxx instruction starts
    CPU->>BUS: BD 0-5 = level (e.g. 12)
    CPU->>BUS: /BAPR asserted

    BUS->>PIO: PIO sees /BAPR LOW
    Note right of PIO: ~14 ns
    PIO->>PIO: Block pass-through<br/>(/OE_DAISY_PASS = HIGH)
    PIO->>PIO: Read BD 0-5 (level)
    PIO->>SW: Push event to FIFO

    Note over SW: ~200-500 ns dispatch
    SW->>SW: Check active interrupts<br/>vs requested level

    alt Level matches our active interrupt
        SW->>PIO: Send "drive ident code" command
        SW->>PIO: Send "assert BDRY" command
        Note right of PIO: ~50 ns
        PIO->>BUS: Drive BD 0-23 = ident_code
        PIO->>BUS: /BDRY asserted
        BUS->>CPU: CPU strobes BD into A reg
        CPU->>BUS: /INIDENT released
        BUS->>PIO: PIO sees /INIDENT HIGH
        PIO->>BUS: Release BD lines (high-Z)
        PIO->>BUS: /BDRY released
        SW->>DEV: Mark interrupt as serviced
    else No match - forward
        SW->>PIO: Send "release block" command
        Note right of PIO: ~30 ns
        PIO->>PIO: /OE_DAISY_PASS = LOW
        Note over BUS: INIDENT now propagates<br/>via 74LVC125 to OUTIDENT
        Note over BUS: Next card processes INIDENT
        Note over CPU: Eventually some card responds<br/>or CPU times out
    end
```

##### PIO State Machine Architecture for IDENT

We use **two PIO state machines** dedicated to IDENT handling, plus the existing BUS_CAPTURE for general address capture:

**SM A: IDENT_BLOCKER** -- detects /BAPR and blocks pass-through immediately

```pio
.program ident_blocker
.side_set 1     ; sideset pin = /OE_DAISY_PASS

.wrap_target
    ; Idle state: pass-through ENABLED (sideset 0 = LOW = OE active)
    wait 0 pin BAPR_PIN side 1    ; on BAPR LOW: BLOCK immediately (sideset 1 = HIGH = OE disabled)
    in pins, 6          side 1    ; read BD 0-5 (level)
    push                side 1    ; push level event to FIFO
    pull                side 1    ; wait for software command (still blocking)
    out x, 1            side 1    ; bit 0: 0 = release, 1 = keep blocking
    jmp x-- keep        side 1
    nop                 side 0    ; release block (forward enabled)
    jmp wait_release    side 0
keep:
    ; Stay blocked while we're driving the response
wait_release:
    wait 1 pin BAPR_PIN side 0    ; wait for BAPR release, restore default
.wrap
```

Time from BAPR active to block engaged: **~14-21 ns**. The pass-through is blocked before INIDENT even arrives at our card.

**SM B: IDENT_RESPONDER** -- when armed, drives ident code response on INIDENT

```pio
.program ident_responder
.side_set 1     ; sideset pin = /BDRY drive

.wrap_target
    ; Wait for software to arm us with an ident code
    pull                side 1    ; pull ident code (24 bits), BDRY released
    
    ; OSR now contains the 24-bit ident code
    
    ; Set BD pin directions to OUTPUT (24 bits)
    mov x, osr          side 1    ; save ident code in X
    mov osr, ~null      side 1    ; load 0xFFFFFFFF
    out pindirs, 24     side 1    ; pin dirs = output for BD
    
    ; Restore ident code and wait for INIDENT
    mov osr, x          side 1
    wait 0 pin INIDENT_PIN side 1
    
    ; INIDENT active -- drive ident code, assert BDRY
    out pins, 24        side 0    ; drive BD with ident code, BDRY LOW
    
    ; Wait for INIDENT release
    wait 1 pin INIDENT_PIN side 0
    
    ; Release BD lines and BDRY
    mov osr, null       side 1    ; BDRY released
    out pindirs, 24     side 1    ; pin dirs back to input
.wrap
```

Time from INIDENT to BD driven: **~14-21 ns**.

##### Software Coordination

The software (Core 0 main loop) coordinates the two SMs:

```c
void handle_ident_event(uint32_t level_event) {
    // Event came from IDENT_BLOCKER SM (already blocking pass-through)
    int level = level_event & 0x3F;
    int device = find_device_with_interrupt(level);
    
    if (device < 0) {
        // No match -- release the block, INIDENT will forward to next card
        pio_sm_put(pio_ident, SM_IDENT_BLOCKER, 0);  // bit 0 = 0 = release
        return;
    }
    
    // Match -- arm the responder with our ident code
    uint32_t ident_code = devices[device].ident_code;
    pio_sm_put(pio_ident, SM_IDENT_RESPONDER, ident_code);
    
    // Tell blocker to KEEP blocking (we're capturing)
    pio_sm_put(pio_ident, SM_IDENT_BLOCKER, 1);  // bit 0 = 1 = keep blocking
    
    // Mark device as serviced
    devices[device].int_active = false;
    
    // The IDENT_RESPONDER SM handles the rest automatically:
    // - Waits for INIDENT
    // - Drives BD + BDRY
    // - Releases on INIDENT release
}
```

##### Total Timing Budget

| Step | Time | Cumulative |
|------|------|-----------|
| /BAPR asserted on bus | 0 ns | 0 ns |
| Level shifter (74LVC14) | 5 ns | 5 ns |
| PIO sync + IDENT_BLOCKER detects, blocks, captures | 21 ns | 26 ns |
| FIFO -> DMA -> circular buffer -> CPU | 100 ns | 126 ns |
| CPU dispatch handler | 100 ns | 226 ns |
| CPU decode level, check active interrupts | 50 ns | 276 ns |
| CPU push command to PIO (release or arm responder) | 20 ns | 296 ns |
| **Decision complete** | | **~300 ns** |
| (CPU asserts INIDENT some time later, e.g., 500 ns after BAPR) | -- | -- |
| IDENT_RESPONDER detects INIDENT | 21 ns | -- |
| IDENT_RESPONDER drives BD + BDRY | 14 ns | -- |
| Total response time after INIDENT: | **~35 ns** | -- |

**Total IDENT cycle time** (BAPR to BDRY assertion): typically **600-800 ns** including the CPU's BAPR-to-INIDENT delay. Well under the 8 us limit (10x margin).

##### What If Software is Slow?

If software takes longer than expected (say 1-2 us), the only consequence is that INIDENT propagation is delayed by that amount. The CPU is patient and waits. The total cycle stays under 8 us with margin.

There is **no hard deadline** for our software response, only the soft 8 us total cycle limit. We have ample headroom.

##### Forwarding Speed Analysis (Cases A and B)

**Case A: No active interrupts**

Software flow:
1. ADDR event arrives
2. Check `active_levels_mask == 0` -> true
3. Send "release block" command to PIO
4. Done

Time: ~200-300 ns

**Case B: Active interrupts but level mismatch**

Software flow:
1. ADDR event arrives
2. Check `(active_levels_mask >> level) & 1` -> false
3. Send "release block" command to PIO
4. Done

Time: ~200-300 ns

**In both cases, forwarding takes ~200-300 ns**. With a 5-card chain, total propagation is ~1.5 us. Total IDENT cycle: ~2 us. Well under 8 us.

##### Hardware Required

| Chip | Purpose | Quantity |
|------|---------|----------|
| 74LVC14 | Schmitt-trigger inverter for BAPR conditioning | 1 (shared) |
| 74LVC125 | Daisy-chain pass-through buffer (already in design) | 1 |
| 74LVC07 | Open-drain BDRY drive (already in design) | 1 (shared) |
| **No CPLD, no comparator, no extra chips** | | |

The IDENT handling fits entirely within the existing hardware design. Just two PIO state machines and some software.

##### Summary

By recognizing that IDENT is a normal 8 us bus cycle (not a hard 100 ns deadline), we can implement IDENT entirely in PIO + software:

- **No CPLD needed**
- **No extra hardware comparator needed**
- **2 PIO state machines** (IDENT_BLOCKER + IDENT_RESPONDER) handle the timing
- **Block-first** approach eliminates race conditions
- **Software has 200-500 ns** to decide, well within the cycle budget
- **Total IDENT cycle**: ~600-800 ns typical, ~2 us with chain propagation
- **8 us limit**: Comfortable 4-13x margin

This design works for V1 (last card) and V2 (middle of chain) without modification. The block-first PIO approach handles both cases identically.

#### IDENT Timing Solutions Without CPLD

The 100 ns IDENT decision window is the tightest constraint. The CPLD approach (Option B in critical analysis) is reliable but adds a programmable chip. Two alternative approaches avoid the CPLD entirely.

##### Solution A: "Last Card on Bus" (V1, Simplest)

**Core idea**: If the controller card is **physically the last card** in the daisy chain, there is no card downstream that needs INIDENT to pass through. The 100 ns window becomes irrelevant because there is nothing to forward to.

**Constraints**:
- Card MUST occupy the lowest-priority slot (last in the chain)
- No I/O cards may be installed in slots after ours
- /OUTIDENT and /OUTGRANT can be left unconnected (or driven HIGH for safety)

**Behavior**:

Since we're the last card:
- /INIDENT arrives at our card from the previous slot (or directly from CPU if we're slot 1 and only)
- We have **all the time we need** to decide whether to respond
- If we have an active interrupt on the queried level, we respond with our ident code
- If we don't, we simply do nothing -- there's no next card to forward to
- The CPU sees no /BDRY response and the IDENT instruction returns "no device" (or whatever the CPU does for an unmatched IDENT)

**Software flow**:
```c
void handle_ident_last_card(uint32_t addr) {
    int level = extract_int_level(addr);

    // No timing pressure -- we have microseconds
    int device = find_device_with_interrupt(level);
    if (device < 0) {
        // Not for us -- do nothing, no forwarding needed (we're last)
        return;
    }

    // Drive ident code response
    pio_sm_put(pio1, SM_BD_DRIVE, BD_DRIVE(devices[device].ident_code));
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_SET(BDRY));

    // Reset device interrupt
    devices[device].int_active = false;

    // Wait for cycle release
    wait_for_signal(BAPR_PIN, HIGH);

    // Cleanup
    pio_sm_put(pio1, SM_BD_DRIVE, BD_RELEASE);
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_CLR(BDRY));
}
```

**Bonus**: The same simplification applies to **INGRANT/OUTGRANT**. As the last card, we don't need fast pass-through for DMA grants either. Software handles everything.

**Hardware impact**:

| Component | Action |
|-----------|--------|
| 74LVC125 daisy-chain bypass | Still install for future, but functionally optional |
| /OUTIDENT pin | Can be left unconnected or wired to nothing |
| /OUTGRANT pin | Same |
| CPLD | **Not needed** |

> **V1 design rule**: The card MUST be physically installed as the last card in the bus chain. Document this in the user manual. PCB silkscreen warning: "Install in highest-numbered slot only".

**Pros**:
- **Eliminates the 100 ns timing problem entirely**
- No CPLD, no fast comparator
- Simpler firmware (no preemption needed)
- Cheaper BOM

**Cons**:
- Card cannot be in middle of chain
- Other cards must be in lower-numbered (higher-priority) slots
- For a single-card system, this is no constraint at all

**Recommendation**: Use this for V1. It's the simplest viable design.

##### Solution B: SPI-Loaded Comparator (V2, No CPLD)

If V2 needs to support middle-of-chain operation, a discrete-logic comparator can do it without a CPLD.

**Core idea**: Pre-load an "active levels mask" into a hardware register via SPI. When /BAPR asserts, hardware compares the BD level against the mask and blocks the pass-through if there's a match.

**Components**:

| Chip | Function |
|------|----------|
| 74HC595 | 8-bit shift register -- holds the "active levels" bitmask, loaded via SPI from MCU |
| 74LVC151 (or 74HC151) | 8-input multiplexer -- selects one bit from the mask based on BD level |
| 74LVC02 (or 74HC02) | NOR gate -- combines /BAPR + /BMEM_HIGH + match output to drive block signal |
| 74LVC125 | Daisy-chain bypass buffer (already in design) |

**Wiring**:

```
  CPU SPI bus (shared with SD card and LEDs):
    SCK   --> 74HC595 SCK (clock in active levels mask)
    MOSI  --> 74HC595 SER (mask data)
    /CS_LEVELS  --> 74HC595 /SS

  74HC595 outputs Q0-Q3 = active levels (Q0=level 10, Q1=11, Q2=12, Q3=13)
    Q0-Q3 (and Q4-Q7 unused) --> 74LVC151 inputs D0-D7

  Bus side (level bits from BD lines):
    /BD 0 --> level shifter --> 74LVC151 select A (S0)
    /BD 1 --> level shifter --> 74LVC151 select B (S1)
    /BD 2 --> level shifter --> 74LVC151 select C (S2)

  74LVC151 output Y = "we have an interrupt active on this level"

  Combinational logic (74LVC02 NOR or similar):
    block_signal = Y AND (/BAPR low) AND (/BMEM high) AND (/INIDENT incoming)

  block_signal --> /OE_IDENT_PASS on 74LVC125
```

**Encoding note**: The BD level bits encode 10, 11, 12, 13. The lower 2 bits give 10, 11, 00, 01 -- not contiguous. Software must load the 74HC595 mask with the same encoding so the multiplexer selects correctly. The MCU is responsible for writing the right pattern.

Or simpler: use only BD 0-1 (lower 2 bits of level) and a 4-input mux instead of 8-input. The MCU pre-encodes the mask appropriately.

**Timing**:

| Stage | Time |
|-------|------|
| Level shifter (74LVC) | 3-5 ns |
| 74LVC151 mux propagation | 3-7 ns |
| 74LVC02 gate | 3-5 ns |
| 74LVC125 buffer disable | 3-5 ns |
| **Total** | **~12-22 ns** |

Well within the 100 ns window with massive margin.

**Pros**:
- No CPLD
- Discrete logic chips, all common 74xx parts
- Predictable, fully combinational
- Programmable via SPI (can update mask dynamically)

**Cons**:
- 3-4 extra chips
- BD 0-2 must be tapped before the level shifters (or after, if 5V tolerant)
- More PCB routing

**Cost**: ~$1.50 in chips + passives.

##### Solution C: PIO Fast Path (V2 alternative, no extra chips)

Use one PIO state machine per interrupt level (4 SMs total) to watch /BAPR, read the level, compare, and block the chain in <60 ns.

**Cost**: 4 PIO state machines (we have 12 total, plenty available).

**Pros**:
- No external hardware
- Fully software-defined
- Can be updated firmware-side

**Cons**:
- Uses 4 PIO state machines just for IDENT
- Per-SM compare against fixed Y register -- limited flexibility
- Borderline timing (60 ns of 100 ns budget)

**Recommendation**: Solution A (last card) for V1, Solution B (SPI comparator) for V2 if middle-of-chain needed.

##### Decision Matrix

| Solution | V1 viable? | V2 viable? | Cost | Complexity | Timing margin |
|----------|-----------|------------|------|------------|---------------|
| A: Last card simplification | ✓ | ✗ (only last) | $0 | Lowest | Unlimited |
| B: SPI comparator | ✓ | ✓ | ~$1.50 | Medium | 5-8x |
| C: PIO fast path | ✓ | ✓ | $0 | Medium | 1.5-2x |
| D: CPLD (original) | ✓ | ✓ | ~$3-5 | Medium | 10-20x |

**For V1**: Solution A. Simplest, cheapest, fastest to build.

**For V2**: Solution B (discrete logic) or Solution C (PIO) if middle-of-chain is needed. Avoid CPLD unless future flexibility is required.

##### V1 Final Recommendation

Use **Solution A: Last Card on Bus** for the first version. Update the design accordingly:

1. **PCB silkscreen**: "Install in last/highest slot of bus chain"
2. **/OUTIDENT and /OUTGRANT outputs**: Wire them but they have no functional effect (no card downstream)
3. **74LVC125 daisy-chain buffer**: Still install (V2 ready), default to pass-through enabled via pull-down
4. **Firmware**: Implement IDENT handler without time pressure
5. **No CPLD, no comparator** -- save the chip count and complexity for V1

This makes the design **fully buildable with V1 firmware** while leaving the hardware ready for V2 enhancements.

#### Critical Design Analysis -- Priorities and Timing

> ⚠️ **SUPERSEDED (do not act on the CPLD conclusion below).** This section treats the
> **100 ns IDENT window as a hard deadline** and concludes a **CPLD is required**. That
> premise is WRONG and was overturned by **"### IDENT Cycle Reality Check: It's Just a Bus
> Cycle"** (above) and **"### IDENT Timing Solutions Without CPLD"**: the ND-100 bus is
> asynchronous and the only HARD limit is the **8 µs total cycle** (BCU timeout); the 100 ns
> figure is a soft manufacturer target, not enforced. **There is no CPLD in the design.**
> Kept for reasoning history only. See README open issue #1. Text below is the stale analysis.

This section analyzes the design against the explicit priorities for the controller card and identifies critical issues that need resolution before PCB.

##### Priority 1: IOX Read/Write + Interrupt Signaling + IDENT Response

**Sub-goal 1a: IOX Read/Write -- VIABLE** ✓

The CPU-side handlers (Handler 1 IOX Read, Handler 2 IOX Write) are correct. Total time:
- IOX Read: ~255 ns from BAPR to bus release
- IOX Write: ~200 ns
- Bus limit: 8000 ns
- Margin: 30x+

The path is: PIO captures address (~40 ns) -> CPU dispatches handler (~200-500 ns of software) -> PIO drives response. Well within budget.

**Sub-goal 1b: Interrupt assertion -- VIABLE** ✓

Asserting /BINT 10..13 via the LE_INT latch (write the 4-bit mask on DBUS, pulse LE_INT to capture it into the 4th 74LVC574) is straightforward. The controller asserts the interrupt line whenever an emulated device needs attention. This is asynchronous and not time-critical.

**Sub-goal 1c: IDENT response -- ⚠ CRITICAL TIMING ISSUE**

The 100 ns IDENT decision window is the **tightest constraint** in the entire design. Let me critically analyze if our software-based response can meet it.

**The problem**:

When the CPU executes IDENT PLxx, the bus protocol is:
1. CPU drives interrupt level on BD lines
2. CPU asserts /BAPR
3. CPU asserts /INIDENT (after a brief delay)
4. **Within 100 ns**, every card in the daisy chain must either:
   - **Capture** /INIDENT (block pass-through to OUTIDENT) and prepare to respond
   - **Pass through** /INIDENT to OUTIDENT for the next card

**Path analysis (current design)**:

```
0 ns    /BAPR asserted on bus
~5 ns   Level shifter propagation
~12 ns  PIO sync delay
~20 ns  PIO0.SM0 ADDR_CAPTURE reads BD into FIFO
~25 ns  Event written to FIFO
~25 ns  DMA sees FIFO has data, copies to PSRAM circular buffer
~50 ns  Core 0 polling sees new event in buffer
~100 ns Core 0 dispatches IDENT handler
~150 ns Core 0 reads interrupt active mask, compares with level
~200 ns Core 0 decides: capture or pass
~250 ns Core 0 sends DAISY_BLOCK command to PIO1
~270 ns PIO1 receives command, asserts /OE_DAISY_PASS HIGH
~280 ns 74LVC125 buffer goes high-Z, OUTIDENT released
```

**This is ~280 ns total** -- nearly 3x the 100 ns budget.

**The hardware default pass-through (74LVC125 with pull-down on /OE) means /INIDENT is ALREADY passing to OUTIDENT before our CPU has even decided.** By the time our CPU reacts, the next card has already received INIDENT and may have responded.

**This is a critical flaw in the current design.**

**Solution Options**:

###### Option A: Pre-armed Hardware Block

When the CPU detects that one of our emulated devices has an interrupt active, it **pre-blocks** the daisy-chain pass-through immediately. The 74LVC125 /OE goes HIGH, breaking the chain. Then when IDENT arrives, we capture it (we're already blocking).

**Drawback**: While our interrupt is active, we **block all downstream cards** from getting their interrupts identified. This violates the daisy-chain priority scheme -- our card effectively becomes the highest priority for ALL levels we have active, blocking other devices.

**Mitigation**: Only block for the level we have active. Use 4 separate /OE control bits, one per level (10, 11, 12, 13). But then we need 4 daisy-chain bypass channels (4 x 74LVC125 = 1 chip with 4 channels).

Actually no -- the daisy chain is one signal /INIDENT, not per-level. The level is on the BD lines during the IDENT cycle. We can't do per-level blocking with separate buffers because there's only one INIDENT signal.

**Better mitigation**: Hardware comparator (next option).

###### Option B: Hardware Comparator (RECOMMENDED)

Add a small comparator chip that:
1. Reads the interrupt level from BD 0-3 (or 0-5)
2. Compares against a CPU-controlled "active levels" register
3. If match AND /BAPR asserted AND /INIDENT asserted -> block pass-through
4. If no match -> allow pass-through

This is **combinational logic** -- no software involved. Response time: ~5-10 ns.

**Required hardware**:

| Chip | Function |
|------|----------|
| 74LVC373 | Latch the BD lines on /BAPR (4-bit level) |
| 74LVC85 (or 74LVC688) | 4-bit magnitude comparator OR equality comparator |
| 74HC595 (or GPIO directly) | CPU-controlled "active levels" register (4 bits) |
| 74LVC02 NOR gate | Combine signals: /BAPR_LATCHED AND match AND /INIDENT |

OR a simpler approach: use a small **CPLD (ATF1502 or Lattice MachXO2)** to implement all this logic in one chip. The CPLD can be programmed with the comparator + latch + glue logic.

**CPLD approach is cleanest**: 1 chip, ~5 ns response, fully programmable.

###### Option C: PIO Fast Path (Marginal)

Dedicate a PIO state machine to do nothing but watch /BAPR + /INIDENT and immediately compare BD level against a pre-loaded mask. PIO can do this in ~50-70 ns.

Pseudocode:
```pio
.program ident_fast
.wrap_target
    wait 0 pin BAPR_PIN     ; ~14 ns sync
    in pins, 4              ; read BD 0-3 (level), 7 ns
    mov x, isr              ; ~7 ns
    jmp x!=y skip           ; compare with Y (preloaded mask), 7 ns
    set pins, 1             ; assert OE_BLOCK, 7 ns -- TOTAL ~42 ns
skip:
.wrap
```

**Total: ~42 ns** -- fits within 100 ns window with margin.

But: PIO can only compare against a single Y register value. We can't easily implement a "match any of these levels" check. If we have interrupts on multiple levels, this gets complex.

**Workaround**: Use one PIO SM per level (4 SMs for levels 10/11/12/13). Each SM watches for its specific level and blocks the chain if matched. This works but uses 4 PIO state machines just for IDENT.

###### RECOMMENDED SOLUTION

**Option B (Hardware Comparator via small CPLD)** is the cleanest and most reliable solution. The CPLD:
- Has guaranteed timing (~5 ns)
- Doesn't consume PIO state machines
- Doesn't require CPU intervention
- Automatically handles multi-level interrupt cases
- Programmable for future enhancements

**CPLD configuration**:
- Inputs: BD 0-5 (interrupt level), /BAPR, /INIDENT, /BMEM (to distinguish IDENT from MEM cycle), 4-bit "active levels" register from MCU
- Outputs: /OE_DAISY_PASS (drives 74LVC125), IDENT_HIT_FLAG (notifies MCU)
- Logic: when /BAPR asserts AND /BMEM is HIGH (= IDENT cycle, not memory) AND BD level matches one of active levels -> block pass-through and raise IDENT_HIT_FLAG

The MCU updates the "active levels" register whenever it asserts/clears an interrupt. The CPLD handles the rest.

**Cost**: 1 CPLD chip (~$3-5), some passives. Saves PIO state machines, eliminates timing risk.

##### Priority 2: Controller-Initiated DMA Read/Write -- VIABLE ✓

The DMA handlers (Handler 6 dma_read, Handler 7 dma_write) are designed correctly. Critical analysis:

**Timing**:
- BREQ assertion -> INGRANT: ~200 ns (depends on BCU and other DMA traffic)
- Drive address + BAPR: ~80 ns
- Wait for memory response (BDRY): ~200-500 ns (memory dependent)
- Capture data (read) or write completion: ~80 ns
- Release: ~30 ns
- **Total per word: ~600-900 ns**
- **Throughput: ~1.1-1.7 MB/s**

**Sufficient for**:
- Floppy (~50 KB/s) ✓ massive margin
- HDLC (~64-512 Kbit/s) ✓ ample margin
- Slow HDD (~500 KB/s) ✓ adequate margin
- Fast SMD (~3 MB/s sustained) ⚠ marginal -- may need optimization

**Optimizations for SMD**:
- Burst mode: queue multiple DMA cycles back-to-back
- Pipeline: start next BREQ while processing current word
- DMA controller in RP2350 can pipeline FIFO transfers

**Verdict**: Priority 2 is achievable. SMD might need software pipelining but the hardware path is correct.

##### Priority 3 (Low): Memory Emulation -- DEFERRED ✗

The current design includes memory emulation (Handler 4, Handler 5) but this is **low priority**. Critical analysis suggests this should be **deferred or removed**:

**Issues**:

1. **Address space conflict risk**: Our emulated memory must not overlap real memory. The user must ensure SINTRAN configuration excludes our region. Wrong configuration = system crash.

2. **PSRAM latency**: ~100-200 ns to fetch from PSRAM eats into the bus cycle budget. Internal SRAM is fast but limited to 520 KB.

3. **Coherency**: Our memory is separate from real memory. No cache coherency.

4. **Test difficulty**: Hard to validate without affecting real memory regions.

5. **Use case unclear**: What memory would we emulate? Boot ROM? Extension memory bank? The user has not specified.

**Recommendation**: **Remove memory emulation from initial design**. Keep the bus signals available (we already capture /BMEM and /BDAP) so it can be added in firmware later if needed. The hardware doesn't change. Just don't write the handler.

This simplifies the firmware and reduces risk for Priority 1 and 2 work.

##### Priority 4 (CRITICAL): Bus Phase Tracking and Multi-Device Coordination

The user explicitly requires that the controller can emulate **multiple devices simultaneously** (e.g., a floppy AND a terminal AND HDLC on one card). The bus interface is shared -- only one device can drive the bus at a time.

**The risk**: Two device emulators try to drive the bus at the same time. Result: bus contention, possibly damaging the CPU 74F241 outputs or our 74LVT245 drivers.

**Mitigation**: Explicit phase tracking with mutual exclusion.

###### Bus Phase State Machine

Core 0 maintains a single global variable `bus_phase` that tracks the current phase of the bus interface. All device emulators must check this variable and queue their requests if the bus is busy.

**Phase enumeration**:

```c
typedef enum {
    PHASE_IDLE = 0,             // No bus activity, ready for next event

    // CPU-initiated cycles (we are passive responder)
    PHASE_IOX_ADDR_RECEIVED,    // CPU asserted BAPR for IOX, decoded address
    PHASE_IOX_READ_RESPOND,     // We are driving BD + BINPUT for IOX read
    PHASE_IOX_WRITE_CAPTURE,    // Waiting for IOX write data (BIOXE)
    PHASE_IDENT_RESPOND,        // Driving ident code on BD + BDRY
    PHASE_MEM_READ_RESPOND,     // Driving memory data (memory emulation)
    PHASE_MEM_WRITE_CAPTURE,    // Capturing memory write data

    // Controller-initiated cycles (we are bus master)
    PHASE_DMA_REQUEST,          // BREQ asserted, waiting for INGRANT
    PHASE_DMA_ADDR,             // Driving address on BD
    PHASE_DMA_READ_WAIT,        // Waiting for memory response
    PHASE_DMA_WRITE_DRIVE,      // Driving data to memory
} bus_phase_t;

volatile bus_phase_t bus_phase = PHASE_IDLE;
```

###### Device Emulator Coordination

Each emulated device runs its own state machine on Core 1. When a device wants to do a bus operation (e.g., DMA transfer), it submits a request to a **bus operation queue**:

```c
typedef struct {
    uint8_t op_type;        // OP_DMA_READ, OP_DMA_WRITE, OP_INT_ASSERT, etc.
    uint8_t device_id;      // Which emulated device
    uint32_t address;       // Memory address (for DMA)
    uint16_t data;          // Data (for DMA write)
    uint16_t* result;       // Where to store result (for DMA read)
    sem_t* completion_sem;  // Signal when done
} bus_op_request_t;

queue_t bus_op_queue;       // FIFO queue between cores
```

Core 0 processes requests one at a time:

```c
void core0_main_loop(void) {
    while (1) {
        // Priority 1: Handle any pending CPU-initiated cycles
        if (event_fifo_has_data()) {
            handle_cpu_cycle();
            continue;
        }

        // Priority 2: Handle controller-initiated requests from Core 1
        if (bus_phase == PHASE_IDLE && queue_has_request(&bus_op_queue)) {
            bus_op_request_t req;
            queue_pop(&bus_op_queue, &req);
            handle_controller_op(&req);
        }
    }
}
```

###### Mutual Exclusion Rules

1. **Only Core 0 manipulates `bus_phase`** -- single writer, no locks needed
2. **Only Core 0 sends commands to PIO1 output state machines** -- no contention
3. **Core 1 NEVER touches the bus directly** -- only submits requests via queue
4. **CPU-initiated cycles (priority 1) preempt controller requests (priority 2)** -- if a CPU IOX cycle starts while we have a queued DMA, the IOX cycle runs first

###### CPU vs Controller Conflict Resolution

**Scenario**: We are about to start a DMA cycle (PHASE_DMA_REQUEST) when the CPU starts an IOX cycle to one of our registers.

**Resolution**:
- The BCU handles bus arbitration. Even if we asserted BREQ, the CPU might get the bus first if it had priority.
- We will receive an ADDR event (CPU's IOX) before INGRANT is granted.
- Our handler must process the IOX cycle, complete it, then resume waiting for INGRANT.
- The bus phase should track this:

```c
void handle_event() {
    bus_phase_t saved_phase = bus_phase;
    if (saved_phase == PHASE_DMA_REQUEST) {
        // We were waiting for INGRANT, but CPU is doing IOX to us
        // Process IOX first, then resume DMA wait
        bus_phase = PHASE_IOX_ADDR_RECEIVED;
        handle_iox_cycle();
        bus_phase = PHASE_DMA_REQUEST;
    } else {
        bus_phase = PHASE_IOX_ADDR_RECEIVED;
        handle_iox_cycle();
        bus_phase = PHASE_IDLE;
    }
}
```

**Important**: The BREQ assertion remains active across the IOX cycle. After the IOX completes, we continue waiting for INGRANT.

###### Multi-Device Example: Floppy DMA + Terminal IOX

Scenario: Emulated floppy is doing a 256-word DMA transfer, emulated terminal needs to respond to a status read IOX from the CPU.

```
Time     Event                              bus_phase
-------- ---------------------------------- ----------------
   0 ns  Floppy queues DMA request          PHASE_IDLE
  10 ns  Core 0 picks up request            PHASE_DMA_REQUEST
  20 ns  PIO asserts /BREQ                  PHASE_DMA_REQUEST
        (waiting for INGRANT)
 100 ns  CPU asserts /BAPR for IOX read     PHASE_DMA_REQUEST
 140 ns  Core 0 receives ADDR event         PHASE_DMA_REQUEST
        Decodes: terminal status register    
 145 ns  Save state, switch to IOX handling  PHASE_IOX_READ_RESPOND
 150 ns  /BIOXE asserted by CPU              PHASE_IOX_READ_RESPOND
 160 ns  Send drive /BINPUT                  PHASE_IOX_READ_RESPOND
 200 ns  /BINACK asserted by CPU             PHASE_IOX_READ_RESPOND
 210 ns  Send drive BD = terminal status     PHASE_IOX_READ_RESPOND
 220 ns  Send drive /BDRY                    PHASE_IOX_READ_RESPOND
 250 ns  CPU strobes data, releases /BIOXE   PHASE_IOX_READ_RESPOND
 260 ns  Release BD, /BINPUT, /BDRY          PHASE_DMA_REQUEST
        (resume DMA wait)                    
 300 ns  /INGRANT arrives                   PHASE_DMA_ADDR
 310 ns  Drive memory address                PHASE_DMA_ADDR
 ...     (continue DMA cycle)
```

The /BREQ remains asserted throughout the IOX interruption -- the BCU sees it and continues the grant process.

###### Critical Rule: PIO State Machine Locking

Only **one** PIO output state machine can be driving the BD bus at a time. The bus phase variable enforces this by serializing all bus drive operations through Core 0's main loop.

If a device emulator on Core 1 wants to drive the bus directly (bypassing the queue), **this must be forbidden**. Code review and runtime assertions should catch any attempt.

###### Multi-Device Interrupt Coordination

Each emulated device has its own `interrupt_active` flag and `interrupt_level`. When a device asserts an interrupt:

```c
void emulated_device_assert_interrupt(int device_id, int level) {
    devices[device_id].int_active = true;
    devices[device_id].int_level = level;

    // Update active levels mask
    int mask = 0;
    for (int i = 0; i < NUM_DEVICES; i++) {
        if (devices[i].int_active) {
            mask |= (1 << devices[i].int_level);
        }
    }
    update_active_levels_register(mask);  // Send to CPLD or PIO

    // Latch the BINT mask via the INT_LATCH PIO SM (mask -> DBUS -> LE_INT strobe)
    pio_sm_put(pio1, SM_INT_LATCH, mask);
}
```

When the CPU does IDENT and we respond, the device's interrupt is reset:

```c
void handle_ident(int level) {
    // Find which device has interrupt on this level (round-robin if multiple)
    int device = find_device_with_interrupt(level);
    if (device < 0) return;

    // Drive ident code
    pio_sm_put(pio1, SM_BD_DRIVE, BD_DRIVE(devices[device].ident_code));
    pio_sm_put(pio1, SM_CTRL_DRIVE, CTRL_SET(BDRY));

    // Reset device interrupt
    devices[device].int_active = false;
    update_active_levels_mask();
}
```

This handles the case where multiple emulated devices share the same interrupt level (e.g., two terminals on level 12). Round-robin or fixed-priority arbitration determines which one responds first.

#### Critical Issues Summary

> ⚠️ **SUPERSEDED row: "IDENT 100 ns timing / Add CPLD".** The 100 ns window is a SOFT
> target, not a hard deadline (see "IDENT Cycle Reality Check" above), so **no CPLD is
> needed or present**. The rest of this table still stands. README open issue #1.

| Issue | Severity | Solution |
|-------|----------|----------|
| ~~**IDENT 100 ns timing**~~ | ~~**CRITICAL**~~ | ~~Add CPLD comparator (Option B)~~ **SUPERSEDED: soft target, no CPLD (see banner)** |
| Bus phase race conditions | High | Single bus_phase variable on Core 0, mutual exclusion |
| Multi-device contention | High | Bus operation queue, single drive path through Core 0 |
| Memory emulation complexity | Medium | Defer to phase 2, remove from initial design |
| DMA SMD throughput | Medium | Software pipelining, may be acceptable as-is |
| Bus contention damage risk | Critical | All output drivers default disabled (pull resistors), single PIO drive path |

#### Updated Architecture Recommendation

**For initial board (Phase 1)**:
1. ~~**Add a CPLD** (ATF1502 or similar) for IDENT fast-path comparator. This is the only way to reliably meet the 100 ns IDENT window.~~ **SUPERSEDED — NO CPLD.** The 100 ns window is a soft target, not a hard deadline; IDENT is a normal 8 µs bus cycle handled entirely in PIO + software (see "IDENT Cycle Reality Check" and "IDENT Timing Solutions Without CPLD"). README open issue #1.
2. **Implement Priority 1 (IOX + interrupts + IDENT)** — IDENT in PIO + software, no CPLD
3. **Implement Priority 2 (controller DMA)** with software pipelining for SMD throughput
4. **Defer memory emulation** -- hardware supports it, firmware doesn't implement initially
5. **Implement bus phase tracking** with operation queue for multi-device coordination

**For Phase 2 (after validation)**:
- Add memory emulation if needed
- Optimize DMA pipelining for higher throughput
- Add additional device emulations

---
