# Bus-interface simulation - validate the latch/glue layer before committing to PCB

**Status: DESIGN / for approval (2026-07-18). Research + proposal only. No code written.**

Everything in "Current state" and "What already exists" was read from the tree
on 2026-07-18. Anything I could not confirm in code/docs is tagged
**[ASSUMPTION]** or **[VERIFY]**. Nothing here is presented as fact unless the
source file is cited.

---

## 1. Goal

Ronny's question, verbatim:

> "in the original design for the pcb i have latches that i read and write to
> catch the signals from the verilog bus. what if we could simulate this 100%
> before doing any final pcb setup? either by adding a tang nano 9k in between
> to be the latches and other chips that should be on the pcb - or add a layer
> in the verilog bus layer that is on top of the bus signal layer only for this
> specific test - in that way we could test out the whole bus interface layer
> before we go pcb and latch chips."

Concretely: prove the **entire bus-interface layer** - the 74LVC574 input
latches, the 74LVC573/245 output path, the OE/LE chunk sequencing, the
open-drain BDRY/BINT drivers, and the RP2350 firmware that drives all of it -
**before** a single latch chip is soldered, by replacing the discrete chips with
either (A) an FPGA that IS the latches, or (B) a simulation layer that models the
latches on top of the existing signal-level Verilog bus.

---

## 2. What already exists (verified against the tree)

### 2.1 The transaction-level virtual harness - BUILT and hardware-validated

`src/bus/` now contains the harness that `VIRTUAL-BUS-HARNESS.md` proposed:

- `nd_bus_transport.h` - the `sample()`/`drive()` seam. `sample()` presents an
  **already-decoded** `bus_cycle` (op = IOX_READ / IOX_WRITE / IDENT / DMA);
  `drive()` publishes a `bus_response`. The bus loop never touches GPIO directly.
- `nd_bus_virtual.c` - the virtual backend. `sample()` pops an injected
  `bus_cycle` from a `queue_t`; `drive()` folds the device answer into the debug
  logger. No pins.
- `nd_busloop.c` - drains injected cycles, calls `nd_devices_dispatch()`, drives
  the reply, ticks devices, surfaces interrupt changes. Runs as a FreeRTOS task.
- `nd_devices.c` - the real NDDeviceCore registry (line printer on the char seam;
  floppy DMA over `nd_dma_engine` + `nd_storage_queue` + `ndm_media`, FAT builds).
- `nd_ndmem.c` - virtual ND memory + a two-phase DMA HAL that mirrors
  `ND_DMA_MASTER`'s per-word start/poll handshake.

**What this validates today:** the whole *logical* stack - decode ->
device dispatch -> NDDeviceCore -> response -> interrupt -> IDENT -> DMA over
media - end to end, observable in `/log.txt` + `dash`, with **no pins**.

**The gap (stated in `nd_bus_transport.h` and VIRTUAL-BUS-HARNESS.md §3.1/§10.4):**
`sample()` is handed a cycle that is *already decoded*. Nothing yet exercises the
step that turns **raw bus pin edges** into that decoded cycle - i.e. the latch
capture, the 3-chunk OE/LE sequencing, the strobe-edge timing, and the open-drain
response drive. That is exactly the "signal-accurate virtual mode" that was
**deferred**. It is also exactly the layer the PCB latches implement. This doc is
about closing that gap.

### 2.2 The physical HAL seam - SKELETON

- `src/hal/rp2350-card/bus_hal.c` - the real PCB HAL. `ndm_bus_hal_init()` is
  empty; header comment: must not drive a pin until sniff-capture is proven
  because `CONTROLLER-DESIGN.md` rates bus contention **Critical**. Two design
  questions are explicitly **unsettled**: (1) the IDENT 100 ns window (CPLD
  ATF1502 vs last-card-in-chain), (2) whether `BD_DRIVE_CMD` hides the 3-chunk
  latch sequencing inside a PIO SM.
- `src/hal/rig-tang/bus_hal.c` - a **Tang Nano 20K** bring-up rig HAL (same
  seam, different hardware). Verified facts from its header:
  - "THE PIN MAP IS IDENTICAL TO THE PCB's - that is the entire point."
  - The RP2350 card is **already 8-bit chunked** (GPIO8-11 + 24-25 are
    board-reserved), so the "narrow bus" is the real architecture, not a rig
    compromise. The 24-bit BD is moved as **3 sequential 8-bit operations**.
  - Latch function "lives in Tang fabric instead of 74LVC574s" - **this is
    Approach A already anticipated in the tree.**
  - Trimmed pin budget: **32 usable header IOs, ZERO margin** on the 20K.
  - Rig proves **SEQUENCING, not timing** ("32 dupont wires... cannot carry
    ~7 ns edges. Timing is proven on the PCB, not here").

### 2.3 The latch design being validated (from `CONTROLLER-DESIGN.md`)

- 3x 74LVC573/574 **input** latches capture BD 0-7 / 8-15 / 16-23; 3x
  74LVC245 (+573) drive the **output** path. Shared 8-bit MCU<->latch bus on
  **GPIO12-19**; trigger sniffs on **GPIO20-23** - one contiguous 12-bit block so
  a single `IN PINS, 12` reads data + triggers in ~7 ns.
- `/OE_IN_0/1/2` = GPIO26-28 (read input latch N); `LE_OUT_0/1/2` = GPIO29-31.
- Open-drain drivers via 74LVC07: `/BINT10..13`, `/BDRY_OUT`, `/BINPUT_OUT`,
  `/BAPR_OUT`, `/BDAP_OUT`, `/BREQ_OUT`. Daisy bypass via 74LVC125.
- 74LVC574 OE->data-valid = **3-7 ns**; PIO instr ~7 ns at 150 MHz.
- The address read is 8 PIO cycles (~56 ns); data read 6 cycles (~42 ns).

### 2.4 The ND-120 RTL and its Verilator harness (the "verilog bus" side)

Repo root: `E:\Dev\Repos\Ronny\nd-120\Verilog\`.

- `ND120_TOP.v` exposes the ND bus as **real signal-level ports**:
  `BD_23_0_n_IN[23:0]` / `BD_23_0_n_OUT[23:0]`, `BDAP_n_IN/OUT`, `BDRY_n_IN/OUT`,
  `BAPR_n_IN/OUT`, `BINACK_n`, `BIOXE_n`, `OUTIDENT_n`, `BINT10..15_n`.
- **`simDevices/NDBus.cpp :: proccess_bif_signal(top)`** already does an
  edge-triggered, **signal-accurate** decode of those exact pins every
  half-clock: falling `BAPR_n_OUT` = address strobe, falling `BIOXE_n` = IOX
  enable, `OUTIDENT_n` edges = IDENT window, falling `BDRY_n_OUT` = data valid,
  `BINACK_n` = read-grant handshake (tracked via `prev_*` edge latches).
  **This is the ground-truth model of what the PCB latches must capture.**
- `ND120_TANG20K_TOP.v` - **ND-120 already synthesises onto a Tang Nano 20K**
  (Gowin, SDRAM, SD, UART). BUT the external ND-bus is currently **stubbed**:
  `BD_23_0_n_IN` tied high, `.BD_23_0_n_OUT()` / `.BAPR_n_OUT()` etc. left
  **open** - the bus is not brought out to physical pins yet. **[VERIFY]** how
  much RTL work it is to route those ports to header pins is not estimated in any
  doc I found.
- `NDDeviceCore` is **not** wired into the nd-120 harness at all
  (`rtl-gate-plan.md`: zero hits tree-wide). The gate is a plan, not code.

---

## 3. The key realisation

The bus interface is a pipeline (VIRTUAL-BUS-HARNESS.md §1):

```
  raw bus pins -> latch capture -> chunk sequencing -> decode -> dispatch -> response drive
  \_________________ the GAP (2.1) _________________/   \___ already validated (2.1) ___/
```

Two facts make the gap cheap to attack:

1. **The reference model already exists.** `proccess_bif_signal()` in `NDBus.cpp`
   is a working, edge-accurate model of the bus protocol from the CPU side. Any
   latch model we build can be diffed against it.
2. **The seam already exists.** `nd_bus_transport` was explicitly designed so a
   signal-accurate backend slots in under `sample()`/`drive()` "without changing
   anything above the seam." The gpio backend is that home; the sim/HIL variants
   feed the *same* backend a different pin source.

So both approaches below are **backends that produce raw pin edges and run them
through the real latch-sequencing logic**, differing only in *where the pins
live*: FPGA fabric (A) or a Verilog/C latch model (B).

---

## 4. The two approaches

### 4.1 Approach A - Hardware-in-the-loop (Tang FPGA IS the latches)

Put the exact latches + glue chips into FPGA fabric, wired to the **real RP2350**
GPIO. The ND-120 runs on the same or a second FPGA.

```
   +-------------------+        32 real GPIO         +----------------------------+
   |  RP2350 card      |  <----- dupont/PCB -----> |  Tang Nano 20K             |
   |  (real firmware,  |   GPIO12-23 shared bus    |   +----------------------+  |
   |   real PIO SMs)   |   OE/LE, open-drain OD    |   | latch model (RTL):   |  |
   |   gpio backend    |                           |   |  3x 574 in-latch     |  |
   +-------------------+                           |   |  3x 573/245 out      |  |
                                                   |   |  OD wired-OR BDRY/INT|  |
                                                   |   +----------+-----------+  |
                                                   |              | bus pins      |
                                                   |   +----------v-----------+  |
                                                   |   | ND120_TOP (RTL)      |  |
                                                   |   |  (same FPGA, option 1)|  |
                                                   |   +----------------------+  |
                                                   +----------------------------+
   Option 2: ND120_TOP on a SECOND FPGA, latch fabric bridges the two.
```

- **Where ND-120 runs:** ND-120 already builds for Tang Nano 20K (§2.4). The
  clean design is **ONE Tang 20K holding BOTH ND120_TOP AND the latch/glue RTL**,
  exposing only the ~32 Pico-facing pins. This reuses the existing rig-tang HAL
  pin map unchanged. A second FPGA is only needed if one part won't fit
  **[VERIFY - resource fit of ND120 + latch layer on a single GW2AR-18]**.
- **How the Pico talks to it:** exactly as the PCB would - GPIO12-23 shared bus,
  OE_IN_0/1/2, LE_OUT_0/1/2, open-drain BINT/BDRY. **No protocol change**; the
  Tang just replaces the 74LVCxxx chips 1:1.
- **The latch RTL:** transparent-latch / edge-FF models of 74LVC573/574
  (capture BD on strobe edge, present on /OE), 245 output buffers, and a
  **wired-OR** model for the open-drain BINT/BDRY nets. This is small, ordinary
  RTL.
- **Tang Nano 9K vs 20K:** the user said 9K; the existing rig is **20K**. The 20K
  is the right target - ND120 already synthesises for it and the 32-pin budget is
  already worked out. Tang Nano 9K has fewer resources and **[VERIFY]** fewer
  usable header IOs (I did not find a 9K pin-count in the tree; the 32-pin budget
  at "ZERO margin" on the 20K suggests a 9K may not fit the pins, and ND120 fit
  on a 9K is unproven). **Recommend the 20K.**

**Validates:** real PIO programs at real clock; real 3.3V edge handshake between
Pico and latches; real 3-chunk OE/LE sequencing over real wire; real open-drain
wired-OR behaviour between Pico and one latch net; firmware-believes-vs-wires
mismatch (the rig's debug-LED state display).

**Cannot validate:** the **5V ND-100 backplane electrical** side - the 74LVC245/
07/14/125 level shifters, 5V TTL thresholds, real backplane wired-OR contention
across multiple cards, DIN 41612 connector, reflections/ground-bounce on the real
bus. The Tang is 3.3V LVCMOS on both sides; it proves the **Pico<->latch** half,
not the **latch<->ND-100** half. Also does not prove ~7 ns timing on dupont wire
(rig header: "clock the exerciser SLOW"); real timing is a PCB-only result.

### 4.2 Approach B - Pure simulation (latch model on top of the Verilog bus)

Add a latch-model layer between `ND120_TOP`'s bus pins (in Verilator) and the
firmware's sequencing logic, so the whole Pico<->latch<->bus path co-simulates.

```
   +----------------------------------------------------------------+
   |  Verilator process                                             |
   |                                                                |
   |  ND120_TOP (RTL) --pins--> latch model --chunked 8b--> bridge  |
   |    BD_23_0_n, BAPR_n,      (574 capture,   (OE/LE seq) |       |
   |    BIOXE_n, BDRY_n,         245 drive,                 |       |
   |    OUTIDENT_n, BINACK_n     OD wired-OR)               |       |
   |         ^  reference: proccess_bif_signal() already    |       |
   |         |  models this edge decode (§2.4)              v       |
   +---------|---------------------------------------+--------------+
             |                                        | DPI / socket
             |                              +---------v----------+
             |                              | firmware seq. logic |
             |                              | (gpio backend as a  |
             |                              |  HOST-compiled C    |
             |                              |  model of the PIO   |
             |                              |  chunk state machine)|
             +------------------------------+--------------------+
```

- **How the firmware side participates:** two options.
  - **B1 (portable-C model):** compile the *sequencing logic* of the gpio backend
    as host C (like NDDeviceCore already cross-compiles into both firmware and the
    Verilator harness). The bridge feeds it latch bytes and collects its OE/LE +
    drive commands. This validates the **algorithm/protocol** of chunk sequencing
    against real ND120 RTL.
  - **B2 (DPI/socket to the latch model):** a Verilator DPI or TCP socket bridge
    presents the latch model's chunk registers to the firmware model, exactly as
    the rtl-gate-plan describes bridging NDDeviceCore into the harness.
- **The latch model needs:** transparent-latch capture on the ND120 strobe edges
  (reuse the edge conditions already coded in `proccess_bif_signal`), 3 byte-wide
  chunk registers selectable by OE/LE, and a wired-OR model of the OD response
  nets. It can be C++ beside `NDBus.cpp`, or Verilog `.v` instantiated in a test
  top above `ND120_TOP`.
- **How it reuses the deferred seam:** this IS the "signal-accurate virtual mode"
  from `nd_bus_transport.h`. It is a **third backend** under the same seam - or,
  more precisely, a *pin source* injected below the gpio backend, so everything
  above `sample()`/`drive()` (dispatch, devices, logger) is unchanged.

**Validates:** the **logical correctness** of the entire latch-sequencing design
against the **real ND120 bus protocol** - chunk order, OE/LE timing at
cycle granularity, strobe-edge capture, IDENT window handling, DMA word
handshake, open-drain wired-OR logic. Fully deterministic, scriptable,
re-runnable in CI, no hardware. Directly reusable as an RTL-gate driver.

**Cannot validate:** anything **physical/electrical or real-time** - actual PIO
assembly on RP2350 silicon (the host model is C, not the PIO program), ns-level
propagation, 5V level shifting, drive strength, contention current, connector.
It proves the **design is logically right**, not that the **silicon is timed
right**.

**[LIMITATION - be honest]:** the real firmware path uses **RP2350 PIO state
machines**. PIO assembly does not run in a host/Verilator build. So Approach B
can only co-simulate a **C model** of the sequencing logic, not the actual PIO
program. The actual PIO program is validated **only** by Approach A (real
silicon). This is the single strongest reason the two approaches are
**complementary, not either/or**.

---

## 5. Side-by-side

```
                          | A: Tang HIL (FPGA = latches)   | B: Pure sim (latch model on RTL)
  ------------------------+-------------------------------+----------------------------------
  Where pins live         | real GPIO, FPGA fabric        | Verilog/C model in Verilator
  ND-120 runs on          | Tang 20K (same/2nd FPGA)      | Verilator (already the harness)
  Real RP2350 firmware    | YES - real PIO, real clock    | NO - host C model of sequencing
  Real PIO program tested | YES                           | NO (host C only)  [LIMITATION]
  Real-time timing        | partial (slow-clocked rig)    | NO (cycle-logical only)
  Electrical: Pico<->latch| YES (3.3V handshake, OD)      | NO
  Electrical: latch<->ND  | NO (Tang is 3.3V both sides)  | NO
  5V level shifters       | NO                            | NO
  Backplane contention    | NO (single card, no 5V bus)   | NO (modelled logically only)
  Logical protocol correct| YES                           | YES (vs real ND120 RTL)
  Deterministic / CI-able | NO (hardware, timing-variable)| YES (fully scriptable)
  Reuses existing work    | rig-tang HAL + ND120-on-Tang  | nd_bus_transport seam + NDBus.cpp
  New work                | latch RTL + route ND120 bus   | latch model + firmware-seq bridge
                          | to Tang pins [VERIFY effort]  | (moderate)
  Effort  [ASSUMPTION]    | Medium-High                   | Medium
  Proves before PCB       | "the wires + sequencing work" | "the design is logically correct"
```

**Neither proves the one thing `CONTROLLER-DESIGN.md` rates Critical - 5V
backplane bus contention.** That is inherently a real-PCB-in-a-real-ND-100
result. Both approaches *shrink* the risk that remains for the PCB to
"electrical only," which is the honest ceiling of "100% before PCB."

---

## 6. Recommendation

**Do B first, then A. They are complementary, not a choice.**

Rationale:
- B is the cheaper, deterministic net that catches **logic** bugs in the
  latch-sequencing design against the **real ND120 protocol**, in CI, with no
  hardware. It is literally finishing the deferred signal-accurate mode the seam
  was built for, and it doubles as an RTL-gate driver.
- A then catches what B structurally cannot: the **real PIO program** and the
  **real 3.3V Pico<->latch handshake**. It reuses the rig-tang HAL and the
  existing ND120-on-Tang-20K build.
- After A+B are green, the only unproven risk left for the PCB is **5V
  electrical / backplane contention** - which no pre-PCB method can remove, and
  which the design already gates behind "sniff-only until proven" in the card HAL.

### Phased steps

```
  Phase 0  DONE. Transaction-level virtual harness (§2.1) - logical stack proven.

  Phase 1  (B) Latch + sequencing MODEL, host-side.
           - Write a C latch model (3x 574 capture on strobe edge, 3x chunk
             regs, OD wired-OR), reusing proccess_bif_signal()'s edge conditions
             as the reference.
           - Add a "signal-accurate" pin source below the gpio backend; feed the
             firmware's chunk-sequencing logic (host-compiled C) from it.
           - Unit-test the sequencing against hand-built pin-edge vectors.

  Phase 2  (B) Co-sim against real ND120 RTL in Verilator.
           - Instantiate the latch model between ND120_TOP's bus pins and the
             sequencing model (DPI or socket, per rtl-gate-plan's bridge style).
           - Drive a hand-assembled IOX/IDENT/DMA BPUN (same one the char gate
             uses) through the real CPU; diff decoded cycles vs the C latch
             model. This closes the §2.1 gap: raw pins -> decoded cycle, proven
             against RTL.

  Phase 3  (A) Tang HIL bring-up.
           - Add latch/glue RTL to the Tang 20K build; route ND120_TOP's bus
             ports to the 32 Pico-facing header pins [VERIFY effort].
           - Run the REAL RP2350 gpio backend (real PIO) against it, SLOW-clocked.
             Reuse rig-tang HAL unchanged. Debug-LED state display for
             firmware-vs-wires mismatch.

  Phase 4  PCB. Only electrical/timing/5V-contention risk remains; gate behind
           the card HAL's "sniff-only until t03_sniff proves capture" rule.
```

Phases 1-2 need **no hardware**. Phase 3 needs only the Tang 20K already in hand.

---

## 7. Tie-in to the RTL equivalence gate

Two **different** equivalence axes share the same Verilator substrate - keep them
distinct:

- **Device gate (`rtl-gate-plan.md`):** proves the **C NDDeviceCore** device
  logic matches the harness's C++ devices, at **transaction level** (IOX/IDENT/
  DMA in, response out). Driver = the `bus_cycle` stream (VIRTUAL-BUS-HARNESS.md
  §9).
- **Bus-interface gate (this doc, Approach B):** proves the **latch-sequencing
  firmware** reproduces the **signal-level** bus protocol that
  `proccess_bif_signal()` already models, at **cycle level** (raw pin edges in,
  chunk regs + drive out).

They compose: Phase 2 drives `ND120_TOP` in Verilator (device-gate infra) and
adds the latch model in the pin path (bus-interface gate). One harness, two seams
validated - the device seam above `sample()` and the pin seam below it. The
`bus_cycle` produced by the latch model in Phase 2 is exactly the `bus_cycle` the
device gate consumes, so a green Phase 2 feeds a green device gate with
**real-decode** stimulus instead of hand-built cycles.

---

## 8. Open questions

1. **[VERIFY]** Effort to route `ND120_TOP`'s bus ports (currently open/stubbed in
   `ND120_TANG20K_TOP.v`) out to the 32 Pico-facing header pins, and whether
   ND120 + latch RTL fit together on one GW2AR-18 (20K). If not, Approach A needs
   a second FPGA.
2. **[VERIFY]** Tang Nano **9K** usable header IO count and ND120 fit. The user
   named the 9K; the existing rig is the 20K. I found no 9K pin budget in the
   tree. Recommend the 20K unless a 9K constraint is real.
3. **[OPEN, from card HAL]** Is the 3-chunk latch sequencing hidden inside a
   `BD_DRIVE_CMD` PIO SM, or driven from firmware? Approach B must model whichever
   is real - this must be settled before the sequencing model is written, or the
   model validates the wrong thing.
4. **[OPEN, from card HAL]** IDENT 100 ns window - CPLD (ATF1502) vs
   last-card-in-chain. If a CPLD sits in the path, the latch model (B) and the
   Tang fabric (A) must include it, or the IDENT timing is not what the PCB sees.
5. **[ASSUMPTION]** Effort ratings in §5 (B = Medium, A = Medium-High) are my
   estimate, not measured. The PIO-model fidelity in B1 vs B2 is a real fork:
   B1 (algorithm only) is cheaper but proves less; B2 is closer to the metal.
6. **[OPEN]** Does the wired-OR / open-drain model need to represent **multiple
   cards** on the bus (daisy chain, contention) to be meaningful, or is a single
   card sufficient for pre-PCB validation? The device gate already flagged that
   answering unclaimed reads "races and beats" the Verilog devices - the latch
   model must not reintroduce that at the pin level.

---

*Full path of this doc: `E:\Dev\Ronny\NDModulE\docs\design\BUS-INTERFACE-SIM.md`*
