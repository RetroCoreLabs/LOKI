# PIO bus front-end + the ownership arbiter (anti-collision interlock)

**Status: PLAN + a validated C golden model (updated 2026-07-28).** The C arbiter
(`src/bus/nd_bus_arbiter.c`) and its host test exist and pass (233 checks); the
PIO realisation is a design, not code.

**ARCHITECTURE DECISION — read §2a first.** The arbiter and every FSM (slave,
master, and the `nd_devices` routing) stay **in C**; **PIO is only the tiny
edge-triggered pin capture/drive front-end**. This supersedes the earlier
"arbiter as a PIO `SM_ARB`" idea of §3 (kept as the interlock-reasoning reference,
with the §3.1 pioasm sketch and §5a conformance-vector seam still useful for any
PIO SM that drives the bus). No `.pio` file is written; no Verilog/nd-120 is
touched. This is the PIO half of Phase E — the *optimisation* that replaces the
bit-bang hot path (`nd_bus_gpio.c`) once sequencing is proven.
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

## 2a. ARCHITECTURE (REVISED 2026-07-28) — policy in C, PIO is the pin front-end

**Decision (Ronny):** keep the **arbiter and every FSM in C**, and make PIO only the
**thin, edge-triggered capture/drive front-end**. This supersedes the "put the
arbiter in a PIO SM" plan of §3 (kept below as the interlock-reasoning reference).

**Why this is the stronger split:**
- The whole policy layer is **already written and host-tested in C** — `nd_bus_arbiter`
  (233 checks + adversarial collisions), `nd_bus_slave`, `nd_bus_master`, and the
  **device registry `nd_devices`** (`test_dispatch.c`, `test_bus_integration.c`).
  Re-implementing any of it inside a 32-instruction PIO budget throws that away.
- **PIO can't hold it anyway** (one PIO block = 32 instructions shared, and IRQ
  flags are per-block so tightly-coupled SMs must share a block). The only way to
  respect that is: **PIO does timing, C does policy.**
- The **8 µs bus cycle** gives C ample time to run the FSMs between the fast edges.

**Two corrections, 2026-12-01:**
- **DMA is the exception.** Between the grant and the address there is no time for C, so the
  whole granted cycle runs in PIO; C only queues the word and reads the result. The programs are
  in `src/bus/nd_bus_engine.pio`, design and simulation results in `PIO-BUS-ENGINE.md`. The IOX and
  IDENT answers are played by PIO too, from short scripts that C queues; C decides, PIO times.
- **IRQ flags are not limited to one block on the RP2350.** A state machine can set and wait for
  the flags of the previous or the next PIO block (`irq prev` / `irq next`). The DMA engine uses
  this to spread over three blocks; one block has neither the pins (32, `GPIOBASE` 0 or 16) nor
  the instructions (32) for it.

### The layer stack (all policy in C, all host-tested)

| Layer | Module | Job |
|---|---|---|
| pin front-end | **PIO** (tiny SMs) | capture the cycle off the pins on the bus edges; drive data/strobes on command. No addresses, no thumbwheels, no decisions. |
| handshake | `nd_bus_slave` | IOX-read / IOX-write / IDENT protocol FSM |
| DMA engine | `nd_bus_master` / `nd_dma_engine` | request/grant/address/data master cycle |
| **anti-collision** | `nd_bus_arbiter` | SLAVE vs MASTER ownership of the shared BD (co-exist IOX/IDENT with DMA) |
| **routing** | **`nd_devices`** | dispatch decoded IOX/IDENT to the enabled controller that **claims the address** (base derived from its **thumbwheel**); **multiple instances active at once** (terminals already register 4 at consecutive bases); aggregate `interrupt_bits`; first-answerer IDENT match |
| device logic | NDDeviceCore cores | floppy / SMD / terminal / LP / tape |

So the "route IOX to the right controller by thumbwheel/base, many active" requirement
is **not the arbiter** — it is `nd_devices_dispatch()`, and it already works. Nothing
about it lands in the PIO program.

### PIO SM roles (tiny, same block, IRQ-coordinated by a C-fed FIFO)

| SM | Does | Notes |
|---|---|---|
| **capture** | `wait` BAPR → read the 3 latched chunks → push `{op, 24-bit addr}` to the RX FIFO → IRQ C | reads **RAW** (see inversion rule) |
| **data-phase** | `wait` BDAP/BDRY → capture write-data / present read-data | sequential `wait`s model the phases |
| **`SM_LATCH`** (drive) | pop a command from C's TX FIFO → drive DBUS + pulse the addressed `LE` / `/BD_OE_BUS` | **the single owner of *all* latches**: BD chunks, the ident-code latch, and the **interrupt/config latch** (`LE_INT`) are all just commands. A 3→8 `latch-select` decode (3 pins + strobe → one-of-eight LE) keeps the pin count down. |

Interrupt set/clear, the ident-code drive, and every output write flow through
`SM_LATCH` as FIFO commands; C decides *what*, PIO does the *timing*.

### DBUS is time-multiplexed — what each latch carries

The 8 DBUS wires (GPIO12–19) are **not just data** — they are a shared payload bus,
and **which latch-enable is pulsed selects what the 8 bits mean.** The `latch-select`
(3 bits → a 74x138 3→8 decoder, or the Tang decodes internally) routes the byte to the
addressed register:

| `latch-select` | Strobe | DBUS[7:0] carries | Dir |
|---|---|---|---|
| 0 | `LE_OUT_0` / `/OE_IN_0` | **BD[7:0]** (data chunk, low byte) | out / in |
| 1 | `LE_OUT_1` / `/OE_IN_1` | **BD[15:8]** | out / in |
| 2 | `LE_OUT_2` / `/OE_IN_2` | **BD[23:16]** | out / in |
| 3 | `LE_INT` (config latch) | **the interrupt mask + slow config bits** (below) | out |
| 4–7 | reserved | future (e.g. a status-read latch) | — |

So a "data" write is `latch-select 0/1/2` (three of them build the 24-bit BD word);
an **interrupt / config** write is `latch-select 3` with a completely different byte
meaning. The DBUS wires are identical — only the pulsed strobe differs.

**The interrupt / config-latch byte (`latch-select 3`, `LE_INT`):**

| bit | signal | meaning (1 = assert / active) |
|---|---|---|
| 0 | `BINT10` | assert level-10 interrupt |
| 1 | `BINT11` | assert level-11 interrupt |
| 2 | `BINT12` | assert level-12 interrupt |
| 3 | `BINT13` | assert level-13 interrupt |
| 4 | `OE_DAISY_GRANT` | break the grant daisy (if the daisy is latched, not direct) |
| 5 | `OE_DAISY_IDENT` | break the IDENT daisy |
| 6–7 | reserved | future slow config (never per-cycle handshake bits) |

**Polarity:** the byte is written as the **logical intent** (1 = assert). The drive
stage applies the same active-low mapping BD uses (`~` for BINT/daisy, which are
active-low wired-OR lines) — so, like BD, **C works in logical values and the invert
happens at the pin/latch, in one place** (see the inversion rule below).

**What may NOT ride this latch:** only *slow, rarely-changing* outputs. The live
handshake drives (`BAPR/BDRY/BINPUT/BDAP/BREQ _OUT`) and the latch-control lines
(`/OE_IN`, `LE_OUT`, `/BD_OE_BUS`) stay **dedicated pins** — they toggle *during* a
cycle, and DBUS is busy with data then.

**Command word (C → `SM_LATCH` TX FIFO):**

```
 bits [11]    R/W        0 = write (drive DBUS, pulse the selected LE)
                         1 = read  (enable the selected /OE, capture DBUS -> RX FIFO)
 bits [10:8]  latch-select   0..7 (decoded to one LE/OE)
 bits [7:0]   DBUS payload   write data (ignored on read)
```

So "assert interrupt level 12" is one FIFO word: `{R/W=0, sel=3, data=mask|0x04}` →
`SM_LATCH` drives the mask on DBUS and pulses `LE_INT`, arbitrated to a bus-idle
window by the arbiter (`OWN_CFG`). One uniform path for BD chunks, ident codes,
interrupts, and any future latched config.

### Interrupts, IDENT, DMA — where each lives

- **DMA co-exist:** `nd_bus_arbiter` (SLAVE ⟂ MASTER). Never both driving BD.
- **IDENT (incoming poll):** `nd_bus_slave` runs the handshake under SLAVE ownership;
  `nd_devices` routes the poll to the device whose **level + thumbwheel** match and
  drives its identity code (via `SM_LATCH`).
- **Interrupt setting:** device cores raise `interrupt_bits`; `nd_devices` aggregates;
  C writes the 4-bit mask to the interrupt/config latch (`LE_INT`) — the pin-saving
  option (see TANG-RIG-PIN-BUDGET.STALE.md). Direct BINT pins remain the alternative.

### Safety without a hardware interlock

With the arbiter in C, the guarantee is a C invariant, not a PIO `wait irq`. Keep it
sound by: **C only ever issues a drive command when `nd_bus_arbiter` says it owns the
bus** (that arbiter is the host-tested one). Optional 1–2-instruction PIO guard: the
drive SM refuses `/BD_OE_BUS` while an incoming BAPR-from-CPU strobe is active. Start
with the C invariant; add the guard only if the rig shows a real need.

### Inversion rule (verified against nd_bus_gpio.c / nd_bus_slave.c)

- The **8-bit DBUS reads in one op** (`gpio_get_all()>>12 & 0xFF`), natural order
  (DBUS0=GPIO12→bit0 … DBUS7=GPIO19→bit7).
- The **574/245 DBUS buffers are non-inverting**, so the raw byte is the active-low
  **wire level**; the logical `~` inversion is done **in C** (`nd_bus_slave`).
- **Rule: PIO reads/writes RAW; C owns the `~`.** Moving the invert into PIO/pads is
  possible (per-pin `GPIOx_CTRL.INOVER`/`OUTOVER`, free in the IO block, or PIO
  `MOV ~`) **but** (a) it would double-invert unless the `~` is removed from the shared
  portable core (which also feeds the nd-120 gate), and (b) **DBUS (non-inverting) and
  the trigger sniffs (74LVC14 inverting) have opposite polarity**, so any hardware
  invert must be **per-pin**, not a blanket word invert. **[TODO(hw)]** confirm the
  sniff-buffer part — `74LVC17` (non-inverting Schmitt) is very likely what's intended,
  not `74LVC14`.

### PIO ↔ C seam

RX FIFO(s): captured `{op, addr, data}` → C. TX FIFO: C's drive/latch commands →
`SM_LATCH`. C runs slave/master/arbiter/`nd_devices` between FIFO events. This is the
same "non-blocking SPSC seam" discipline the core-0/core-1 split already uses.

---

## 3. Mapping the arbiter into PIO (the interlock)

> **SUPERSEDED for arbiter placement by §2a** (arbiter stays in C; PIO is the pin
> front-end). Kept below because the `wait irq` interlock reasoning and the
> conformance-vector idea still apply to any PIO SM that drives the bus.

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
| `SM_IDENT` | drive the ident code, then BDRY, on OUTIDENT (no BINPUT, no BINACK) | `wait 1 irq OWN_SLAVE` |

**Two grant flags, mutually exclusive by construction.** `SM_ARB` is the only SM
that touches GPIO32 and the only SM that sets `OWN_SLAVE`/`OWN_MASTER`, and it
never sets both. So:

- a DMA drive that tries to fire during a slave cycle stalls on `wait OWN_MASTER`
  (never set while `OWN_SLAVE` is) — the transceiver stays off;
- a slave answer during a DMA burst stalls the same way.

The C `nd_bus_arbiter` is the **executable specification** of `SM_ARB`: the PIO
program must produce the same ownership decisions for the same event stream. The
host test becomes the conformance vector set for the PIO port (feed the same
scenarios, diff the `OWN_*`/`/BD_OE_BUS` timeline — see §5a).

### 3.1 `SM_ARB` as pioasm — a control-flow sketch (UNVALIDATED design)

> **Status: design, not built.** No `.pio` is compiled and this is NOT wired into
> firmware. It is the pioasm mirror of `nd_bus_arbiter.c`'s three-state FSM, written
> so it can be reviewed against the C golden model *before* anyone commits PIO
> instructions. Input **sourcing** (how each SM reads the other clients' intents)
> is the genuinely open part — see the `[ASSUMPTION]` notes and §6.3.

The C FSM (`nd_bus_arbiter_step`) is level-based on two ownership inputs —
`slave_active` and `master_want_bus`/`master_active` — with SLAVE winning an IDLE
tie. Mapped to PIO, `SM_ARB` reads those two levels and publishes exactly one of
two mutually-exclusive grant flags. The realisation of the *drive gating*
(`bd_oe_enable = owner && that-owner's-drive_bd`) stays in the drive SMs: they
`wait` on the grant flag, then apply their own `drive_bd` intent — so the C
product `owner && drive_bd` becomes `flag-set AND drive-SM-runs`, the same AND,
now enforced physically.

```
; SM_ARB — ownership referee. Mirrors nd_bus_arbiter.c states IDLE/SLAVE/MASTER.
; Grant flags (PIO IRQ, block-shared): IRQ_OWN_SLAVE=6, IRQ_OWN_MASTER=7.
; [ASSUMPTION] the two ownership levels are presented on two GPIs this SM can test:
;   IN pin 0 = slave_active   (raised by SM_SIGNAL when a claimed cycle is live)
;   IN pin 1 = master_want_bus (raised by SM_DMA while it has a word to move)
; master_active is folded into master_want_bus for the hold rule (see NOTE below).
.program sm_arb
idle:
    irq clear IRQ_OWN_SLAVE          ; NONE owns -> neither flag set (C: IDLE arm)
    irq clear IRQ_OWN_MASTER
    mov  osr, pins                   ; sample {master_want_bus, slave_active}
    jmp  pin, to_slave               ; JMP-PIN = slave_active -> SLAVE wins the tie
    ; slave_active low: test master_want_bus (bit 1 of the sampled word)
    out  x, 1                        ; discard slave bit (already tested via JMP-PIN)
    out  x, 1                        ; x = master_want_bus
    jmp  !x, idle                    ; nobody wants it -> stay IDLE
    ; fallthrough -> MASTER
master:
    irq set  IRQ_OWN_MASTER          ; grant MASTER (C: STATE_MASTER)
m_hold:
    jmp  pin, m_preempt_note         ; slave_active during our cycle = anomaly (§4)
    mov  osr, pins
    out  x, 2                        ; x bit1 = master_want_bus
    jmp  !x, drop_master             ; !master_active && !want -> release (C hold rule)
    jmp  m_hold
drop_master:
    irq clear IRQ_OWN_MASTER
    jmp  idle
to_slave:
    irq set  IRQ_OWN_SLAVE           ; grant SLAVE (C: STATE_SLAVE)
s_hold:
    jmp  pin, s_hold                 ; slave_active still high -> hold
    irq clear IRQ_OWN_SLAVE          ; cycle done -> release
    jmp  idle
m_preempt_note:
    ; The interlock still protects the bus (OWN_SLAVE never set here, so no slave
    ; drive can fire); this label is only where firmware would count
    ; anomaly_missed_iox. Falls back into the hold loop.
    jmp  m_hold
```

> **NOTE — `master_active` vs `master_want_bus`.** The C code holds MASTER until
> `!master_active && !master_want_bus`, deliberately spanning the re-request gap
> between granted words (§4). The sketch folds both into the single
> `master_want_bus` GPI on the assumption that `SM_DMA` keeps that line high across
> its own burst (asserting it from grant through the last word's release). If the
> DMA sequencer instead drops it between words, `SM_ARB` needs a *second* input
> (`master_active`) and the `jmp !x` becomes a two-condition test — an OR that PIO
> cannot do in one instruction, forcing either an extra GPI-combining gate upstream
> or a small state variable. **This is the load-bearing open question for the port
> and must be resolved on the rig, not guessed.**

The drive-side interlock is trivial and is where the guarantee becomes physical:

```
; SM_DMA — may drive the bus ONLY after MASTER is granted.
.program sm_dma
    wait 1 irq IRQ_OWN_MASTER        ; stall until SM_ARB grants us (hardware lock)
    ; ... now safe: drive address on BD, pulse /BD_OE_BUS, run the master micro-seq

; SM_IDENT / SM_DRIVE — may drive a slave answer ONLY after SLAVE is granted.
.program sm_drive
    wait 1 irq IRQ_OWN_SLAVE         ; stall until SM_ARB grants us
    ; ... now safe: load the 3 output latches, pulse /BD_OE_BUS for the read/ident
```

Because `SM_ARB` never sets both flags (it is in exactly one of IDLE/SLAVE/MASTER
and each arm sets at most one), a `wait 1 irq OWN_MASTER` in `SM_DMA` and a
`wait 1 irq OWN_SLAVE` in `SM_DRIVE` can never both fall through in the same
window — the identical exclusion the C `invariant_ok()` asserts, now impossible to
violate from a C bug because no C runs on the drive path.

---

## 4. Grant / daisy timing (why the anomaly window is tiny)

Becoming master is not instantaneous: we assert `BREQ`, the grant propagates down
the `INGRANT` daisy chain, and the `BMEM` leading edge freezes the request
(one word per allocation — see `ND-100-BUS-PROTOCOL.md` §6.7 and `nd_bus_master.c`).
The arbiter enters `MASTER` "armed" the moment the engine wants the bus, but
`master_drive_bd` (hence `/BD_OE_BUS`) only asserts once `nd_bus_master` reaches
its address/data phases — i.e. after the grant. During the request latency the
arbiter owns the bus logically (locking out the slave) but drives nothing.

**On the real pins (`nd_bus_gpio.c`, 2026-12-01) "wants the bus" starts later:**
`master_want_bus` is true from the moment a grant is ours (the grant chain gate
says so), not from the request. A controller can wait a long time for a grant, and
during that wait the CPU still runs IOX and IDENT cycles to us that must be
answered. When the grant is ours no CPU cycle is running, so the slave is idle and
the master gets the bus on the next poll; the master is shown the grant only after
the arbiter has said `master_go`. See `BUS-GLUE-LOGIC.md` "DMA cycle on the real
pins".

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

## 5a. Conformance vectors — how the PIO port is proven against the C model

The port is only trustworthy if its ownership timeline is *identical* to the C
golden model's for the same event stream. The mechanism (concrete, host-side, no
hardware):

1. **Export from the C test.** Extend `test/host/test_bus_arbiter.c` (or a sibling)
   with a mode that, for each scenario, dumps one line per step:
   `step, slave_active, master_want_bus, master_active, bapr_fall_at_us ->
   owner, bd_oe_enable, ctrl_drive_enable, master_go, anomaly_missed_iox`.
   That table IS the specification — it is produced by the exact code that already
   passes 128 checks, so it needs no separate blessing.
2. **The PIO port replays it.** Drive `SM_ARB`'s two input GPIs from the recorded
   `slave_active`/`master_want_bus` columns (a simple stimulus SM or the CPU
   feeding the pins in a bring-up harness), sample `OWN_SLAVE`/`OWN_MASTER` and the
   `/BD_OE_BUS` line each step, and diff the observed `owner`/`bd_oe` against the
   recorded columns. Any divergence is a port bug, pinned to a step.
3. **Where it runs.** First in simPico/Verilator (Tier 1, `TANG-LATCH-EMULATION.md`)
   against the emulated latch layer, then on the Tang rig (Tier 2). The vector file
   is the same in both — it is the contract, not the harness.

Note the input **compression**: the C model consumes several intent bits, but the
*ownership* decision depends only on `slave_active` and the master's want/active
levels; the per-owner `drive_bd`/`drive_ctrl` bits are applied by the drive SMs,
not `SM_ARB`. So the vector set for `SM_ARB` proper is the 2–3 ownership columns;
the drive-gating (`bd_oe = owner && drive_bd`) is proven separately by observing
that `/BD_OE_BUS` never asserts without the matching grant flag — the physical
restatement of `invariant_ok()`.

**DONE (2026-07-26).** `test/host/test_bus_arbiter.c` now carries a frozen
conformance-vector table (`VEC[]`, 15 scripted steps covering a full slave cycle,
a full master cycle incl. the read-data phase and the late-IOX anomaly, the IDLE
tie, the one-idle-gap hand-off, and an orthogonal interrupt). Two uses:
- **CTest run** replays the script and checks every output field against the
  golden, so any change to the ownership timeline fails here first (233 checks).
- **`host_bus_arbiter --emit-vectors`** prints the CSV contract to stdout
  (`step,tag,inputs... -> owner,bd_oe,ctrl,master_go,anomaly,int_drive`) — the
  artifact the PIO port replays and diffs against. Regenerate it (redirect to a
  file) only after an *intended* behaviour change.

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
