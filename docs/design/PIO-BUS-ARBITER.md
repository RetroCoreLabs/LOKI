# PIO bus front-end + the ownership arbiter (anti-collision interlock)

**Status: PLAN + a validated C golden model (2026-07-26).** The C arbiter
(`src/bus/nd_bus_arbiter.c`) and its host test exist and pass (128 checks); the
PIO realisation below is a design, not code. No `.pio` file is written; no
Verilog/nd-120 is touched. This is the PIO half of Phase E — the *optimisation*
that replaces the bit-bang hot path (`nd_bus_gpio.c`) once sequencing is proven.
Prereqs read: `PHASE-E-PIO-BACKEND.md`, `ND-100-BUS-PROTOCOL.md`,
`TANG-LATCH-EMULATION.md`, `nd_bus_pins.h`.

---

## 1. The problem the arbiter solves

The card drives the shared ND bus in two roles that must never overlap:

- **SLAVE** — answering a CPU-initiated cycle: IOX-read data, an IDENT code, or
  the BDRY/BDAP/BINPUT handshake of an IOX write.
- **MASTER** — running our own DMA cycle after a bus grant: drive the address,
  then drive the write word (or read the next phase).

`nd_bus_slave.c` and `nd_bus_master.c` each know their own protocol and **nothing
about the other**. Without a referee, both can independently decide to enable the
BD transceiver (`/BD_OE_BUS`, the 74LVT245) — a DMA write stomping an incoming
IOX, or an IOX answer corrupting a DMA burst. On a real ND-100 backplane that is
bus contention, rated *Critical*.

**The requirement (Ronny):** make it *impossible* to drive the ND bus without
holding the right to — the correct handshake context for an IOX answer, or a
granted DMA phase — and impossible for DMA and an incoming IOX to collide.

---

## 2. The arbiter — one referee, gated drives (BUILT + VALIDATED)

`nd_bus_arbiter` is a tiny ownership FSM that sits ABOVE the slave and master and
is the **only** place the drive enables are computed. States: `IDLE`, `SLAVE`,
`MASTER`. Every step it (1) advances ownership from the two clients' "active"
flags, then (2) gates `/BD_OE_BUS` and the control-line drivers to the current
owner's own request — nothing is driven in `IDLE`.

The safety property, true by construction:

```
 bd_oe_enable = (owner==SLAVE && slave_drive_bd)      // read / ident
             || (owner==MASTER && master_drive_bd)    // address / data-out
             // ...and NOTHING otherwise
```

There is no code path that enables a drive without an owner, so a slave response
and a master cycle can never reach the transceiver together.

**Policy (documented, tested):**
- On an IDLE tie (a slave cycle *and* a DMA request in the same step) the **SLAVE
  wins** — answering the CPU is never deferred behind our own DMA; the request
  waits one cycle.
- Once **MASTER**, a late IOX addressed at us cannot be answered (we hold the
  bus). That is **flagged** (`anomaly_missed_iox`), never driven into a collision.
  Real grant timing (§4) keeps that window tiny; the flag makes any occurrence
  visible instead of silent.

**Validation — `test/host/test_bus_arbiter.c`, 128 checks, green.** An invariant
checker runs after *every* step (arbiter invariant + "slave and master never both
reach BD"), across: IOX read, IOX write (accept, BD never enabled), IDENT, DMA
write (with grant latency), DMA read (drives address, NOT read-data), interrupt
(orthogonal — never takes the bus), grant-vs-slave (DMA waits behind an IOX), and
two adversarial cases — a rogue master screaming for the bus throughout an IOX,
and a late IOX arriving mid-DMA. Both collision cases confirm the out-of-turn
driver is refused every step.

Interrupts (`BINT10..13`) are their own open-drain wires; they never touch BD, so
the arbiter passes them straight through — asserting an interrupt takes no
ownership.

---

## 3. Mapping the arbiter into PIO (the interlock)

Today the arbiter is C, called each iteration by the core-1 loop. The **preferred
end state (Ronny)** is for the interlock to live in PIO with inter-SM signalling,
so the guarantee is *hardware*, not a C invariant that a firmware bug could break.

RP2350 PIO gives us the primitives: each PIO block has **4 state machines** and
**8 shared IRQ flags**; an SM can `irq set`/`irq clear` a flag and another SM can
`wait 1 irq <n>` — stalling until it is set. That `wait` is the interlock: a drive
SM physically cannot advance to its `set pins`/`/BD_OE_BUS` instruction until the
arbiter SM has granted its flag.

Proposed allocation (extends the SM plan in `PHASE-E-PIO-BACKEND.md`):

| SM | Role | Interlock |
|----|------|-----------|
| `SM_SIGNAL` | watch trigger bits (GPIO20–23), raise IRQ4 (addr/BAPR) / IRQ5 (data) | source of the events the arbiter consumes |
| `SM_ADDR` / `SM_DATA` | capture the 24-bit address / 16-bit data into RX FIFOs | read-only; no bus drive |
| **`SM_ARB`** | **the ownership FSM** — owns `/BD_OE_BUS` (GPIO32) and the two grant flags | sets `IRQ_OWN_SLAVE` / `IRQ_OWN_MASTER`; clears both in IDLE |
| `SM_DRIVE` | load the 3 output latches + pulse `/BD_OE_BUS` | `wait 1 irq OWN_*` **before** enabling the 245 |
| `SM_DMA` | run the master address/data micro-sequence | `wait 1 irq OWN_MASTER`; asserts BREQ only when armed |
| `SM_IDENT` | drive the ident code + BINPUT on OUTIDENT | `wait 1 irq OWN_SLAVE` |

**Two grant flags, mutually exclusive by construction.** `SM_ARB` is the only SM
that touches GPIO32 and the only SM that sets `OWN_SLAVE`/`OWN_MASTER`, and it
never sets both. So:

- a DMA drive that tries to fire during a slave cycle stalls on `wait OWN_MASTER`
  (never set while `OWN_SLAVE` is) — the transceiver stays off;
- a slave answer during a DMA burst stalls the same way.

The C `nd_bus_arbiter` is the **executable specification** of `SM_ARB`: the PIO
program must produce the same ownership decisions for the same event stream. The
host test becomes the conformance vector set for the PIO port (feed the same
scenarios, diff the `OWN_*`/`/BD_OE_BUS` timeline).

---

## 4. Grant / daisy timing (why the anomaly window is tiny)

Becoming master is not instantaneous: we assert `BREQ`, the grant propagates down
the `INGRANT` daisy chain, and the `BMEM` leading edge freezes the request
(one word per allocation — see `ND-100-BUS-PROTOCOL.md` §6.7 and `nd_bus_master.c`).
The arbiter enters `MASTER` "armed" the moment the engine wants the bus, but
`master_drive_bd` (hence `/BD_OE_BUS`) only asserts once `nd_bus_master` reaches
its address/data phases — i.e. after the grant. During the request latency the
arbiter owns the bus logically (locking out the slave) but drives nothing.

`nd_bus_master` already models req→grant→data with a timeout and a min-gap; the
arbiter does **not** re-implement grant — it supervises cross-exclusion and the
physical enable. Keeping that split is deliberate: two small proven FSMs beat one
big one. **[OPEN]** the exact BREQ-hold / early-re-request policy for back-to-back
DMA words is `nd_bus_master`'s config (`early_rereq`, `min_gap_ticks`); confirm on
the rig that a burst does not momentarily drop `MASTER` and admit a slave cycle
(the arbiter holds `MASTER` until the engine is idle *and* no longer wants the bus
precisely to prevent this — but the tick alignment needs hardware).

---

## 5. Migration path (each step independently testable)

1. **DONE — C golden model.** `nd_bus_arbiter` + 128-check host test. No wiring yet
   (it is not called from the loop): behaviour is frozen and proven first.
2. **Composition validated (2026-07-26) — `test/host/test_bus_arbiter_integration.c`,
   45 checks, green.** It derives the arbiter inputs from the *real* `nd_bus_slave`
   and `nd_bus_master` state (`arb_from_slave` / `arb_from_master` — the exact glue
   the core-1 loop will reuse) and checks the invariant across a real IOX read with
   a DMA pending (master held off the whole cycle, then handed over), a real granted
   DMA write word, and a slave cycle intruding mid-DMA (refused + flagged). What
   remains is the firmware edit itself: gate `nd_bus_gpio`'s `/BD_OE_BUS` + control
   drives through `owner`/`bd_oe_enable` and run `nd_bus_master` only when
   `master_go`, in `nd_busloop.c`. **Firmware-only, no nd-120.**

   **WIRED (2026-07-26).** `nd_bus_gpio_poll` now derives the slave intents and
   steps `nd_bus_arbiter`; the BD transceiver + control lines are driven only when
   the arbiter grants ownership (`bd_oe_enable` / `ctrl_drive_enable`). Behaviour-
   preserving today because the **master side is dormant** — there is no real-pins
   DMA master yet (`master_*` fed as false; the virtual `nd_bus_master_hal` path has
   its own memory and never touches these pins). Compiles for ARM with
   `NDM_ENABLE_BUSGPIO=ON`; `host_bus_gpio` still green (19 checks). When the
   real-pins DMA-master backend lands it feeds its intents into the same arbiter and
   the interlock becomes load-bearing with no change above this seam.
3. **simPico (Tier 1).** Co-simulate the wired C against the emulated latch layer
   + CPU RTL in Verilator (`TANG-LATCH-EMULATION.md`) — proves the arbiter against
   real IOX/DMA traffic from the actual CPU. nd-120, deferred.
4. **PIO port (the optimisation).** Implement `SM_ARB` + the `wait irq` interlocks;
   validate the PIO ownership timeline against the C model's conformance vectors,
   then on the Tang rig. Deferred until 2–3 are solid.

---

## 6. Open questions (do not guess)

1. **Control-line ownership granularity.** The arbiter currently grants "all
   control drive" to the owner. Confirm no ND cycle legitimately needs the slave
   to drive one control line while the master drives another (they shouldn't
   overlap by role, but verify against `ND-100-BUS-PROTOCOL.md`).
2. **`anomaly_missed_iox` handling.** Flagged today. Does the CPU retry an IOX that
   went unanswered during our DMA, or must we ensure DMA never holds the bus across
   an IOX to our own address range? Needs the I/O-system manual + rig observation.
3. **PIO instruction budget.** `SM_ARB` + the drive/DMA/ident SMs must fit one PIO
   block's 32 instructions (shared). If tight, split across both PIO blocks and
   signal via the inter-block IRQs — confirm the RP2350 allows the needed IRQ
   routing.
4. **Grant-hold across a DMA burst** — see §4 `[OPEN]`.

See also: `PHASE-E-PIO-BACKEND.md` (SM allocation, safety pull-downs),
`nd_bus_arbiter.h` (the interface these questions constrain).
