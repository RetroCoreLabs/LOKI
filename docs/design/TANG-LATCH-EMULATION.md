# Emulated latch layer + simPico — validating the real-pin firmware in Verilog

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
- `nd120_tang20k_rig-BUILD.md` — Gowin project setup, device string, bring-up order.

---

## 1. The problem this solves

The `card` firmware (the real product) never drives the ND bus directly. It drives
the **board glue** — three 74LVC574 input latches, three 74LVC574 output latches,
the 74LVT245 drivers, 74LVC125 daisy buffers, 74LVC07 open-drain gates — over an
**8-bit shared DBUS** plus latch/enable control lines. The 24-bit ND bus only
exists on the *far* side of that glue. See the definitive pin map
[`src/hal/rp2350-card/nd_bus_pins.h`](../../src/hal/rp2350-card/nd_bus_pins.h) and
[`PHASE-E-PIO-BACKEND.md`](PHASE-E-PIO-BACKEND.md).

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
| `/BD_OE_BUS` (GPIO32) | 74LVT245 master OE | when asserted, drive the latched 24-bit word onto the ND bus |
| trigger sniffs `/BAPR /BIOXE /BDAP /BDRY` (GPIO20-23) | 74LVC14 buffers | present the (active-low) bus triggers to the Pico's atomic 12-bit read window |
| slow sniffs `BMEM/BINACK/BMCL/BINPUT/INGRANT/INIDENT` (GPIO33-38) | direct buffers | mirror the corresponding ND bus lines |
| INT drives `BINT10-13`, control `BAPR/BDRY/BINPUT/BDAP/BREQ_OUT` | 74LVC07 open-drain | drive-low-to-assert onto the ND bus |
| daisy `/OE_DAISY_GRANT//IDENT` (GPIO46-47) | 74LVC125 | pass-through when LOW; break the chain when HIGH |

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

`PHASE-E-PIO-BACKEND.md` §"Bring-up ladder" currently frames the Tang Nano as an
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
  emulated latch layer, CPU stubbed `TODO(cpu)`), `nd120_tang20k_rig-BUILD.md`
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
   The model treats HIGH as float (pull-up), not a driven 1 — matches 74LVC07.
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

See also: `PHASE-E-PIO-BACKEND.md`, `VIRTUAL-BUS-HARNESS.md`, `HOST-TESTABILITY.md`,
`nd_bus_pins.h`.
