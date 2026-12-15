# Tang Nano 20K rig

The bring-up rig: an ND-120 in a Tang Nano 20K wired to the Olimex module with 33 wires
(`docs/design/nd120_tang20k_rig.cst` and `.v`; wire list in nd-120 `Verilog/fpga/tang-nano-20k/rig/wiredef.json`;
wiring helper: the RetroWire repo). Nothing is wired on hardware yet.

## Emulated latch layer + simPico — validating the real-pin firmware in Verilog

**Status: PLAN + a pin-locked top SKELETON (updated 2026-07-27). No Verilog
compiled.** The full-fidelity RTL deliverables below are *intent*, to land in the
**nd-120** repo beside the CPU they wrap — **only after coordination** with whoever
is bug-fixing the CPU core (another agent owns that repo right now; do not touch
it). What now exists in NDModulE is the **physical seam**: the dupont wiring map,
the Gowin pin-lock, and a Tang **top skeleton** whose ports match that pin-lock
one-for-one, with the ND-120 CPU still stubbed (`TODO(cpu)`). See §6. Everything
here is a design note in NDModulE. Assumptions are marked **[ASSUMPTION]**; facts
read from the tree are cited.

**The rig's physical seam (in `docs/design/`, generated from the rig-wiring map):**
- `nd120_tang20k_rig.cst` — Gowin pin-lock: the 32 bus signals + `clk`/`rst_n`
  bound to real Tang balls (`LVCMOS33`), signal↔ball↔Pico-GPIO in each comment.
- `nd120_tang20k_rig.v` — Tang **top skeleton**: the emulated 574/245 latch layer
  (input-slice `/OE_IN`→`io_dbus`, output-latch `LE_OUT`, `/BD_OE_BUS`), ports
  matching the `.cst`. ND-120 CPU + bus **stubbed** behind `TODO(cpu)`;
  `LE_OUT` edge polarity is the open `TODO(hw)`.
- `TANG-RIG.md (was nd120_tang20k_rig-BUILD.md)` — Gowin project setup, device string, bring-up order.

---

## 1. The problem this solves

The `card` firmware (the real product) never drives the ND bus directly. It drives
the **board glue** — three 74LVC574 input latches, three 74LVC574 output latches,
the two 74LVT16245B BD drivers, the 74AHCT125 daisy buffer, the MOSFET open-drain drivers — over an
**8-bit shared DBUS** plus latch/enable control lines. The 24-bit ND bus only
exists on the *far* side of that glue. See the definitive pin map
[`src/hal/rp2350-card/nd_bus_pins.h`](../src/hal/rp2350-card/nd_bus_pins.h) and
[`PIO-BUS-ENGINE.md (was PHASE-E-PIO-BACKEND.md)`](PIO-BUS-ENGINE.md).

That glue is **load-bearing, timing-sensitive logic that has zero test coverage
today.** Phase E validates everything *above* the `sample()`/`drive()` seam with no
pins; the moment real pins turn on, the latch chunking (3× 8-bit loads via
`LE_OUT_0/1/2`, 3× reads via `/OE_IN_0/1/2`, `/BD_OE_BUS` arbitration) is exercised
for the first time — against real 5 V hardware wired to a real ND-100. That is the
worst possible place to first discover a latch-sequencing bug.

**The idea (Ronny):** put a *model* of that latch layer in Verilog, on top of the
ND-100 bus interface, and let the Pico talk to the model. The Pico thinks it is
driving its own board. We get the latch behaviour under test, and — because the
model presents the shared 8-bit interface, not the raw 24-bit bus — we also
**save physical pins** between the Pico and whatever runs the model.

Two ways to run the model, cheap-to-expensive:

- **simPico (Tier 1, pure simulation):** the real firmware pin logic co-simulated
  inside Verilator against the latch model + CPU RTL. No hardware at all.
- **Tang Nano 20K rig (Tier 2, hardware):** the real Pico wired over dupont to a
  Tang Nano 20K whose fabric runs the *same* latch model + CPU. Proves real edges
  and real pin electricals, still no ND-100.

---

## 2. The validation fidelity ladder

One firmware pin protocol, four fidelities. Each tier catches a different class of
bug; none replaces the one below it.

```
 Tier 0  host tests          transaction seam, no pin protocol       HAVE — 9 green
         (test/host/)         proves decode/dispatch/device/DMA logic

 Tier 1  simPico (Verilog)   real nd_bus_gpio.c pin logic ─┐
         [NEW — no HW]        via DPI-C  ───────────────────┤
                              → emulated latch layer         ├─ ND-100 CPU RTL
                              → 24-bit ND bus  ──────────────┘
                              proves the LATCH SEQUENCING + bus protocol,
                              cycle-accurate, in a simulator, against the real CPU

 Tier 2  Tang Nano 20K rig   real Pico ─ dupont ─ Tang( latch model + CPU RTL )
         [NEW — HW, no ND]    proves real edges, real 3.3V pin electricals,
                              real chunk timing.  Clocked SLOW (see rig HAL notes)

 Tier 3  real ND-100         real Pico + real 74LVC574 board + real backplane
         [future]            the only tier with 5V, level shifters, the actual CPU
```

**What each new tier is worth**

- Tier 1 turns "the latch layer works" from *hope* into a **repeatable regression
  in CI-style simulation**, driven by the exact `.c` that ships. A latch-order or
  `/BD_OE_BUS` arbitration bug fails here, on a laptop, with a waveform — not on
  the bench.
- Tier 2 adds the one thing simulation cannot: real wires, real 3.3 V push-pull
  contention, real (slow-clocked) chunk sequencing. The existing `rig` HAL already
  targets this tier and already says the latch function is meant to live in Tang
  fabric — this plan is the missing *specification* of that fabric.

---

## 3. Deliverable A — the emulated latch layer (Verilog, nd-120 repo)

A synthesizable Verilog module (call it `nd_pico_latch_shim` **[ASSUMPTION: name]**)
that is **electrically the PCB glue**. Two faces:

**Pico face** — exactly the signals in `nd_bus_pins.h`, same polarities:

| Pico signal(s) | Emulated part | Behaviour to model |
|---|---|---|
| `DBUS[7:0]` (GPIO12-19) | shared 8-bit latch bus | bidirectional; source depends on OE/LE below |
| `/OE_IN_0..2` (GPIO26-28) | 3× 74LVC574 input latch /OE | gate one 8-bit slice of the *captured* 24-bit bus onto DBUS |
| `LE_OUT_0..2` (GPIO29-31) | 3× 74LVC574 output latch LE | latch DBUS into one 8-bit slice of the outbound 24-bit word (edge polarity is **TODO(hw)** — see Phase E open Q2) |
| `/BD_OE_BUS` (GPIO32) | 74LVT16245B (U4, U5) OE | when asserted, drive the latched 24-bit word onto the ND bus |
| trigger sniffs `/BAPR /BIOXE /BDAP /BDRY` (GPIO20-23) | 74LVC14 buffers | present the (active-low) bus triggers to the Pico's atomic 12-bit read window |
| slow sniffs `BMEM/BINACK/BMCL/BINPUT/INGRANT/INIDENT` (GPIO33-38) | direct buffers | mirror the corresponding ND bus lines |
| INT drives `BINT10-13`, control `BAPR/BDRY/BINPUT/BDAP/BREQ_OUT` | MOSFETs Q1–Q9 (control through the U12 inverter, BINT from the U16 latch) | drive-low-to-assert onto the ND bus |
| daisy `/OE_DAISY_GRANT//IDENT` (GPIO46-47) | 74AHCT125 (U14) | pass-through when LOW; break the chain when HIGH |

**ND-bus face** — the 24-bit `BD[23:0]` + the ND-100 control lines, wired to the
existing CPU/bus RTL exactly where the real card's connector would attach.

**The point of the shim:** the Pico multiplexes a 24-bit bus through 8 wires + a
handful of latch/enable strobes. The shim de-multiplexes it. So Pico↔model needs
~32 signals (the trimmed rig count — `rig-tang/bus_hal.c` verifies 34 usable Tang
header IOs, exactly 32 after trimming), not 24+control raw. **[ASSUMPTION]** the
same 32-signal map is what the shim exposes; confirm against the final pin map.

**Fidelity knob.** Tier 1 wants the shim *cycle-accurate* (real 574 setup/enable
semantics) so the C latch sequencing is genuinely tested. Propagation-delay
accuracy (7 ns edges) is a Tier 2/hardware concern and explicitly **not** modelled
in the shim — the rig HAL already records that timing is proven on the PCB, not in
sim/rig.

---

## 4. Deliverable B — simPico (Verilog Pico stand-in, nd-120 repo)

Goal: run Tier 1 with **no second source of truth**. The Pico's bus behaviour is
already written, once, in `src/bus/nd_bus_gpio.c` (+ later the PIO SMs). simPico
must *reuse that C*, not re-implement it in Verilog — re-implementation would drift
from the firmware and prove nothing.

Two implementation options, in preference order:

### 4.1 [RECOMMENDED] DPI-C co-simulation of the real gpio backend

Follow the pattern the device cores already use: the same `.c` that ships is linked
into Verilator and driven by the RTL clock. (CLAUDE.md / the write-once rule: the
NDDeviceCore `.c` already compiles into the ND-120 Verilator sim behind
`nd_bus_hal.h`.) simPico applies the identical idea one layer out:

- A thin **gpio seam** so `nd_bus_gpio.c` reads/writes pins through function
  pointers instead of the SDK's `gpio_get`/`gpio_put` directly. On firmware this
  binds to the SDK; under Verilator it binds to **DPI-C** functions that read/write
  the shim's Pico-face nets. **This seam does not exist yet — it is the main new C
  work** (analogous to `test/host/shim/` standing in for `hardware/sync.h`).
- A small Verilog wrapper that on each clock calls the DPI export so the C decides
  the next pin state, exactly as it would on silicon.

Result: the real firmware pin logic drives the real CPU RTL through the real latch
model, in one Verilator process. This is the true equivalent of Tier 0's "same .c
on the host" — now "same .c in the simulator, at pin level."

**Cost / risk:** needs the gpio abstraction seam in `nd_bus_gpio.c` (touching
firmware, fine) **and** DPI plumbing in nd-120 (touching that repo — deferred and
coordinated). PIO paths cannot be co-simulated this way (they are RP2350 hardware,
not C); Tier 1 therefore covers the **bit-bang** backend, which is exactly the one
Phase E says to prove first. PIO stays a Tier 2/3 concern.

### 4.2 [FALLBACK] scripted Verilog testbench

If the DPI seam is too much up front: a plain behavioral TB that replays scripted
transactions (drive the shim's Pico face through canned IOX-read / IOX-write /
IDENT / DMA sequences) and checks the ND-bus-side result. Cheaper, but it is a
*second* description of the protocol that can rot — use it only as a stepping stone
to 4.1, and treat 4.1's DPI run as the authority.

---

## 5. Reconciliation with Phase E (do this when the doc is adopted)

`PIO-BUS-ENGINE.md (was PHASE-E-PIO-BACKEND.md)` §"Bring-up ladder" currently frames the Tang Nano as an
**exerciser** — an FPGA that *drives* the bus at the Pico (`nd-bus-test`, "exerciser
IOX-reads our register"). That is a **different role** from the latch-emulator
described here:

- *Exerciser* = Tang pretends to be the ND-100 CPU and pokes the Pico.
- *Latch emulator* = Tang runs the **real** ND-100 CPU RTL, and the shim pretends
  to be the Pico's own board glue.

The latch-emulator is strictly stronger (it validates against the actual CPU, and
tests the latch layer). When this plan is adopted, Phase E's ladder should be
updated so the rig's job is "Tang = CPU RTL + latch shim," and the exerciser
becomes a *fallback* for corner cases the CPU RTL cannot easily be coaxed into.
**Not editing Phase E yet** — it is left intact until the approach is approved, to
avoid churning a doc another agent may be reading.

---

## 6. What exists vs what is new

**Exists (verified in tree):**
- **Physical seam / pin lock (2026-07-27):** `nd120_tang20k_rig.cst` (32 signals +
  clk/rst on real Tang balls), `nd120_tang20k_rig.v` (Tang top skeleton = the
  emulated latch layer, CPU stubbed `TODO(cpu)`), `TANG-RIG.md (was nd120_tang20k_rig-BUILD.md)`
  (Gowin setup). Generated from the rig-wiring dupont map; the top's ports ARE the
  `.cst`'s ports. This is the concrete pin interface Deliverables A/B plug into.
- Pico-side pin map, identical for PCB and rig — `nd_bus_pins.h`.
- `rig` HAL skeleton that already states the latch function is meant to live in
  Tang fabric and the pin map is identical to the PCB —
  `src/hal/rig-tang/bus_hal.c` (STATUS: SKELETON, `ndm_bus_hal_init` empty).
- Bit-bang gpio backend to be co-simulated — `src/bus/nd_bus_gpio.c` (scaffold,
  `NDM_ENABLE_BUSGPIO` OFF).
- The write-once C-in-Verilator precedent (NDDeviceCore cores co-simulated in
  nd-120) — the pattern simPico's DPI approach copies.

**New (this plan):**
1. gpio abstraction seam in `nd_bus_gpio.c` so pins bind to SDK *or* DPI (firmware
   work, in this repo, safe to start).
2. `nd_pico_latch_shim` Verilog — the emulated latch layer (nd-120 repo, deferred).
3. simPico DPI wrapper + Verilator target (nd-120 repo, deferred).
4. Phase-E ladder reconciliation (§5), after approval.

**Ordering:** item 1 is the only piece that can begin without touching nd-120, and
it also has independent value (it makes the gpio backend host-testable at pin
level, Tier 0.5). Items 2–4 wait for the CPU-core work in nd-120 to settle and for
explicit coordination.

---

## 7. The gpio seam — detailed spec

This is item 1 from §6 — the only piece that can start now (firmware-side, no
nd-120). Goal: let the **unmodified** `src/bus/nd_bus_gpio.c` bind its pin calls to
the real SDK (firmware), a Verilated latch model (simPico), or an in-memory model
(host test) — chosen at **build time**, the project's house style (CMake picks
source/include sets; `#ifdef` reserved for small tweaks).

### 7.1 The surface to abstract (exhaustive — read from the .c)

`nd_bus_gpio.c` reaches the SDK through **exactly** these symbols:

| Symbol | Used for | Header |
|---|---|---|
| `gpio_init(pin)` | one-time pin claim | `hardware/gpio.h` |
| `gpio_set_dir(pin, dir)` | DBUS in/out flip; init | `hardware/gpio.h` |
| `gpio_put(pin, level)` | control/latch/OE/INT drive | `hardware/gpio.h` |
| `gpio_put_masked(mask, val)` | 8-bit DBUS write (`dbus_put`) | `hardware/gpio.h` |
| `gpio_get(pin)` | trigger/slow sniffs | `hardware/gpio.h` |
| `gpio_get_all()` | atomic DBUS read (`dbus_read`) | `hardware/gpio.h` |
| `busy_wait_us(n)` | latch settle waits | `pico/stdlib.h` |
| `GPIO_IN` / `GPIO_OUT` | dir constants | `hardware/gpio.h` |
| `__not_in_flash_func(f)` | SRAM placement of hot fns | `pico/platform.h` |

That is the whole seam. No PIO, no DMA-channel, no IRQ APIs in the bit-bang path —
which is *why* the bit-bang backend is the co-simulable one (PIO is RP2350 silicon,
not C; it stays Tier 2/3).

### 7.2 Mechanism — include-path shim (NOT a vtable)

Mirror `test/host/shim/` exactly: a shim dir is **prepended** to the include path
for the non-firmware builds, so `#include "hardware/gpio.h"` / `"pico/stdlib.h"`
resolve to our stand-ins instead of the pico-sdk. The firmware include path does
**not** contain the shim, so firmware is byte-for-byte unaffected and `nd_bus_gpio.c`
keeps its two real SDK includes. **No source edit, no function pointers, no runtime
branch** — the same object semantics the device cores already rely on.

Rejected alternative: an `nd_gpio_ops` function-pointer vtable threaded through the
backend. It adds an indirect call on every pin op (the hot path the PIO step is
meant to *remove*) and a runtime branch the build-time seam doesn't need. Only pick
it if one binary must switch backends at runtime — it must not.

### 7.3 The three bindings

```
 firmware (card)     real pico-sdk. Shim absent from include path. Unchanged.

 simPico (Verilator) shim/hardware/gpio.h + shim/pico/stdlib.h implemented by a
                     C++ harness over the Verilated latch-shim+CPU model:
                       gpio_put/…      -> poke the model's Pico-face input ports
                       gpio_get/_all   -> read the model's Pico-face output ports
                       gpio_set_dir    -> record dir; gate who drives the shared net
                       busy_wait_us(n) -> STEP the Verilated clock n·f_clk cycles
                                          (this is the sim/RTL time-advance point)
                     Same pattern as the NDDeviceCore-in-Verilator co-sim — C linked
                     into the Verilator build, not SystemVerilog DPI. (DPI is the
                     fallback if a pure-Verilog TB is ever wanted; §4.2.)

 host test (Tier 0.5) shim over a plain in-memory pin array + a C model of the 6
                     input / 3 output 74LVC574 latches. Proves the CHUNK SEQUENCING
                     (LE_OUT/OE_IN order, /BD_OE_BUS arbitration, dir flips) on a
                     laptop with no Verilog at all. This is the immediate win and
                     needs nothing from nd-120.
```

### 7.4 Shim contract (what each stand-in must provide)

- `shim/hardware/gpio.h`: declare the six `gpio_*` prototypes, `#define GPIO_IN 0`,
  `GPIO_OUT 1`. Not inline — real functions the binding TU implements, so the same
  `nd_bus_gpio.o` links against SDK or model.
- `shim/pico/stdlib.h`: pull `<stdint.h>/<stdbool.h>`, declare `busy_wait_us`, and
  `#include` the platform shim.
- `shim/pico/platform.h`: `#define __not_in_flash_func(f) f` (identity — placement
  is meaningless off-target). The existing `test/host/shim/` has the sync/time
  stand-ins already; these three join them.
- Binding TU (one per non-firmware target): `sim/simpico_gpio.cpp` (Verilator) or
  `test/host/gpio_model.c` (host) implements the six `gpio_*` + `busy_wait_us`.

### 7.5 Semantics the model MUST honour (gotchas)

1. **Bidirectional DBUS.** GPIO12–19 flip in/out (`dbus_dir_in/out`). The model
   must only let the Pico drive the shared net when dir=OUT **and** the matching
   latch enable says so — otherwise `gpio_get_all()` reflects whatever the input
   latch (or the ND-bus side) drives. Getting this wrong hides exactly the
   contention bug the tier exists to catch.
2. **`gpio_get_all()` is a full-bank read.** `dbus_read()` does
   `(gpio_get_all() >> 12) & 0xFF`. The model's `get_all` must place each pin at its
   real bit position, not return a packed byte.
3. **Open-drain INT/control.** `gpio_put(pin,1)` = released/high-Z, `0` = asserted.
   The model treats HIGH as float (pull-up), not a driven 1 — matches the card's open-drain MOSFET drivers.
4. **`busy_wait_us` is the only time source.** In sim it advances the RTL clock; in
   the host model it is a no-op. The bit-bang settle waits therefore double as the
   sim's clock-step points — the DPI/clock-ratio question (§8 open item 2) lives here.
5. **`gpio_init` before dir/level** is already ordered correctly in `init_out()`
   (level set before `GPIO_OUT`); the model must respect that ordering so a pin
   never glitches to the wrong state at reset (the E9 safe-state concern).

### 7.6 Deliverables & order

1. **DONE (2026-07-26).** `shim/hardware/gpio.h`, `shim/pico/stdlib.h`,
   `shim/pico/platform.h`, `test/host/gpio_model.{c,h}`, and the `host_bus_gpio`
   CTest — it drives the **unmodified** `nd_bus_gpio.c` (`NDM_ENABLE_BUSGPIO=1`)
   through IOX read / IOX write / IDENT cycles against the latch model and checks
   the chunk reassembly + `/BD_OE_BUS` drive/release (19 checks, green; 10/10 host
   tests pass). This is Tier 0.5 — no Verilog, no nd-120 touched.
2. `sim/simpico_gpio.cpp` + the Verilator target — **nd-120, deferred** (needs the
   latch shim, §3, and coordination with the CPU-core owner).

## 8. Open decisions (do not guess)

1. **Shim module boundary** — does the shim also model the daisy-chain neighbours
   (multi-card INGRANT/INIDENT), or just a single card? The rig HAL trims the daisy
   OE pair assuming one card. **[LEAN]** single card for Tier 1/2; multi-card is a
   later shim parameter.
2. **DPI clock ratio** — the bit-bang backend is many CPU clocks per pin op; decide
   how many RTL clocks elapse per DPI pin evaluation so the co-sim is neither
   unfaithful nor needlessly slow. Needs the CPU RTL owner's input.
3. **Where the gpio seam draws the line** — wrap only `gpio_get`/`gpio_put`/
   `gpio_put_masked`, or the whole `nd_bus_gpio` transport? **[LEAN]** the minimal
   `gpio_*` wrapper, mirroring how `test/host/shim/` shims the smallest surface.
4. **Edge polarity of `LE_OUT`** (74LVC574 rising vs the doc's "HIGH-LOW") — same
   open question as Phase E Q2; the shim must model whatever the real part does, so
   this is resolved *with* the hardware, and the shim is written to match.

See also: `PIO-BUS-ENGINE.md (was PHASE-E-PIO-BACKEND.md)`, `TESTING.md (was VIRTUAL-BUS-HARNESS.md)`, `TESTING.md (was HOST-TESTABILITY.md)`,
`nd_bus_pins.h`.

## ND-120 Tang Nano 20K bring-up rig — Gowin build notes

*(Was `docs/design/nd120_tang20k_rig-BUILD.md`.)*

**Status: skeleton / not yet built or validated.** These notes describe how to stand
up the Gowin FPGA project for the ND-120 bus bring-up rig from the two source files in
this folder. The rig lets the Olimex RP2350 run the **real `card` firmware**
(`nd_bus_gpio.c`) against an FPGA that **models the board's 74LVC574/245 latch glue** and
(eventually) the ND-120 CPU — no ND hardware, dupont wiring only.

> Anything marked **[confirm]** is my best read, not verified — check it against your
> board/toolchain (and the existing `fpga/tang-nano-20k/` projects in the **nd-120** repo,
> which are the precedent) before relying on it.

### Files

| File | Role |
|---|---|
| `nd120_tang20k_rig.v` | FPGA **top module** — the emulated latch layer + the pin interface. Ports match the `.cst` one-for-one. |
| `nd120_tang20k_rig.cst` | **Gowin physical constraints** — every signal → real Tang ball + `LVCMOS33`. |
| `rig-wiring` diagram (artifact) | the dupont map these two were generated from (Tang ball ↔ Pico GPIO, cable numbers). |
| `TANG-RIG.md (was TANG-LATCH-EMULATION.md)` | the fidelity ladder + latch-model spec this rig implements (Tier 1 simPico → Tier 2 Tang). |

**One source of truth:** the wiring diagram, the `.cst`, and the `.v` must agree. If you
change a pin assignment, change it in all three.

### Device

- Tang Nano 20K FPGA: **GW2AR-LV18QN88C8/I7** [confirm the exact speed/temp suffix]. The
  `.cst` header currently says `GW2AR-LV18QN88`.
- 27 MHz oscillator on **ball 4** (`clk`); reset mapped to the **S1** button on **ball 88**
  (`rst_n`, active-low) [confirm S1 = ball 88 against the datasheet].

### Build — Gowin EDA (GUI or Tcl)

1. **New project** → pick the device above.
2. **Add sources**: `nd120_tang20k_rig.v` (set as top), `nd120_tang20k_rig.cst`.
3. **Synthesize** → **Place & Route**. Expect P&R to succeed with only the 34 constrained
   pins used (33 bus + clk + rst_n); everything else is default.
4. **Program**:
   - **SRAM** (volatile, fast iterate) for bring-up, or
   - **Flash** (embedded) once stable.

Open-source alternative flow (in `oss-cad-suite`, already on this machine): Yosys +
`nextpnr-himbaechel` (gowin) + `apicula` (`gowin_pack`). [confirm] the existing nd-120 Tang
projects show which flow is actually used here — match that.

### Bring-up order (Tier 2 of the ladder)

Do **not** jump to the full bus. Walk it, mirroring the firmware's Phase-E rungs
(`PIO-BUS-ENGINE.md (was PHASE-E-PIO-BACKEND.md)`) and the validation ladder:

1. **Sniff only** — Pico samples `o_*`; confirm the 6 LED-mapped sniffs light and the
   atomic `IN PINS,12` window reads sane. FPGA drives idle levels (current skeleton).
2. **IOX read** — the input-latch path: Pico asserts `/OE_IN_k`, reads a known
   `emu_bd` pattern back through `io_dbus`.
3. **IOX write** — the output-latch path: Pico drives `io_dbus`, pulses `LE_OUT_k`;
   check `emu_bd_out` captured it (**LE edge polarity is `TODO(hw)`** — resolve here).
4. **IDENT / interrupt / DMA** — only after 1–3, and only once the CPU model is wired in.

### The two things this skeleton does NOT do yet

1. **No ND-120 CPU.** `emu_bd`, the sniff levels, and consumption of the Pico's outbound
   word + control lines (`BREQ`/`BINT`/DMA strobes) are stubbed behind `TODO(cpu)`. Wiring
   this top to the real ND-120 core is the **deferred** step and happens in the **nd-120
   repo** (owned separately — not touched from here). Until then, steps 1–3 above are
   exercisable against a hand-driven `emu_bd`.
2. **`LE_OUT` edge polarity** (`TODO(hw)`) — modelled rising-edge; confirm against the
   `nd_bus_gpio.c` pulse and the 74LVC574 datasheet on the rig.

### Wiring reminders (from the diagram)

- **220 Ω series** in each of the 8 `io_dbus` cables (cables 18–25 in RetroWire's
  `wiredef.json`) — the only bidirectional wires; protects both chips on a direction-bug
  contention.

### Pull-ups, open drain and idle levels on the rig (checked 2026-11-30)

The rig has no backplane, so none of ND's bus termination is there, and it is not wanted.
**No ND bus line is shared on a wire.** Each wired-OR line (BAPR, BDRY, BINPUT, BDAP, BREQ)
is split into two one-way wires - `/X_IN` (Tang drives, Pico reads) and `/X_OUT` (Pico
drives, Tang reads) - the same split the card makes between its receiver and its
open-drain driver. Each wire has ONE driver and both ends are push-pull, so nothing can
fight on them. The wired-OR itself (CPU + memory + time-out + this card all pulling one
line) has to happen INSIDE the Tang, with `ND_BUS_TERMINATOR` (nd-120
`Verilog/Shared/support`), and the merged line goes back out on `/X_IN`. Today it does not:
`nd120_tang20k_rig.v` holds every bus line released (so every sniff wire is 0, see
"Polarity" below) and ignores every `i_*_out` (`TODO(cpu)`).

Pull-ups that exist today: none on the wires. `nd120_tang20k_rig.cst` has `PULL_MODE=NONE`
on every rig ball; the card firmware (`nd_bus_gpio.c`) turns on no pulls; the only
resistors are the 220 Ω in series on DBUS. (RetroWire's wiring-test firmware pulls up
both ends - RetroWire commit 6edbdb9.)

What is missing, and why it matters:

- **The five control drives `/BAPR_OUT` `/BDRY_OUT` `/BINPUT_OUT` `/BDAP_OUT` `/BREQ_OUT`
  (Pico GPIO41-45) and the active-low enables `/OE_IN_0..2`, `/BD_OE_BUS`.** An RP2350 pad
  leaves reset with its pull-DOWN on and the pad isolated (pico-sdk 2.0.0
  `pads_bank0.h`: `PDE_RESET 1`, `PUE_RESET 0`, `ISO_RESET 1`). Until the firmware runs
  `nd_bus_gpio_init()` the Tang sees these wires LOW = asserted (BREQ, BDRY ... asserted,
  DBUS drive enabled) - or, with RP2350 erratum E9 on A2 silicon, a level near 2.1 V that
  is neither. On the card a 10 k pull-up on each pin covers this. On the rig: set
  `PULL_MODE=UP` on those Tang inputs. Whether the Gowin pull-up wins against the RP2350
  pull-down in that window has NOT been measured; if it does not, a 10 k resistor to the
  Pico's 3.3 V per wire is the fix (3.3 V only, never 5 V).
- **The sniffs (Pico GPIO20-23, 33-38)** are Tang push-pull outputs, so they need no pull
  once the Tang is configured. While the Tang is unconfigured their level is not known
  (not measured).

Polarity (decided, corrected here 2026-12-02): **the Tang has to drive every `_IN` wire
inverted: idle 0, 1 = asserted.** On the card every bus input reaches its GPIO through a
74LVC14A inverter (U10/U11), and the firmware reads the pins that way since commit `040b748`
("read control inputs through the inverters"): `trig_active()` in `src/bus/nd_bus_gpio.c`,
and the PIO bus engine the same (`src/bus/nd_bus_engine.pio`). That is all eleven inputs:
BAPR, BIOXE, BDAP, BDRY (GPIO20-23), BMEM, BINACK, BMCL, BINPUT, INGRANT, INIDENT
(GPIO33-38) and BERROR (GPIO39). BERROR is taken from a RISING edge at the pin.
`nd120_tang20k_rig.v` does this since 2026-12-02: each bus line is a wire `emu_x_n` (bus
level, 1 = released) and each sniff is `o_x = ~emu_x_n`, so an idle bus puts 0 on all eleven
wires. Wiring the CPU in means replacing the `emu_x_n` constants, never the inversion.

The other direction is NOT inverted: on the five `_OUT` wires (GPIO41-45) pin LOW = line
asserted, HIGH = released, as on the card (GPIO, 74LVC14, MOSFET). The enables keep their
sense too: `/OE_IN_0..2` and `/BD_OE_BUS` active low, `LE_OUT_0..2` and `LE_INT` rising edge.
`LE_INT` rests HIGH (since 2026-12-15) and is pulsed low; the rising edge at the end of the pulse
loads the latch. `LE_OUT_0..2` rest low and are pulsed high.

BERROR~ is on the rig since 2026-12-02: port `o_berror`, Tang ball 85, to Pico GPIO39
(the card's `NDB_PIN_BERROR_IN` since 2026-12-01; it was GPIO3), driven inverted like the
other `_IN` wires (1 = bus error, idle 0). It is cable 32 in nd-120's `wiredef.json` and
wiring plan (nd-120 commit `04241377`); all 32 ball/GPIO pairs there were compared with
`nd120_tang20k_rig.cst` by script and agree.

Ball 85 and the SD card: ball 85 is the microSD slot's DAT1. It is also on the header and
has a 10 k pull-up on the Tang board (Tang Nano 20K schematic: R53-R57 on the SD lines).
- The ND-120 top places `sd_dat1` on ball 85 (nd-120 `src/nd120_tang20k.cst`) and never
  drives it: its SD reader is 1-bit. A rig top with the CPU in it must not ALSO place
  `sd_dat1` there.
- An SD memory card keeps DAT1 as an input unless the host switches it to the 4-bit bus
  (SD Physical Layer Simplified Specification: DAT1-DAT3 are in input mode after power-up;
  DAT1 is an interrupt output only on SDIO cards). So a memory card in the slot does not
  drive the BERROR wire; it only adds its pin's load. A card may stay in. Not measured on
  the board.

`LE_INT` (ball 30) is on Pico GPIO3 in the `.cst`, the top and `wiredef.json` (it was
GPIO39 until the pin swap of 2026-12-01). **On a rig that is already wired: first move the
Pico end of cable 12 from GPIO39 to GPIO3, then add cable 32 from ball 85 to GPIO39.**

The Olimex module has a fixed 2.2 k pull-up on GPIO3. The firmware rests `LE_INT` high
too, so a Pico reset makes no edge on that wire any more. The first power-up still can (the
wire rises with the Pico's supply), and DBUS is not driven then. Handled as on the card: **cable 33 carries `/OE_INT` from Pico GPIO40
to ball 80** (pull-up, idle 1). While it is high every BINT is released (and, in nd-120's
card model, CAP_STROBE is held low); `nd_bus_gpio.c` drives it low only after it has
flushed a cleared mask. nd-120 `rig/nd120_rig_card.v` models it and its unit test checks it.
  The pull-up that matters is on the Tang board: ball 80 is the microSD slot's DAT2 and has
  a 10 k pull-up to 3.3 V there (R53, Tang Nano 20K schematic), like the card's R11. Against
  the RP2350's pull-down during reset (about 50 k) that gives roughly 2.75 V, a valid high,
  so no extra resistor is needed on the wire. The Gowin `PULL_MODE=UP` only adds to it. Read
  from the schematic, not measured; if the wire reads low while the Pico is in reset, add
  10 k from the wire to the Pico's 3.3 V. Like ball 85: a rig top with the CPU in it must not
  also place `sd_dat2` on ball 80.
- **2–3 GND jumpers** between the boards (mandatory common return).
- Both sides are **3.3 V** — no level shifters.

### Alternative: skip the wires (Tier 1 simPico)

Before touching dupont, the **same** `nd_bus_gpio.c` can be co-simulated against this latch
model in Verilator via a DPI-C `gpio_get/put` shim (`TANG-RIG.md (was TANG-LATCH-EMULATION.md)` §4.1). That
proves the sequencing with no hardware; the Tang rig then re-uses the identical top. The
simPico harness lands in the **nd-120** repo (deferred).
