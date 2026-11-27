# Phase E — the real-pins bus backend (gpio → PIO)

**Status: SCAFFOLD, UNVALIDATED ON HARDWARE (2026-07-19).** No ND-bus pin is
wired yet. This document + the code it references are the *starting point* for
hardware bring-up, written from `CONTROLLER-DESIGN.md` and
`ND-100-BUS-C-CONNECTOR.md`. Every timing/edge/field decision that needs real
silicon is marked **TODO(hw)** — do not treat any of it as proven.

The artifacts (paths relative to the repo root):
- [`src/hal/rp2350-card/nd_bus_pins.h`](../../src/hal/rp2350-card/nd_bus_pins.h) — the definitive pin map as constants.
- [`src/bus/nd_bus_gpio.c`](../../src/bus/nd_bus_gpio.c) / `.h` — the bit-banged backend behind the seam.
- [`CMakeLists.txt`](../../CMakeLists.txt) — option `NDM_ENABLE_BUSGPIO` (default **OFF**).

## Why this exists / where it fits

Phase A–D built and validated everything *above* the `nd_bus_transport` seam
(`sample()`/`drive()`) with **no pins**, using the virtual harness. Phase E swaps
the virtual backend for one that talks to the physical bus. **Nothing above the
seam changes** — the device cores, dispatch, terminals, storage all stay put.

The pivot (2026-07-19) established the division of labour: **PIO owns the
time-critical signalling** (50 ns address latch, 100 ns IDENT drive — windows no
CPU loop can meet), and the bus-loop task only ever works at the ~8 µs bus-cycle
scale. Phase E is where that PIO front-end gets built.

## Two-step implementation: bit-bang first, PIO second

The doc frames PIO as the **optimisation** ("Why PIO Can Replace Hardware
Latches"), not the starting point. So Phase E is staged:

1. **Bit-bang backend (`nd_bus_gpio.c`, done as scaffold).** Plain `gpio_get`/
   `gpio_put` implementing the doc's Read/Write Sequences. Too slow for full bus
   speed, but the Tang-20K rig is **clocked slow on purpose** (it proves
   *sequencing*, not timing — see the skill's rig notes). This is the vehicle to
   prove the protocol logic end-to-end before optimising.
2. **PIO backend (later).** Replace the bit-bang hot path with the PIO state
   machines below. Same seam; the device layer never notices.

## Bring-up ladder (each rung is a firmware stage + a rig test)

| Rung | Proves | Backend path | Rig |
|------|--------|--------------|-----|
| 1. sniff | capture: read BD + triggers, drive NOTHING | `nd_bus_gpio_init` + `gpio_sample` address capture | Tang exerciser drives an address, we read it back over UART |
| 2. IOX read | we answer a CPU read | `gpio_drive` BUS_IOX_READ (implemented) | exerciser IOX-reads our register, checks data |
| 3. IOX write | we decode a CPU write | `gpio_sample` /BIOXE data-phase capture (**TODO hw**) | exerciser IOX-writes, we echo via UART |
| 4. IDENT | daisy capture + ident drive | `gpio_drive` BUS_IDENT (**TODO hw**) | exerciser IDENTs a level we hold pending |
| 5. DMA | bus-master cycles | `gpio_drive` BUS_DMA / SM3 (**TODO hw**) | exerciser grants, we read/write RAM |

`nd-bus-test` (model on `fpga/tang-nano-20k/sd-fat-test/`) is the exerciser +
UART menu that drives these — the same twin that runs on Verilator and silicon.

> **NOTE (2026-07-25) — the Tang's role is being reconsidered.** This ladder frames
> the Tang as an *exerciser* (Tang pokes the Pico). A stronger approach is under
> proposal: the Tang runs the **real ND-100 CPU RTL** plus an **emulated latch
> layer** standing in for the board's 74LVC574/245/125/07 glue, so the Pico drives
> its own (modelled) hardware against the actual CPU — and the same latch model can
> be co-simulated in Verilator with the real `nd_bus_gpio.c` (a "simPico" DPI
> driver), giving a no-hardware Tier-1 test. See
> `docs/design/TANG-LATCH-EMULATION.md`. If adopted, this ladder's rig rows change
> from "exerciser drives us" to "Tang = CPU RTL + latch shim." Not editing the rows
> until that plan is approved.

## PIO state-machine plan (the optimisation, from CONTROLLER-DESIGN.md)

Locked-in allocation (doc §"Suggested PIO state machine allocation" / §"PIO
Capture: Three State Machines"):

| SM | Role |
|----|------|
| SM_SIGNAL | watch the 4 trigger bits (GPIO20–23), raise IRQ4 (addr, /BAPR) / IRQ5 (data, /BIOXE·/BDAP·/BDRY) |
| SM_ADDR | on IRQ4, read the 24-bit address (3 chunks via /OE_IN_0..2) → RX FIFO → DMA |
| SM_DATA | on IRQ5, read 16-bit data → RX FIFO |
| SM_DMA | bus-master DMA cycle generator (BREQ→INGRANT→addr→data) |
| SM_IDENT | IDENT response (with the pending-levels mask, below) |
| SM_INT | drive /BINT 10–13 with proper timing (or plain GPIO — the bit-bang does GPIO) |

**The load-bearing invariant:** GPIO12–23 is ONE contiguous 12-bit block so a
single `IN PINS, 12` reads DBUS(8) + triggers(4) atomically (~7 ns). Never split
it across the GPIO31→32 bank boundary. (See `nd_bus_pins.h`.)

**IDENT SM — one SM + a 4-bit pending mask** (locked-in, doc §"IDENT State
Machine"): firmware updates a 4-bit "levels I have pending" mask only when its
interrupt state changes (rare). On /BAPR for an IDENT: mask==0 → do nothing
(hardware 74LVC125 forwards INIDENT in ~3–5 ns); mask hit → break the chain
(`/OE_DAISY_IDENT`, GPIO47), drive ident code + /BDRY. The mask IS the
BAPR-frozen interrupt status the bus spec (`STOPIDENT`) requires — the obvious
race is the specified behaviour, by construction.

## Open questions to resolve ON HARDWARE (do not guess)

1. **BD drive chunking abstraction.** The doc's `dma_read`/`dma_write` present a
   full 24-bit value in one op, but the hardware is 8-bit latched (3 chunks via
   LE_OUT_0/1/2 + `/BD_OE_BUS`). Whether a single `BD_DRIVE_CMD` PIO command
   hides the chunking, or the C side does 3 loads, is **not stated** — pin down
   before writing the PIO drive SM. (The bit-bang backend does the 3 chunks in
   C, so this only blocks the PIO step.)
2. **LE_OUT edge polarity** on the 74LVC574 output latches (rising vs the doc's
   "HIGH-LOW" phrasing). `bd_drive24()` currently pulses LOW→HIGH→LOW.
3. **IDENT level field** — which BD bits carry the level (assumed BD0–5 / low 6
   bits in `gpio_sample`).
4. **/BDRY handshake vs fixed delay** — `gpio_drive` currently holds /BDRY for a
   `busy_wait_us(2)` placeholder; real release should track the CPU handshake
   (/BINACK or /BDRY trailing edge).
5. **IOX write data-phase capture** — reading write data reliably needs the
   phase-2 wait after /BAPR (for /BIOXE); the scaffold returns `wdata=0` for
   writes until this is validated.

## Safety (E9 / A2 silicon — already in the skill)

- Fail-safe pull-**downs** (`/OE_DAISY_*`, `BUS_DRIVE_OK`) must be **4.7 kΩ, not
  10 kΩ**, or A2's E9 latch-up leaves the bus drivers/daisy in the wrong state
  at reset. `nd_bus_gpio_init()` sets safe states in firmware, but firmware runs
  *after* reset — the resistors are the reset-time guarantee.
- `nd_bus_gpio_init()` powers up with all drivers OFF (`/BD_OE_BUS` HIGH), all
  interrupts released, daisy pass-through ENABLED, latches inactive.

## What is done vs not

- **Done (compiles, `NDM_ENABLE_BUSGPIO` OFF by default):** pin map header;
  GPIO init to safe states; 3-chunk bit-bang BD read; 3-chunk BD load + drive
  enable/release; BINT drive; daisy/OE control; the seam `sample()`/`drive()`
  framework with the IOX-read answer path.
- **TODO(hw):** IOX-write data-phase capture, IDENT capture+drive, DMA master,
  the /BDRY handshake, and the whole PIO optimisation. All gated on the rig.
