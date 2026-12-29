# ND-100 Bus Scenarios — how the RP2350 card handles each cycle

This document explains, **from the Pi Pico's (RP2350) point of view**, how the NDModulE
bus interface handles every kind of ND-100 bus cycle. Each scenario carries a
`sequenceDiagram` (the signal/message exchange) and a `flowchart TD` (the decision /
edge-handling flow).

Everything here is grounded in the actual firmware source. Where a claim is inference
rather than something the code states, it is tagged **[ASSUMPTION]**. When code and a
design doc disagree, the **code wins** and the discrepancy is noted.

Primary sources (read for this doc):

- `src/bus/nd_bus_slave.h` / `src/bus/nd_bus_slave.c` — IOX read/write + IDENT handshake FSM.
- `src/bus/nd_bus_master.h` / `src/bus/nd_bus_master.c` — DMA master request/grant/data FSM.
- `src/bus/nd_bus_arbiter.h` / `src/bus/nd_bus_arbiter.c` — ownership arbiter (anti-collision).
- `src/bus/nd_bus_gpio.h` / `src/bus/nd_bus_gpio.c` — real-pins backend (bit-banged, UNVALIDATED).
- `src/bus/nd_bus_master_hal.c` — virtual BCU+memory co-sim that drives `nd_bus_master`.
- `src/bus/nd_busloop.c` — the core-1 loop that ties it together.
- `src/hal/rp2350-card/nd_bus_pins.h` — the GPIO pin map + latch/driver front-end.
- `docs/BUS-PROTOCOL.md (was ND-100-BUS-PROTOCOL.md)` — the wire-protocol reference the C ports cite.

**Who calls the handshake.** The polled backend (`nd_bus_gpio.c`) calls it from the bus loop. The PIO
engine (`nd_bus_pio.c`) calls it from interrupts, one step each. A register access, an IDENT, the next
DMA word and a master clear are done inside that interrupt, whatever the disc task is doing: **nothing on
the bus waits for disc work**. The controllers' work and the SD card are on core 0, in two tasks. The two cores
share the controllers' data under one lock (`nd_dev_lock.c`), held for a few stores at a time.
The steps and the C states: `docs/PIO-BUS-ENGINE.md`, "An IOX cycle to us" and "The interrupts".

```mermaid
flowchart TD
    CAUSE["BIOXE, BINIDENT or BMCL fell<br/>address or data read<br/>answer or DMA cycle ended"] --> STEP["interrupt on core 1:<br/>one step of the C state machine"]
    STEP --> ASK{"device needed?"}
    ASK -->|"no"| QUEUE["queue the next PIO step"]
    ASK -->|"read, write or IDENT"| DO["the controller at that address<br/>does it now, in the interrupt"] --> QUEUE
    STEP -->|"our DMA word ended"| WORD["store it, start the next word<br/>of the same request"]
    STEP -->|"BMCL"| CLEAR["bus released,<br/>every controller cleared"]
```

A command that needs the disc, from the GO to the interrupt:

```mermaid
sequenceDiagram
    participant ND as ND-100
    participant BUS as Bus side (core 1, interrupt)
    participant DISC as Disc side (core 0, disc task)
    participant SD as SD card (core 0, service task)
    ND->>BUS: IOX write, GO
    BUS-->>ND: answered, the command is noted
    BUS->>DISC: wakes it
    DISC->>DISC: next tick sees the GO
    DISC->>SD: sector request, wakes the service task
    ND->>BUS: IOX read, status
    BUS-->>ND: busy, answered at once
    SD->>DISC: sector is in the buffer, wakes it
    DISC->>BUS: DMA request with the controller's own buffer
    BUS->>ND: DMA words, one after the other
    BUS->>DISC: all words moved, wakes it
    DISC->>BUS: status ready, interrupt wanted
    BUS->>ND: BINT
```

---

## 1. Signal legend / conventions

The whole codebase uses an **active-low, `*_n` naming** convention. This is stated
verbatim in `nd_bus_slave.h` (banner, "SIGNAL CONVENTION") and `nd_bus_master.h`:

> every `*_n` field carries the raw wire LEVEL, active low —
> **true (1) = released / inactive / high**, **false (0) = ASSERTED / low**.

So "BAPR asserted" means `bapr_n == false`. An **edge** is detected against the previous
sampled level; an active-low line *falls* when it goes released→asserted
(`prev == true && now == false`) — see `nd_bus_slave.c: bapr_fall` etc.

The bus data lines are **inverted** too: BD is captured as `~raw` and driven as `~value`;
the released/idle BD value is `0xFFFFFF` (`ND_BUS_RELEASED`, `nd_bus_slave.c:16`,
`nd_bus_master.c:16`).

| Signal (`*_n`) | Meaning | Who drives it (in these scenarios) | Notes |
|---|---|---|---|
| `bapr_n` | **B**us **A**ddress **PR**esent (**wired-OR**) | CPU (slave cycles) / us (DMA master) | falling edge = capture the 24-bit address |
| `bioxe_n` | **B**us **IOX** **E**xecute | CPU | opens the IOX data phase; rising edge ends the cycle |
| `binack_n` | **B**us **IN**put **ACK**nowledge | CPU | CPU ready to receive read/ident data |
| `binput_n` | **B**INPUT — direction / "I have data" (**wired-OR**) | us (slave) / us (DMA master) | slave: assert = "wait for BINACK". master: low = memory-write direction |
| `bdap_n` | **B**us **D**ata **P**resent (**wired-OR**) | us (slave read/ident, DMA master) | data-present strobe |
| `bdry_n` | **B**us **D**ata **R**ea**dy** (**wired-OR**) | us (slave) / memory (DMA) | data ready / accepted; terminates the data phase |
| `outident_n` / `INIDENT` | IDENT poll token | CPU (daisy in) | falling edge = IDENT poll reaches our slot |
| `breq_n` | **B**us **REQ**uest (**wired-OR**) | us (DMA master) | assert to ask for the bus |
| `bmem_n` | memory-cycle enable (from BCU) | BCU | **leading edge freezes** which requests join this grant round |
| `ingrant_n` / `outgrant_n` | grant daisy token in/out | BCU → us → next module | `nd_bus_master.c:220-227` daisy pass-through |
| `bd_out_n` / `bd_in_n` | BD 0..23, raw active-low | see per-scenario | `bd_in_n` = driven back to CPU (slave) / read data (master); `bd_out_n` = driven by CPU (slave) / by us (master) |
| `bmcl_n` / `berror_n` | master clear / bus error (**wired-OR**) | any card | not exercised in the scenarios below; listed for completeness |
| `BINT10..13` | interrupt request lines (**wired-OR**) | us | open-drain (rev1: N-MOSFETs Q6-Q9), driven from the **LE_INT latch** (mask flushed over DBUS, not dedicated GPIO — see §6), **never gated by ownership** (`nd_bus_arbiter.c:93-96`) |

The lines marked **wired-OR** above (BAPR, BDRY, BINPUT, BDAP, BREQ, BMCL, BERROR, BINT10-13)
are the ones the card both **drives and receives** across different cycles — e.g. BDRY is
card-driven in a slave read but *received from memory* during the card's own DMA, and BAPR is
CPU-driven in a slave cycle but *card-driven* as DMA master. On the real-pins backend they
therefore use **open-drain** drivers: a card may only pull them **LOW or release**, **never
actively drive them HIGH**, or two masters collide. (This firmware already enforces that
discipline — the open-drain drivers (rev1: 74LVC14 + N-MOSFETs Q1-Q5) behind `nd_bus_gpio.c`, plus the arbiter releasing all
control lines when it is not the owner, `nd_bus_arbiter.c:88-90`.) Ground truth:
`nd100-bus-dma.md:73-77`, Appendix F.2.

Front-end hardware (from `nd_bus_pins.h` + `nd_bus_gpio.c`):

- **Input latches**: 3× 74LVC574 capture BD 0-7 / 8-15 / 16-23; read one chunk at a time
  via `/OE_IN_0..2` onto the shared 8-bit DBUS (`bd_read24()`, only one latch enabled at
  a time so the DBUS never has two drivers).
- **Output latches + driver**: 3× 74LVC574 loaded via `LE_OUT_0..2`, then the 74LVT16245 drivers (U4, U5) are
  enabled by **`/BD_OE_BUS`** (`bd_drive24()`; LOW = we drive the bus).
- **Trigger sniffs**: GPIO20-23 = BAPR/BIOXE/BDAP/BDRY, contiguous with DBUS (GPIO12-19)
  so a future `IN PINS, 12` reads data+triggers atomically (`nd_bus_pins.h` banner invariant).

---

## 2. Overall architecture — classify and dispatch

A raw bus cycle enters at the pins, is classified by the **slave** handshake FSM, dispatched
to the **device registry**, and the response is driven back. Our own **DMA** traffic runs the
opposite way: a device core asks the **DMA engine**, which drives the **master** FSM. The
**arbiter** is the referee that guarantees only one of those ever holds the shared BD driver.

```mermaid
flowchart TD
    subgraph BUS["ND-100 backplane (active-low wires)"]
        WIRES["BD0..23, BAPR, BIOXE, BINACK, BDAP, BDRY, BMEM, BREQ, INGRANT/OUTGRANT, INIDENT, BINT10..13"]
    end

    subgraph FE["Latch / driver front-end (nd_bus_pins.h)"]
        INLAT["3x 74LVC574 input latches -> /OE_IN -> DBUS (bd_read24)"]
        OUTLAT["3x 74LVC574 output latches -> 74LVT16245 -> /BD_OE_BUS (bd_drive24)"]
        TRIG["trigger sniffs GPIO20-23"]
    end

    subgraph C1["RP2350 core 1 (pinned FreeRTOS bus task, nd_busloop.c)"]
        SLAVE["nd_bus_slave_step()<br/>classify: BAPR/BIOXE/BINACK/OUTIDENT edges"]
        DISP["nd_devices dispatch<br/>claims / read / write / ident"]
        MASTER["nd_bus_master_step()<br/>DMA request/grant/addr/data FSM"]
        DMAENG["nd_dma_engine (in NDDeviceCore)<br/>via nd_bus_hal seam"]
        ARB["nd_bus_arbiter_step()<br/>owner = NONE/SLAVE/MASTER"]
    end

    subgraph DEV["Device cores (portable C99, NDDeviceCore)"]
        CORES["TAPE-400 / floppy DMA / SMD / terminal ..."]
    end

    WIRES --> INLAT --> SLAVE
    WIRES --> TRIG --> SLAVE
    SLAVE -->|"claimed IOX / ident"| DISP --> CORES
    SLAVE -->|"drive read data / ident code / BDRY"| OUTLAT --> WIRES

    CORES -->|"want to move a word"| DMAENG --> MASTER
    MASTER -->|"drive address / write-data"| OUTLAT
    WIRES -->|"BMEM, INGRANT, read data, BDRY"| MASTER

    SLAVE -. intents .-> ARB
    MASTER -. intents .-> ARB
    ARB -->|"bd_oe_enable gated to ONE owner"| OUTLAT
```

**Integration reality (code-grounded, flag it):**

- In the default build the loop runs the **virtual** transport (`NDM_ENABLE_BUSSIM`):
  `nd_busloop.c` calls `t->sample()` → `nd_devices_dispatch()` → `t->drive()` with **no
  pins**. The real-pins slave backend (`nd_bus_gpio_poll()`) is compiled only under
  `NDM_ENABLE_BUSGPIO` (default OFF, **UNVALIDATED**).
- The DMA master is reached through the **`nd_bus_hal` seam**. `nd_bus_master_hal.c` is the
  *virtual* master transport: it co-simulates `nd_bus_master` against a fake BCU + the
  `nd_ndmem` window, selected by `NDM_DMA_VIA_MASTER`. There is **no real-pins DMA master
  backend yet** (the header calls it "a later backend behind the same seam").
- **[DISCREPANCY]** `nd_bus_arbiter` is currently only referenced by its own unit tests
  (`test/host/test_bus_arbiter*.c`) — grep of the tree shows **no production caller** in
  `nd_busloop.c`, `nd_bus_gpio.c`, or `nd_bus_master_hal.c`. It is a proven golden model of
  the interlock, but the bit-banged gpio backend drives BD directly without consulting it.
  The arbiter section below therefore describes the **designed** interlock (also the PIO
  plan in `PIO-BUS-ENGINE.md (was PIO-BUS-ARBITER.md)`), not a currently-wired runtime path.

---

## 3. Scenario: IOX read (CPU reads one of our device registers)

The CPU presents an address (LSB=0 → read), executes IOX, then acknowledges to pull the
data. We must **ask permission** (assert BINPUT) before driving the bus, and only drive the
read data at BINACK. Source: `nd_bus_slave.c` handlers `bapr_fall` (:55), `bioxe_fall`
(:114, READ branch :123), `binack_fall` (:132, READ branch :134), `bioxe_rise` (:150).

```mermaid
sequenceDiagram
    participant CPU as ND-100 CPU/bus
    participant FE as Latch front-end (nd_bus_gpio)
    participant SL as nd_bus_slave
    participant DEV as device core

    CPU->>FE: drive ~addr on BD (LSB=0), assert BAPR
    FE->>SL: bapr_n falls, bd_out_n = ~addr
    Note over SL: bapr_fall: bus_address = ~bd & 0xFFFFFF<br/>claims(addr&~1) OR claims(addr OR 1)<br/>phase = READ (addr bit0 = 0)
    SL->>DEV: claims(address)?
    DEV-->>SL: true (we own it)
    CPU->>SL: assert BIOXE (bioxe_n falls)
    Note over SL: bioxe_fall + READ + claimed:<br/>binput_n = false ("I have data, wait for BINACK")
    SL->>CPU: assert BINPUT
    CPU->>SL: assert BINACK (binack_n falls)
    Note over SL: binack_fall + READ + claimed:<br/>rd = dev->read(address)<br/>bd_in_n = ~rd, bdap_n = false, bdry_n = false
    SL->>DEV: read(address)
    DEV-->>SL: 16-bit value
    SL->>FE: drive ~rd on BD, assert BDRY (not BDAP: only a DMA master drives it)
    FE->>CPU: read data on BD, BDRY asserted
    CPU->>SL: release BIOXE (bioxe_n rises)
    Note over SL: bioxe_rise: release BDRY/BDAP/BINPUT,<br/>bd_in_n = 0xFFFFFF (release BD), phase = IDLE
    SL->>FE: high-Z the BD driver (bd_release)
```

```mermaid
flowchart TD
    START["nd_bus_slave_step (per poll)"] --> EDGES["compute edges vs prev_*_n"]
    EDGES --> APR{"bapr_fall?"}
    APR -->|"yes"| CAP["bus_address = ~bd_out_n<br/>claims(addr&~1) OR claims(addr OR 1)<br/>bit0==0 -> phase = READ"]
    APR -->|"no"| IOXE
    CAP --> IOXE{"bioxe_fall?"}
    IOXE -->|"yes, READ & claimed"| BINP["binput_n = false<br/>(assert BINPUT, await BINACK)"]
    IOXE -->|"no / not claimed"| ACK
    BINP --> ACK{"binack_fall?"}
    ACK -->|"yes, READ & claimed"| DRV["rd = dev->read(addr)<br/>bd_in_n = ~rd<br/>bdap_n = false, bdry_n = false"]
    ACK -->|"no"| RISE
    DRV --> RISE{"bioxe_rise?"}
    RISE -->|"yes"| REL["release BDRY/BDAP/BINPUT<br/>bd_in_n = 0xFFFFFF<br/>phase = IDLE"]
    RISE -->|"no"| PUB
    REL --> PUB["latch prev_*_n, publish outputs"]
    PUB --> ENDG["gpio: if bd_in_n != FFFFFF drive24 else release"]
```

**Unclaimed read:** if no device claims the address, `bus_claimed` stays false, BINPUT is
never asserted and BD stays released (`0xFFFFFF`) → CPU reads 0. Confirmed by the test
`bus_master_sim.h: bms_iox_read(expect_claimed=false)` which asserts BINPUT/BDRY never fire.

**When a cycle is ours, and when it ends (changed 2026-12-01).** The diagrams above show a
claimed address. At `bapr_fall` the slave now sets:

- `bus_claimed` = a device claims the address **and BMEM is high**. BMEM low at BAPR is a
  memory cycle (CPU or a DMA master, our own included); its address is never an IOX address,
  even with the same low bits. ND's 3207 blocks its address comparator with BMEM the same way.
- `phase` = READ/WRITE only if `bus_claimed`, otherwise IDLE.

`phase` returns to IDLE when BIOXE goes high, when an IDENT search ends, or at the next BAPR
that is not for us. An IDENT search that is not ours never reaches the slave on the real pins
(the chain gate hides it); `nd_bus_gpio.c` reports it with `nd_bus_slave_cycle_not_ours()`, which
matters when the level code is also an IOX address we claim. Before, `phase` was set on every
BAPR and cleared only by BIOXE going high,
so after any memory cycle or IDENT it stayed set; the arbiter (§9) reads `phase != IDLE` as
`slave_active` and would never have handed the bus to the DMA master.

---

## 4. Scenario: IOX write (CPU writes one of our device registers)

Address LSB=1 → write. The write data is on BD at BIOXE; the controller **takes the word** and
we assert BDRY (accepted) at once — no BINACK is involved (that is the read/ident path).
The write is done in the register before the answer, so a read right after it sees it. If the word starts
a command, the controller only **notes** the command, and the disc task on core 0 carries it out
(`nd_devices.c`, "BUS SIDE AND DISC SIDE"; changed 2026-12-29). Source:
`nd_bus_slave.c` `bapr_fall` (:55, phase=WRITE), `bioxe_fall` WRITE branch (:118-122),
`bioxe_rise` (:150).

```mermaid
sequenceDiagram
    participant CPU as ND-100 CPU/bus
    participant FE as Latch front-end
    participant SL as nd_bus_slave
    participant REG as nd_devices
    participant DEV as device core

    CPU->>FE: drive ~addr on BD (LSB=1), assert BAPR
    FE->>SL: bapr_n falls, bd_out_n = ~addr
    Note over SL: bapr_fall: bus_address = ~bd<br/>phase = WRITE (addr bit0 = 1)<br/>bus_claimed = claims(...)
    CPU->>FE: drive ~data on BD, assert BIOXE
    FE->>SL: bioxe_n falls, bd_out_n = ~data
    Note over SL: bioxe_fall + WRITE + claimed:<br/>data = ~bd & 0xFFFF<br/>dev->write(address, data)<br/>bdry_n = false (accepted)
    SL->>REG: write(address, data)
    REG->>DEV: the register is written, a command is noted<br/>(the disc task on core 0 is woken for it)
    SL->>CPU: assert BDRY (accepted)
    CPU->>SL: release BIOXE (bioxe_n rises)
    Note over SL: bioxe_rise: release BDRY/BDAP/BINPUT,<br/>bd_in_n = 0xFFFFFF, phase = IDLE
```

```mermaid
flowchart TD
    START["nd_bus_slave_step"] --> APR{"bapr_fall?"}
    APR -->|"yes"| CAP["bus_address = ~bd_out_n<br/>bit0==1 -> phase = WRITE<br/>bus_claimed = claims(...)"]
    APR -->|"no"| IOXE
    CAP --> IOXE{"bioxe_fall?"}
    IOXE -->|"yes, WRITE & claimed"| WR["data = ~bd_out_n & 0xFFFF<br/>dev->write(addr, data): register written<br/>bdry_n = false (accepted)<br/>a command runs later, on core 0"]
    IOXE -->|"no / not claimed"| RISE
    WR --> RISE{"bioxe_rise?"}
    RISE -->|"yes"| REL["release BDRY/BDAP/BINPUT<br/>phase = IDLE"]
    RISE -->|"no"| PUB
    REL --> PUB["latch prev, publish"]
```

> **[ASSUMPTION / open hardware item]** On the real pins, whether the input latches re-capture
> BD at the BIOXE data phase (needed to get the *write data*, distinct from the address struck
> at BAPR) is explicitly flagged as an unresolved hardware-design question in
> `nd_bus_gpio.c:213-219` (`TODO(hw)`) — the handshake *logic* is correct regardless, but the
> moment `bd_read24()` reflects address-vs-data must be validated on the Tang-20K rig.

---

## 5. Scenario: IDENT (interrupt-identify poll)

After we raise an interrupt, the CPU polls IDENT down the daisy chain. The **level is encoded
in the address** captured at BAPR (004/011/022/043 → 10/11/12/13), decoded by a **table, never
a mask** (`nd_bus_slave.c`; the banner calls the `& 0x3F` approach a former bug). If a
device answers with a nonzero ident code we put it on BD and assert BDRY at once, and release
both when the search ends. Source: the `outident_fall` and `outident_rise` handlers.

> **No BINPUT and no BINACK in an IDENT cycle (changed 2026-12-01).** Neither is in ND's IDENT
> figures (ND-06.016.01 Fig. IV.2.3, IV.2.5) and ND's own 3207 controller uses neither. The
> slave used to assert BINPUT and wait for BINACK before BDRY, as `NDBus.cpp` and
> `ND_BUS_SLAVE.v` do; on a CPU that sends no BINACK in an IDENT it would never have answered.
> On the real pins the search only reaches the slave if it is ours: see the IDENT chain gate,
> `BUS-INTERFACE-HW.md (was BUS-GLUE-LOGIC.md)` "IDENT cycle".

> **TWO distinct octal codes ride one IDENT cycle — do not conflate them.**
>
> 1. **Poll code** (CPU → bus, strobed at BAPR): identifies the *level* being polled. It is
>    **NOT the level integer** — only level 11 coincidentally resembles its own number:
>
>    | Interrupt level | Poll code on BD (octal) |
>    |---|---|
>    | 10 | **004** |
>    | 11 | **011** |
>    | 12 | **022** |
>    | 13 | **043** |
>
>    So `012`/`013` octal (which *look* like level numbers) are **invalid** poll codes and
>    answer nothing. The decode is a table on the **low 16 bits** (`nd_bus_slave.c:71-78`,
>    `bus_address & 0xFFFF`), matching `ND_BUS_SLAVE.v:82-85` (`[15:0]`) — the level lives in
>    address bits 0-5 and bits 16-23 carry no meaning. (`NDBus.cpp:99` switches on the full
>    24-bit value but agrees for every valid poll, whose high byte is zero.)
> 2. **Identity code** (device → bus, driven during the answer): identifies *which device*
>    (e.g. floppy DMA = **021**, floppy PIO = **017**) — the interrupt-vector source the CPU
>    reads. It is a **separate value** from both the level and the poll code.
>
> A device answers only if it had a pending interrupt on the polled level (its `ident(level)`
> returns nonzero); otherwise it stays off the bus and the poll passes on down the daisy chain.
> Exhaustively covered for all four levels in `test/host/test_bus_slave.c` (test 9).

```mermaid
sequenceDiagram
    participant CPU as ND-100 CPU/bus
    participant SL as nd_bus_slave
    participant DEV as device core

    CPU->>SL: assert BAPR with encoded level addr (e.g. 0o11)
    Note over SL: bapr_fall: bus_address = level code
    CPU->>SL: OUTIDENT/INIDENT falls (poll reaches our slot)
    Note over SL: outident_fall: decode bus_address<br/>004->10, 011->11, 022->12, 043->13
    SL->>DEV: ident(level)
    alt device owns this level (idcode > 0)
        DEV-->>SL: idcode
        Note over DEV: the answering core clears its own<br/>interrupt enable and level bit
        Note over SL: bd_in_n = ~idcode, bdry_n = false<br/>(no BINPUT, no wait for BINACK)
        SL->>CPU: ident code on BD, then BDRY
        Note over CPU: takes the code at BDRY
        CPU->>SL: OUTIDENT rises
        Note over SL: outident_rise: idcode=0, release BDRY,<br/>bd_in_n = 0xFFFFFF (release)
    else nobody on this level (idcode == 0)
        DEV-->>SL: 0
        Note over SL: bd_in_n = 0xFFFFFF (stay off the bus)<br/>the search passes on down the chain
    end
```

```mermaid
flowchart TD
    START["nd_bus_slave_step"] --> OIF{"outident_fall?"}
    OIF -->|"no"| OIR
    OIF -->|"yes"| DEC["decode bus_address (table):<br/>004->10 011->11 022->12 043->13<br/>else level = 0"]
    DEC --> ID["idcode = dev->ident(level)"]
    ID --> HIT{"idcode > 0?"}
    HIT -->|"yes"| ASSERT["bd_in_n = ~idcode<br/>bdry_n = false"]
    HIT -->|"no"| RELE["bd_in_n = 0xFFFFFF<br/>(search passes on)"]
    ASSERT --> OIR
    RELE --> OIR{"outident_rise?"}
    OIR -->|"yes & idcode>0"| CLR["idcode = 0<br/>release BDRY<br/>bd_in_n = 0xFFFFFF"]
    OIR -->|"no"| PUB
    CLR --> PUB["publish"]
```

A BINACK while an IDENT answer is on the bus is ignored (`binack_fall && idcode == 0` guards the
IOX read path), so a level code that is also a claimed IOX address cannot start a device read.
The scripted sequence in `bus_master_sim.h: bms_ident()` shows the exact edge order.

> **[open hardware item]** On real pins, answering an IDENT means blocking the IDENT daisy
> chain (`OE_DAISY_IDENT`) so the search does not also go on to the next slot. Since 2026-12-01
> `nd_bus_gpio.c` does this through `nd_bus_ident_gate` (block before the interrupt line is
> asserted, freeze at BAPR, pass on what is not ours). The timing is still that of the polled
> bit-bang backend and has not been run on hardware: `BUS-INTERFACE-HW.md (was BUS-GLUE-LOGIC.md)` "IDENT cycle".

---

## 6. Scenario: Interrupt assertion (we raise BINT10..13)

Interrupts are **orthogonal** to bus ownership: BINT10-13 are their own open-drain wires
(open drain, rev1 MOSFETs Q6-Q9) and are **never gated** by the arbiter (`nd_bus_arbiter.c:93-96`, `int_drive =
int_pending` passthrough). The core-1 loop watches the aggregate interrupt bits each iteration
and reports changes; the level→bus drive is `nd_bus_gpio_set_int()`.

**The four levels are NOT dedicated GPIO** (changed 2026-07-28, commit 1894caa): the backend
keeps a 4-bit mask (bit n = level 10+n), writes it onto the shared **DBUS**, and pulses
**LE_INT** (GPIO3 on LOKI rev1; GPIO39 until 2026-12-01) to capture it into a 4th **74LVC574** latch, whose outputs drive BINT10..13
through the open-drain buffers. Each flush drives DBUS then returns it to input so it cannot
fight a later read / BD-drive. This matches the latched-interrupt design in
`docs/PIO-BUS-ENGINE.md (was PIO-BUS-ARBITER.md)` §2a and the Tang rig (and frees GPIO40/2/3, formerly the
dedicated BINT pins).

Source: `nd_busloop.c:222-235` (`nd_devices_int_bits()`, change detection; the level→sum/level
map is now `nd_intmap_sum`/`nd_intmap_lowest_level`), `nd_bus_gpio.c:107-140`
(`nd_bus_gpio_set_int` + `int_latch_flush`), `nd_bus_pins.h` (`NDB_PIN_LE_INT=3`; the mask
rides DBUS, assert = set mask bit then flush).

```mermaid
sequenceDiagram
    participant DEV as device core
    participant LOOP1 as bus loop (core 1)
    participant FE as nd_bus_gpio
    participant L4 as LE_INT latch (74LVC574)
    participant CPU as ND-100 CPU

    DEV->>LOOP1: interrupt_bits sets bit N (level 10..13)
    Note over LOOP1: bits = nd_devices_int_bits()<br/>if bits != prev_bits -> emit dbg event
    LOOP1->>FE: nd_bus_gpio_set_int(level, assert=true)
    Note over FE: mask |= 1<<(level-10)<br/>drive DBUS = mask, pulse LE_INT, free DBUS
    FE->>L4: capture mask on LE_INT rising edge
    L4->>CPU: BINT level pulled low (open-drain)
    CPU->>CPU: takes interrupt, later runs IDENT poll (sec 5)
    Note over LOOP1: when device clears its bit
    LOOP1->>FE: nd_bus_gpio_set_int(level, assert=false)
    Note over FE: mask &= ~bit, re-flush through LE_INT
    FE->>L4: capture cleared mask
    L4->>CPU: BINT level released (bus pull-up wins)
```

```mermaid
flowchart TD
    START["core-1 loop iteration<br/>(looks at the bus first)"] --> TICK["nd_devices_bus_step()<br/>DMA words, wakes the disc task on core 0"]
    TICK --> BITS["bits = nd_devices_int_bits()"]
    BITS --> CH{"bits != prev_bits?"}
    CH -->|"no"| CONT["continue loop"]
    CH -->|"yes"| EMIT["emit IRQ_CHANGE + PIN_CHANGE dbg events<br/>(nd_intmap_sum: levels 10-13 -> bits 0-3)"]
    EMIT --> SET["per level 10..13:<br/>set/clear mask bit -> int_latch_flush()<br/>drive DBUS=mask, pulse LE_INT, free DBUS"]
    SET --> PREV["prev_bits = bits"]
    PREV --> CONT
```

> **[ASSUMPTION]** The exact call site that invokes `nd_bus_gpio_set_int()` from the loop is
> not shown in `nd_busloop.c` (that file only computes `bits` and emits debug events; the
> per-level pin drive lives in the gpio backend). Under `NDM_ENABLE_BUSSIM` there are no pins
> at all — the interrupt state is purely the aggregated `nd_devices_int_bits()` value. The
> mapping "bit N = level N" is stated in `nd_busloop.c:22-24`.

---

## 7. Scenario: DMA read (we are bus master, reading ND memory)

A device core (via `nd_dma_engine` over the `nd_bus_hal` seam) asks for one word. The master
FSM runs the six-step request/grant/address/data cycle (`nd_bus_master.h` banner steps 1-6).
For a **read**, `dma_wr = false`, BINPUT is **left released** (not pulled low) at BAPR — the
master sets `binput_n <= (wr ? 0 : 1)`, i.e. for a read it releases the wired-OR direction
line rather than driving it — BD is left free in the data phase, and memory drives the word
with BDRY. Source: `nd_bus_master.c` states
IDLE(:94)→REQ(:106)→ADDR(:123)→DATA(:144, read branch :149-159)→END(:168).

> **Memory-side capture constraint (awareness, not a change to this firmware).** The doc treats
> the BCU + ND memory as a black box, but any future *memory-side* model must respect one hard
> rule: ND memory latches the bus address on a **single sysclk-sampled rising edge of BCGNT50,
> once per grant** — **not** on a level (`MEM_ADDR_44.v:90-113`, AM29C821 `USE_SYSCLK`; the same
> holds for `MEM_DATA_46.v`). A transparent / level-sensitive latch was a real RTL bug: because
> BCGNT50 stays high across the address→data transition on BD, a level latch captured the DATA
> word into the address register (fixed 8-JUL-2026). Our `nd_bus_master_hal.c` model already
> samples on an edge; this note is a constraint for anyone extending it.

```mermaid
sequenceDiagram
    participant DEV as device core / nd_dma_engine
    participant M as nd_bus_master
    participant BCU as BCU + memory (nd_bus_master_hal model)

    DEV->>M: dma_req (dma_wr=false, dma_addr)
    Note over M: IDLE->REQ: latch addr, wr=false
    M->>BCU: assert BREQ (breq_n=false)
    BCU->>M: BMEM leading edge -> freezes request status
    Note over M: REQ: BMEM active AND INGRANT AND frozen_eff<br/>-> grant, drop BREQ
    M->>BCU: drive ~addr on BD, assert BAPR, BINPUT released (read)
    Note over M: ADDR: hold BAPR 2 clocks, then release BAPR
    M->>BCU: BD free (0xFFFFFF), assert BDAP
    Note over M: DATA (read): capture ~bd_in each clock
    BCU->>M: drive read data on BD, assert BDRY
    Note over M: bdry falling: dma_rdata = ~bd_in & 0xFFFF<br/>release BDAP, BD, BINPUT -> END
    BCU->>M: release BDRY (trailing edge)
    Note over M: END: dma_ack pulse, gap_cnt = min_gap, -> IDLE
    M->>DEV: dma_ack + dma_rdata
```

```mermaid
flowchart TD
    IDLE["IDLE: dma_req?"] -->|"yes"| REQ["latch addr, wr=false -> REQ"]
    REQ --> ASSERTREQ["gap expired -> breq_n = false"]
    ASSERTREQ --> GRANT{"BMEM active & INGRANT & frozen_eff?"}
    GRANT -->|"no"| ASSERTREQ
    GRANT -->|"yes"| ADDR["drop BREQ, bd_out=~addr<br/>bapr_n=false, binput_n=true (read), phase_cnt=2 -> ADDR"]
    ADDR --> HOLD{"phase_cnt == 0?"}
    HOLD -->|"no"| DEC["phase_cnt--"]
    DEC --> HOLD
    HOLD -->|"yes"| DATA["bapr_n=true, release BINPUT<br/>bd_out = 0xFFFFFF (BD free), bdap_n=false -> DATA"]
    DATA --> CAP["capture rd_capture = ~bd_in (while bd_in != FFFFFF)"]
    CAP --> BDRY{"bdry_n low?"}
    BDRY -->|"no"| CAP
    BDRY -->|"yes"| ENDS["dma_rdata = captured or ~bd_in<br/>release BDAP/BD/BINPUT -> END"]
    ENDS --> REL{"bdry_n high (trailing)?"}
    REL -->|"no"| ENDS
    REL -->|"yes"| DONE["dma_ack=true, gap_cnt=min_gap -> IDLE"]
```

The read capture is deliberately robust: it latches the last non-released BD value seen in the
data window (`nd_bus_master.c:149-153`), tolerating the zero-delay RTL where drivers release
just before the visible BDRY edge (comment at :145-148).

> **Why the capture — the "reads come back 0" trap (from silicon-side experience).** The interval
> during which memory actually **drives** the data onto BD does **not** line up perfectly with the
> visible BDRY edge. Internal delay chains (BDRY25 / BDRY50 and the EBD data drivers) release the
> data **early** — the data window can close *at*, or slightly *before*, the BDRY edge you would
> naturally trigger on. If you take a **single point-sample of BD at the BDRY edge** (or any time
> after the drivers release), you read the released bus — all-ones inverted → **0x0000 / stale**,
> not the real word. In the nd-120 zero-delay RTL this was stark; on a real backplane the data
> holds through BDRY better, but the skew is real and **direction-dependent**, so never rely on the
> edges lining up. **The rule (what `ND_DMA_MASTER.v` ST_DATA does):** sample BD continuously
> through the data phase, latch the **last value seen while the bus was actually driven**
> (`bd_in != FFFFFF`), and use *that* as the result when BDRY asserts — do **not** fresh-strobe at
> the edge, and never read BD after the bus releases.
>
> **Real-pins note.** A real-pins master latches BD in 8-bit chunks through the input 574s; that
> latch must fire **during** the data window (while memory still drives BD in the BDAP phase), not
> gated purely on the BDRY edge and never after release. **A capture one beat late makes every read
> return 0** — a capture-timing bug, not a device fault.
>
> Regression guard: `test_bus_master.c` test **14** models a memory that releases BD to all-ones
> **on the same edge** it asserts BDRY (`early_release`), and asserts the master still returns the
> last-driven word (not 0). Test **14b** is the no-skew baseline. Existing reads can't catch this —
> their memory holds data through BDRY, so capture and an edge-strobe would agree.

---

## 8. Scenario: DMA write (we are bus master, writing ND memory)

Same request/grant, but `dma_wr = true`: BINPUT is driven **low** at BAPR (direction = memory
write), and in the data phase **we** drive `~wdata` on BD; memory strobes it in and answers with
BDRY (accepted). Source: `nd_bus_master.c` REQ direction (:117 `binput_n = m->wr ? false :
true`), ADDR write-data drive (:134-135), DATA (:154-165, write path).

```mermaid
sequenceDiagram
    participant DEV as device core / nd_dma_engine
    participant M as nd_bus_master
    participant BCU as BCU + memory (nd_bus_master_hal model)

    DEV->>M: dma_req (dma_wr=true, dma_addr, dma_wdata)
    Note over M: IDLE->REQ: latch addr, wr=true, wdata
    M->>BCU: assert BREQ
    BCU->>M: BMEM leading edge -> freeze
    Note over M: REQ granted -> drop BREQ
    M->>BCU: drive ~addr on BD, assert BAPR, BINPUT LOW (write)
    Note over M: ADDR: hold BAPR 2 clk, release BAPR<br/>binput released unless binput_hold cfg
    M->>BCU: drive ~wdata on BD, assert BDAP
    Note over M: DATA (write): wait for BDRY
    BCU->>BCU: nd_ndmem_write(addr, ~bd & 0xFFFF)
    BCU->>M: assert BDRY (accepted)
    Note over M: bdry falling: release BDAP, BD, BINPUT -> END
    BCU->>M: release BDRY (trailing edge)
    Note over M: END: dma_ack pulse -> IDLE
    M->>DEV: dma_ack (write complete)
```

```mermaid
flowchart TD
    IDLE["IDLE: dma_req?"] -->|"yes"| REQ["latch addr, wr=true, wdata -> REQ"]
    REQ --> ASSERTREQ["gap expired -> breq_n=false"]
    ASSERTREQ --> GRANT{"BMEM & INGRANT & frozen_eff?"}
    GRANT -->|"no"| ASSERTREQ
    GRANT -->|"yes"| ADDR["drop BREQ, bd_out=~addr<br/>bapr_n=false, binput_n=false (WRITE dir) -> ADDR"]
    ADDR --> HOLD{"phase_cnt == 0?"}
    HOLD -->|"no"| DEC["phase_cnt--"]
    DEC --> HOLD
    HOLD -->|"yes"| DATA["bapr_n=true, (release BINPUT unless binput_hold)<br/>bd_out = ~wdata, bdap_n=false -> DATA"]
    DATA --> BDRY{"bdry_n low (memory accepted)?"}
    BDRY -->|"no"| DATA
    BDRY -->|"yes"| ENDS["release BDAP, bd_out=0xFFFFFF, binput_n=true -> END"]
    ENDS --> REL{"bdry_n high (trailing)?"}
    REL -->|"no"| ENDS
    REL -->|"yes"| DONE["dma_ack=true, gap_cnt=min_gap -> IDLE"]
```

**Grant freeze rule (both DMA scenarios):** the BCU's BMEM **leading edge freezes** which
requesters join this grant round — a request raised *after* that edge waits for the next round
(`nd_bus_master.c:63-66,77-80` `frozen_eff`). The grant token daisy-chains INGRANT→OUTGRANT; we
consume it only while frozen-and-waiting or actively transferring (`:220-227`). **One word per
allocation** — block transfers re-request per word (`nd_bus_master.h` banner step 6).

**Why the recovery gap exists (both §7 and §8 flowcharts end `gap_cnt = min_gap -> IDLE`):**
on completion the master reloads `gap_cnt` with `min_gap_ticks` and will not re-assert BREQ until
it counts back to zero (`nd_bus_master.c:71-73` countdown, `:106-109` re-assert guard). This
**self-paces re-requests** so the ND memory grant/decode chain (BLRQ latch, BCGNT 25/50 ns stages)
can fully unwind between words; fire the next `dma_req` sooner and the arbiter re-grants but the
memory cycle never happens — a back-to-back **read** burst silently **loses every second word**
(writes are buffered by the memory board, reads are not).

**The gap is a real-TIME interval, ~1.4 µs — not a fixed tick count.** ~1.4 µs is the re-request
cadence real ND-100 DMA controllers used (manual II.4), which is why hardware never tripped this.
`min_gap_ticks` expresses that interval in *calls to `nd_bus_master_step`*, so the value is
**timebase-specific**: the layer driving the master computes it for its own step rate
(`min_gap_ticks = ceil(1.4 µs × step_rate)`, via `ND_DMA_MIN_GAP_TICKS()` in `nd_bus_master.h`) —
**never copy a raw count across implementations**. The nd-120 sim's `32` is only ~1.4 µs at *its*
clock; the virtual `nd_bus_master_hal` path uses `0` (its model has no memory-decode latency); a
real-pins Pico backend must derive it from 1.4 µs. On the Pico a 1.4 µs inter-word gap sits well
inside the ~8 µs bus cycle — the point is only to not re-fire the next request instantly on the
previous word's completion.

**Honesty:** ~1.4 µs is a *safe, hardware-faithful target* (the manual cadence; a zero gap
demonstrably loses cycles in the full-RTL gate) — it is **not** a swept minimum; nobody has
measured the smallest gap that still works. Run tighter only after measuring on real
silicon/memory. Ground truth: `ND_DMA_MASTER.v` MIN_GAP_TICKS units note, `nd100-bus-dma.md §10.8`,
manual II.4.

### 8.1 Back-to-back words (block transfer)

A block DMA is just word-after-word re-allocation: each word completes with `dma_ack`, the
recovery gap counts down, then the *next* word re-requests the bus (`ST_END -> ST_REQ`,
`nd_bus_master.c:169-188`). **Do not use `early_rereq`** — that mode re-asserts BREQ overlapping
the BDRY of the current word, which defeats the recovery gap and hits exactly the every-second-word
loss above; it is OFF by default and exists only to *reproduce* the hazard in the sim. The gap
between grants
is the load-bearing timing lesson — it is what keeps the second and every subsequent RAM cycle
from being lost.

```mermaid
sequenceDiagram
    participant DEV as device core / nd_dma_engine
    participant M as nd_bus_master
    participant BCU as BCU + memory

    Note over M: word N in flight (see sec 7 / sec 8)
    BCU->>M: release BDRY (trailing edge)
    Note over M: END: dma_ack pulse, gap_cnt = min_gap (~1.4us)
    M->>DEV: dma_ack (word N done)
    Note over M: recovery gap: gap_cnt counts down each tick,<br/>BREQ held released so memory chain unwinds
    DEV->>M: dma_req for word N+1 (next addr)
    Note over M: waits until gap_cnt == 0, THEN breq_n = false
    M->>BCU: assert BREQ (word N+1)
    BCU->>M: BMEM + INGRANT -> grant
    M->>BCU: drive ~addr(N+1), BAPR, then data phase
    BCU->>M: BDRY (accepted / data)
    Note over M: END: dma_ack, gap_cnt = min_gap again -> repeat
    M->>DEV: dma_ack (word N+1 done)
```

```mermaid
flowchart TD
    DONE["word N: dma_ack, gap_cnt = min_gap (~1.4us)"] --> MORE{"more words?"}
    MORE -->|"no"| STOP["IDLE (transfer complete)"]
    MORE -->|"yes"| WAIT{"gap_cnt == 0?"}
    WAIT -->|"no"| TICKDOWN["gap_cnt-- (BREQ stays released)"]
    TICKDOWN --> WAIT
    WAIT -->|"yes"| REREQ["dma_req(N+1) -> breq_n = false -> ST_REQ"]
    REREQ --> GNT["grant -> address -> data -> ST_END"]
    GNT --> DONE
```

---

## 8a. Scenario: the ND-100 reads or writes LOKI's own RAM

Only the PIO backend (`NDM_BUS_PIO`) answers memory cycles, and only when the configuration has a
`memory` line. The polled backend ignores them. Simulated (`host_pio_bus`, `host_pio_devices`),
**not run on a bus**.

Every memory card on the bus gets every memory cycle, from the CPU and from every DMA controller.
LOKI must answer the ones inside its own range and keep quiet in all others. Its own controllers do not
use this path: their words for LOKI's own RAM never leave LOKI (`nd_dma_local`).

- **What tells LOKI:** BDAP~ falling. The address, BMEM~ and BINPUT~ (low = write) are valid at BAPR~
  and may be gone again before C looks. The latches U1–U3 hold the address; the PIO program
  `ndb_ichain` notes the bus lines at every BAPR~, and C reads the note.
- **Is it still the same cycle?** BDAP~ was low, and has not fallen again since. If not, the address is
  thrown away and nothing is driven.
- **Write:** BDRY~ is given first, the word is stored after it, in the same interrupt.
- **Read of a word with one bad bit:** the bit is corrected, as on ND's card. BPERR~ is not wired on
  rev1, so the ND-100 is not told; the error code goes out on BD16–21.

```mermaid
sequenceDiagram
    participant M as CPU or DMA controller
    participant PIO as PIO programs
    participant C as nd_bus_pio (core 1, interrupt)
    participant RAM as nd_memcard + PSRAM
    M->>PIO: address on BD, BMEM, BINPUT, BAPR
    Note over PIO: latches take the address,<br/>ndb_ichain notes the bus lines
    M->>C: BDAP falls (interrupt)
    C->>PIO: read the three latches
    PIO->>C: address (interrupt)
    C->>RAM: is it ours?
    alt read
        C->>RAM: read, correct a bad bit
        RAM-->>C: word and error code
        C->>PIO: word and read script
        PIO->>M: data on BD, then BDRY
    else write
        C->>PIO: clock the latches again and read them
        PIO->>C: data word (interrupt)
        C->>PIO: write script
        PIO->>M: BDRY
        C->>RAM: store the word
    end
    M->>PIO: BDAP rises
    PIO->>M: BDRY and BD released
    PIO->>C: script ended (interrupt)
```

```mermaid
flowchart TD
    E["BDAP fell"] --> K{"noted at BAPR: BMEM low,<br/>and not our own DMA cycle?"}
    K -->|"no"| IDLE["SL_IDLE"]
    K -->|"yes"| A["SL_MEM_ADDR: read U1 to U3"]
    A --> S{"same cycle, and our address?"}
    S -->|"no"| IDLE
    S -->|"yes, read"| R["word from the RAM, read script"]
    S -->|"yes, write"| D["SL_MEM_DATA: clock and read U1, U2"]
    D --> S2{"same cycle?"}
    S2 -->|"no"| IDLE
    S2 -->|"yes"| W["write script (BDRY), then store"]
    R --> ANS["SL_MEM_ANSWER"]
    W --> ANS
    ANS -->|"script ended"| IDLE
```

---

## 9. The bus-ownership arbiter — making DMA-vs-IOX collisions impossible

The card can drive the shared BD transceiver in two mutually exclusive roles — **SLAVE**
(answering a CPU IOX/IDENT) and **MASTER** (running our own DMA). `nd_bus_slave` and
`nd_bus_master` each know only their own protocol; the arbiter is the referee that guarantees,
**by construction**, that at most one holds the bus. Source: `nd_bus_arbiter.c` (whole file),
`nd_bus_arbiter.h` banner.

The safety kernel is one place (`nd_bus_arbiter_step`) that computes the drive enables gated on
the owner:

- **`bd_oe_enable`** (the `/BD_OE_BUS` transceiver enable) is asserted **only** inside the
  SLAVE or MASTER arm, and **only** for that owner's own drive request (`:71-86`).
- There is no code path that enables a drive without an owner — the IDLE/default arm leaves
  everything false (`:88-90`).
- `nd_bus_arbiter_invariant_ok()` (`:99-108`) asserts the property: a BD enable with
  `owner == NONE` is a violation, and `master_go` may never coincide with a SLAVE owner.

```mermaid
flowchart TD
    IDLE["STATE_IDLE<br/>owner = NONE, nothing driven"] -->|"slave_active"| SLAVE["STATE_SLAVE"]
    IDLE -->|"master_want_bus (and NOT slave_active)"| MASTER["STATE_MASTER"]
    SLAVE -->|"!slave_active"| IDLE
    MASTER -->|"!master_active && !master_want_bus"| IDLE

    subgraph GATE["drive gating (computed every step, owner-scoped)"]
        SLAVE -.-> SG["bd_oe_enable = slave_drive_bd<br/>ctrl_drive_enable = slave_drive_ctrl OR slave_drive_bd<br/>master_go = false"]
        MASTER -.-> MG["master_go = true<br/>bd_oe_enable = master_drive_bd<br/>ctrl_drive_enable = master_drive_ctrl OR master_drive_bd<br/>bapr_fall_at_us -> anomaly_missed_iox"]
        IDLE -.-> IG["all enables false"]
    end

    INT["int_pending"] -->|"ungated passthrough"| INTD["int_drive (never gated by ownership)"]
```

**Priority rule (documented + tested):** when the bus is IDLE and *both* a slave cycle and a
DMA request appear the same step, **SLAVE wins** — answering the CPU is never deferred behind
our own DMA; the DMA request waits one cycle (`nd_bus_arbiter.c:34-39`, banner "Priority rule").

**The collision that becomes impossible:** once we are MASTER, a late CPU IOX addressed at us
cannot be answered (we hold the bus). Rather than driving into a collision, that case is
**flagged** as `anomaly_missed_iox` (`:83-86`) rather than silently colliding. MASTER is also
**held** across the inter-word recovery gap (`:46-52`: state stays MASTER until the engine is
both `!master_active` *and* `!master_want_bus`) so a slave cycle cannot slip in mid-transfer
between granted words.

In the **PIO realisation** (`docs/PIO-BUS-ENGINE.md (was PIO-BUS-ARBITER.md)`) this becomes a hardware
interlock: the drive state machine stalls on the arbiter SM's IRQ flag, so it *physically*
cannot enable the 74LVT16245 BD drivers without the grant.

> **[DISCREPANCY — must flag]** As of the current tree the arbiter is a **host-tested golden
> model only**: grep finds callers only in `test/host/test_bus_arbiter.c` and
> `test/host/test_bus_arbiter_integration.c`. It is **not yet wired** into `nd_busloop.c`,
> `nd_bus_gpio.c`, or `nd_bus_master_hal.c`. The virtual build never has both roles live
> simultaneously (the slave and the DMA-master HAL run in separate paths / builds), so the
> interlock is proven in test but not yet a runtime gate on hardware. The PIO SM_ARB interlock
> is the planned integration.

---

## 10. Where each scenario's logic actually lives (summary)

| Scenario | Classifier / FSM | Key handler(s) | Transport (virtual / real) |
|---|---|---|---|
| IOX read | `nd_bus_slave` | `bapr_fall`, `bioxe_fall` READ, `binack_fall` READ, `bioxe_rise` | `nd_devices_dispatch` (BUSSIM) / `nd_bus_gpio_poll` (BUSGPIO, unvalidated) |
| IOX write | `nd_bus_slave` | `bapr_fall` WRITE, `bioxe_fall` WRITE, `bioxe_rise` | same |
| IDENT | `nd_bus_slave` | `outident_fall` (table decode, code + BDRY), `outident_rise` | same |
| Interrupt assert | `nd_busloop` + `nd_bus_gpio` | `nd_devices_int_bits`, `nd_bus_gpio_set_int` (mask → LE_INT latch) | BINT via LE_INT latch (open-drain), ungated by arbiter |
| DMA read | `nd_bus_master` | REQ→ADDR→DATA(read)→END | `nd_bus_master_hal` co-sim (NDM_DMA_VIA_MASTER); no real-pins master yet |
| DMA write | `nd_bus_master` | REQ→ADDR(drive wdata)→DATA(write)→END | same |
| Memory read / write to our RAM | `nd_bus_pio` | `mem_cycle_new`, `SL_MEM_ADDR`, `SL_MEM_DATA`, `SL_MEM_ANSWER`, `nds_mem_*` | PIO backend only (`NDM_BUS_PIO`), simulated |
| Ownership | `nd_bus_arbiter` | `nd_bus_arbiter_step` owner gating | host tests only (not yet a runtime gate) |

---

### Flagged items recap

- **[DISCREPANCY]** `nd_bus_arbiter` has no production caller yet (host-tested golden model /
  PIO plan only). Sections 2 and 9.
- **[ASSUMPTION / open hw]** Input-latch re-capture at the BIOXE data phase (write data vs
  address) — `nd_bus_gpio.c:213-219 TODO(hw)`. Section 4.
- **[ASSUMPTION / open hw]** IDENT daisy-capture + ident-drive timing left as bring-up TODO —
  `nd_bus_gpio.c` banner. Section 5.
- **[ASSUMPTION]** The exact loop→`nd_bus_gpio_set_int()` call site isn't in `nd_busloop.c`;
  under BUSSIM there are no interrupt pins. Section 6.
- The real-pins **DMA master** backend does not exist yet — only the virtual
  `nd_bus_master_hal` co-sim. Sections 2, 7, 8.
