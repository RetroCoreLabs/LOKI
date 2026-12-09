# The ND-100 bus protocol — phases, IOX, IDENT, DMA

**Status: reference, verified against RTL (2026-07-23).** This document describes the
NORD-100 (ND-100/110/120) I/O bus exactly as the emulation implements and proves it: the
IOX/IDENT slave handshake, the DMA bus-master request/grant/transfer sequence, and every
signal — each claim cited to a real source. Where a fact is a build-time parameter or an
open question in the source, it is marked as such. **Nothing here is assumed.**

This doc: `docs/BUS-PROTOCOL.md (was ND-100-BUS-PROTOCOL.md)`

## Sources (all primary)

| Ref in this doc | File |
|---|---|
| **[SLAVE]** | `nd-120/Verilog/ND-BUS-DEVICES/BUS-IF/circuit/ND_BUS_SLAVE.v` — the device/slave adapter (IOX + IDENT), byte-verified against the real ND-120 CPU RTL in the equivalence gate |
| **[NDBus]** | `nd-120/Verilog/simDevices/NDBus.cpp` — `proccess_bif_signal()`, the C reference model [SLAVE] was ported from; runSim boots it today |
| **[MASTER]** | `nd-120/Verilog/ND-BUS-DEVICES/DMA/circuit/ND_DMA_MASTER.v` — the DMA bus-master engine (request/grant + one-word memory reference) |
| **[DMADOC]** | `nd-120/Verilog/docs/nd100-bus-dma.md` — the DMA protocol spec derived from the manual figures, section/figure cited per claim |
| **[MANUAL]** | `NDInsight/Reference-Manuals/ND-06.016.01_NORD-100_Input_Output_System.md` — the Norsk Data I/O System manual (human spec). PDF: `NDInsight/SINTRAN/Devices/BusSignals/ND-100-IO-ND-06.016.01_NORD-100_Input_Output_System_1980.pdf` |
| **[CONN]** | `docs/BUS-PROTOCOL.md (was ND-100-BUS-C-CONNECTOR.md)` (this repo) — signal/connector reference |

> **The RTL is the authority.** [MANUAL] is the human specification; [SLAVE]/[MASTER] are
> what the emulation actually runs and what the ND-120 CPU RTL was verified against. Where
> this doc states a bit-level fact, it cites the RTL/C line; the manual reference gives the
> "why".

---

## 1. Electrical ground truth: the bus is active-low and inverted

Every BD (Bus Data) line and every control strobe is **active low**. A released bus reads
all ones (`0xFFFFFF`); an agent asserts a signal by pulling it **low**.

Consequence for data: the logical value is the **bitwise inverse** of the wire. Every
capture inverts on the way in and every drive inverts on the way out:

- Capture: `bus_address = ~BD_23_0_n_OUT & 0xFFFFFF` [NDBus:59]; `iox_addr <= ~BD_23_0_n_OUT[15:0]` [SLAVE:116]
- Drive:  `BD_23_0_n_IN <= ~{8'h00, iox_rdata}` [SLAVE:148]; `BD_23_0_n_IN = (~idcode) & 0xFFFFFF` [NDBus:140]
- Idle/release: `BD_23_0_n_IN <= 24'hFFFFFF` [SLAVE:97,183]

> **Firmware gotcha:** a bit-banged capture that does not invert reads every address and
> data word inverted. See the classifier notes in `docs/TESTING.md (was HOST-TESTABILITY.md)`.

### 1.1 Signal-name suffix is per-module, not global

The `BD_23_0_n__OUT` / `_IN` suffix is named relative to **each module's own port list**,
because both connect to `ND120_TOP` from opposite roles:

- In **[SLAVE]** (CPU is master): `BD_23_0_n_OUT` = *input*, "driven BY the CPU"; `BD_23_0_n_IN`
  = *output*, "driven TO the CPU" [SLAVE:27-28].
- In **[MASTER]** (we are master): `BD_23_0_n_OUT` = *output*, "we drive the bus";
  `BD_23_0_n_IN` = *input*, "read data from memory" [MASTER:84-85].

Read the suffix from the port comment of the module you are in — do not assume a global
direction.

---

## 2. The two-phase bus cycle

A NORD-100 bus cycle is **always** an address phase followed by a data phase on the shared
BD lines, preceded by allocation and terminated by release [MANUAL:2969, 3285-3309].

1. **Address phase.** The controlling unit (CPU for IOX/IDENT, DMA master for DMA) drives an
   address on BD and strobes **BAPR** (Bus Address PResent). All modules latch the address on
   the **leading edge** of BAPR [MANUAL:3301; DMADOC:217-219]. BAPR is a pulse inside the
   address window; the address is held ~50 ns after the BAPR leading edge for the CPU's own
   cycles [MANUAL III.2.4; DMADOC:220-230]. No handshake in this phase.
2. **Data phase.** An **asynchronous handshake**: the granted master issues a "start of data
   cycle" strobe and the accessed device answers "transfer completed" = **BDRY** (Bus Data
   ReadY) [MANUAL:3307-3309]. Which strobe opens the data phase depends on the cycle type
   (BIOXE for IOX, BDAP for DMA, OUTIDENT for IDENT) — see below.

The whole cycle must complete within **8 µs**, monitored by the BCU's timer, reset by BDRY
[MANUAL:3168].

---

## 3. Signal reference (against the Verilog ports)

Direction is **relative to a card that is acting as a bus SLAVE** (the RP2350 device case),
unless noted. "Master-driven" = driven by whoever is the granted bus master (CPU or DMA
controller).

| Signal | Full name | Active | Who drives | Role | Verilog port |
|---|---|---|---|---|---|
| **BD 0-23** | Bus Data/address | low (inverted) | master in addr phase; responder in data phase | multiplexed address + data | `BD_23_0_n_OUT`/`_IN` [SLAVE:27-28][MASTER:84-85] |
| **BAPR** | Bus Address PResent | low | master | address strobe; latch address on leading edge | `BAPR_n` [SLAVE:29][MASTER:86] |
| **BIOXE** | Bus I/O eXecute Enable | low | CPU | opens the **IOX** data phase | `BIOXE_n` [SLAVE:30] |
| **BINACK** | Bus INput ACKnowledge | low | CPU | CPU ready to receive slave's data | `BINACK_n` [SLAVE:31] |
| **BINPUT** | Bus INPUT | low | **slave** (IOX/IDENT) or **DMA master** (DMA) | *role depends on cycle — see §3.1* | `BINPUT_n` [SLAVE:33][MASTER:87] |
| **BDAP** | Bus Data Present | low | master (DMA); slave (IOX read answer) | "data present" / "BD free" strobe | `BDAP_n` [SLAVE:34][MASTER:88] |
| **BDRY** | Bus Data ReadY | low | the **responder** (slave for IOX; memory for DMA) | "transfer completed / accepted" | `BDRY_n` [SLAVE:35][MASTER:89] |
| **BMEM** | Bus MEMory cycle | low | BCU | memory-cycle enable; **leading edge freezes DMA requests** | `BMEM_n` [MASTER:83] |
| **BREQ** | Bus REQuest | low (wired-OR) | DMA controller | request bus allocation | `BREQ_n` [MASTER:80] |
| **INGRANT/OUTGRANT** | grant daisy-chain | low | BCU → cards | DMA grant token, priority by slot | `INGRANT_n`/`OUTGRANT_n` [MASTER:81-82] |
| **INIDENT/OUTIDENT** | ident daisy-chain | low | CPU → cards | IDENT poll token, priority by slot | `OUTIDENT_n` [SLAVE:32] |
| **BINT10-13** | Bus INTerrupt | low (wired-OR) | I/O device | interrupt request per level | `BINT10_n..BINT13_n` [SLAVE:36-39] |

### 3.1 BINPUT has two different meanings — do not conflate

BINPUT is **not** a CPU output you sample to learn direction. It is always driven by the
non-CPU agent, and its meaning depends on the cycle:

- **IOX read (slave role):** the slave asserts BINPUT to tell the CPU *"I have data to put
  on the bus — wait for me"*, then waits for BINACK [SLAVE:33 "we have input data for the CPU";
  NDBus:138,215 "Tell cpu this address is READ ... then wait for the BINACK"; MANUAL:445].
  **Not in an IDENT cycle** — see §5.2. (The emulator sources cited here use BINPUT/BINACK for
  IDENT as well; ND's figures and the 3207 do not, and since 2026-12-01 neither does
  `nd_bus_slave.c`.)
- **DMA (master role):** the DMA master drives BINPUT in the **address phase** to tell memory
  the transfer direction — **low = memory write, high = memory read** [MASTER:87,206]. It
  carries no meaning once BAPR goes inactive [MASTER:42-44, confirmed against Figure V.4.2].

> **Firmware gotcha:** `nd_bus_gpio.c` currently reads `/BINPUT` as an input to classify CPU
> read-vs-write. That is wrong for the slave role: IOX direction comes from the **address LSB**
> (§4), not BINPUT.

---

## 4. IOX / IOXT cycle (CPU is master, our card is slave)

IOX/IOXT is the CPU accessing an I/O device register. **The CPU microprogram and bus
handshake are direction-agnostic — the interface decides read vs write from the register
address** [MANUAL:891, CONN:1264]. Concretely, **direction = address bit 0** [NDBus:78,
SLAVE:117]:

- **bit 0 = 0 → READ** (device → CPU). Even register.
- **bit 0 = 1 → WRITE** (CPU → device). Odd register.

(This is why a device's register map pairs read at `base+0/+2` and write at `base+1/+3`, e.g.
the line printer's `REG_READ_DATA=0 / REG_WRITE_DATA=1`.)

### 4.1 Address phase (both directions)

On the **falling edge of BAPR** [NDBus:55, SLAVE:114]:
1. Capture `bus_address = ~BD & 0xFFFFFF` [NDBus:59, SLAVE:115-116].
2. Decide direction from bit 0; set state READ or WRITE [NDBus:78-87, SLAVE:117].
3. Claim-check: respond only to addresses this device owns — checking **both parities**
   `Claims(addr & ~1) || Claims(addr | 1)` [NDBus:75-76], because bit 0 is the R/W flag.
4. Clear BINPUT [NDBus:90, SLAVE:118].

> Unclaimed reads are deliberately **not** answered. A C model answering 0 + instant BDRY
> would race and beat the real Verilog device, feeding the CPU zeros [NDBus:71-74].

### 4.2 Data phase — WRITE (CPU → device)

On the **falling edge of BIOXE** [NDBus:194, SLAVE:122], the write data is on BD:
1. Capture `bus_data = ~BD & 0xFFFF` [NDBus:200, SLAVE:124].
2. If state==WRITE and claimed: `Write(address, data)` and assert **BDRY** = accepted
   [NDBus:203-209, SLAVE:123-127]. No BINPUT — the CPU already has the data.

### 4.3 Data phase — READ (device → CPU)

Reads are a two-strobe handshake because the device must ask permission to drive the bus:
1. On **BIOXE falling**, state==READ and claimed → assert **BINPUT** ("I have data, wait for
   BINACK") [NDBus:212-216, SLAVE:128-130].
2. On **BINACK falling** (CPU ready to receive) → drive `~Read(address)` onto BD, assert
   **BDAP** (data present) and **BDRY** (data ready) [NDBus:220-228, SLAVE:137-151].

### 4.4 Release

On the **rising edge of BIOXE** → release everything: BDRY, BDAP, BINPUT deasserted, BD back
to `0xFFFFFF`, state → IDLE [NDBus:239-248, SLAVE:179-185].

```
IOX READ:   BAPR↓ (capture addr, bit0=0)
            BIOXE↓ → assert BINPUT
            BINACK↓ → drive ~data + BDAP + BDRY
            BIOXE↑ → release all
IOX WRITE:  BAPR↓ (capture addr, bit0=1)
            BIOXE↓ → capture ~data, Write(), assert BDRY
            BIOXE↑ → release all
```

---

## 5. IDENT PLxx cycle (interrupt identification, our card is slave)

`IDENT PL xx` (xx = 10/11/12/13) asks "which device raised an interrupt on this level?" Only
one device answers per instruction; the daisy chain picks the one nearest the CPU
[MANUAL:3rd IDENT section; CONN:1483-1518].

### 5.1 The level is an ENCODED address, not the number

At BAPR the CPU places an encoded level code on BD. It is decoded by an **explicit table**,
**not** `addr & 0x3F` [NDBus:99-116, SLAVE:82-85]:

| BD address (octal) | IDENT level |
|---|---|
| `004` | 10 |
| `011` | 11 |
| `022` | 12 |
| `043` | 13 |

> `addr & 0x3F` would yield 4/9/18/35 — wrong. The [SLAVE] comment warns these codes'
> LSB is meaningless as an IOX direction, which is exactly why IDENT is a separate path
> [SLAVE:134-136].

### 5.2 The poll is keyed on OUTIDENT, not BIOXE

The IDENT poll fires on the **falling edge of OUTIDENT** (the ident daisy-chain token), not
BIOXE [NDBus:94, SLAVE:155]:
1. Decode the level from the address captured at BAPR [NDBus:99-116, SLAVE:156].
2. `idcode = IDENT(level)` — ask the device(s) whether they own a pending interrupt on that
   level [NDBus:122, SLAVE:160-163 via `ident_hit`/`ident_code`].
3. **If a device answers (idcode > 0):** drive `~idcode` on BD and assert **BDRY**. No BINPUT,
   no wait for BINACK, no BDAP [ND-06.016.01 Fig. IV.2.3 and IV.2.5; ND 3207 drawings].
4. **If nobody answers (idcode == 0):** stay off the bus (BD released) [NDBus:143-156].
5. On **OUTIDENT rising** → clear idcode, release BDRY and BD [NDBus:159-173, SLAVE:168-176].

> **Where this differs from the emulator sources.** `NDBus.cpp:135-142,229-235` and
> `ND_BUS_SLAVE.v:160-166` assert BINPUT in step 3 and only drive BDRY (with BDAP) on BINACK
> falling, as for an IOX read. `nd_bus_slave.c` did the same until 2026-12-01. A real ND-100 CPU
> takes the code at BDRY ("AT THE RECEPTION OF BDRY": BD → DBR → A); whether it would answer
> BINACK to a BINPUT in an IDENT cycle is not known, so the slave no longer depends on it.

### 5.3 Daisy chain and side effects

- A card that owns the identified interrupt **captures** INIDENT (stops the chain); otherwise it
  passes INIDENT through to OUTIDENT with minimal delay [CONN:708-715, MANUAL].
- After a successful IDENT the interface's **interrupt enable is auto-reset**; the driver must
  re-enable it after servicing [CONN:1516-1518].

```
IDENT:  BAPR↓ (capture encoded level 004/011/022/043)
        OUTIDENT↓ → decode level, IDENT(level)
                    hit  → drive ~idcode + BINPUT
                    miss → release BD, no BINPUT (CPU reads 0)
        BINACK↓ → (if hit) drive ~idcode + BDAP + BDRY
        OUTIDENT↑ → clear, release BD
```

---

## 6. DMA cycle (our card is the bus MASTER)

When the card is a DMA controller (floppy DMA, SMD), **it** is the bus master and drives the
whole cycle; memory is the responder. This is `ND_DMA_MASTER.v` [MASTER]. The protocol is
per [MANUAL] chapter V and [DMADOC].

> **Terminology (from the manual, easy to get backwards):**
> - **DMA output (to device) = memory READ cycle** — data flows memory → controller.
>   V.4 Case 1, Figure V.4.1 [DMADOC:232].
> - **DMA input (from device) = memory WRITE cycle** — data flows controller → memory.
>   V.4 Case 2, Figure V.4.2 [DMADOC:252].
>
> The direction word on the bus is **BINPUT: low = memory write, high = memory read**
> [MASTER:206], latched by memory at BAPR.

### 6.1 The bus-request phase you MUST follow before any DMA transfer

A DMA controller may **not** touch BD until it has been granted. The request/grant sequence
[MASTER:9-20 header, 196-210; DMADOC:151-190; MANUAL:3056-3268]:

1. **Assert BREQ** (wired-OR bus request) and wait [MASTER:198-200; MANUAL:3064].
2. **BCU asserts BMEM.** Its **leading edge FREEZES the DMA request status** on all
   controllers: only a controller whose BREQ was active *before that edge* takes part in this
   grant round [MASTER:115-124,167-171; DMADOC:156-161; MANUAL Figure V.4.1 "DMA REQ. STATUS
   IS FROZEN"]. This is the `s_req_frozen` / `s_frozen_eff` latch in the RTL.
3. **BCU issues the grant** ~100 ns after the BMEM leading edge, entering the daisy chain as
   INGRANT [DMADOC:162-167]. Each card either **consumes** the token (if it had a frozen
   request) or **passes it through** to the next lower-priority slot
   [MASTER:126-135 `OUTGRANT_n = INGRANT_n | s_claiming`; MANUAL:3066].
4. **Granted:** the winning controller **releases BREQ** (the request is dropped *at grant*,
   not held through the transfer), then begins the address cycle [MASTER:201-209;
   DMADOC:168-178].
5. **BDRY leading edge terminates the grant**; its **trailing edge releases the bus** for the
   next allocation. **One word per allocation — block transfers re-request** per word
   [MASTER:19-20,248-281; DMADOC:179-186].

> Priority: nearest card to the CPU wins; empty slots must strap INGRANT→OUTGRANT to keep the
> chain intact [DMADOC:188-190]. A request raised *after* the BMEM edge waits for the next
> round [MASTER:193-195].

### 6.2 Address cycle (common to read and write)

Once granted [MASTER:201-209]:
- Drive the 24-bit physical address: `BD_23_0_n_OUT <= ~s_addr` [MASTER:204].
- Assert **BAPR** [MASTER:205]. Memory latches the address on its leading edge.
- Drive **BINPUT** = direction: `s_wr ? 0 : 1` (low = write) [MASTER:206].
- Hold the address for the strobe window, then deassert BAPR and (unless `BINPUT_HOLD`)
  release BINPUT — direction was already latched at BAPR [MASTER:213-222].

### 6.3 Data cycle — memory READ (DMA output to device) — Figure V.4.1

[MASTER:223-260 read path; DMADOC:232-250]:
1. Master removes the address, leaving BD free: `BD_23_0_n_OUT <= 24'hFFFFFF` [MASTER:228].
2. Master asserts **BDAP** meaning *"BD is free — memory may drive data"* [MASTER:230;
   DMADOC:234-236].
3. Memory drives read data on BD and asserts **BDRY** when valid [DMADOC:237-238].
4. Master strobes the data at the BDRY leading edge: `dma_rdata <= ~BD_23_0_n_IN[15:0]`
   [MASTER:243-252], then releases BDAP and BD → ST_END [MASTER:255-258].

### 6.4 Data cycle — memory WRITE (DMA input from device) — Figure V.4.2

[MASTER:223-260 write path; DMADOC:252-270]:
1. Master drives the write data on BD **combined with BDAP** = *"data present/valid"*:
   `BD_23_0_n_OUT <= ~{8'd0, s_wdata}` then `BDAP_n <= 0` [MASTER:223-230].
2. Memory strobes the data on BDAP and asserts **BDRY** = *"data accepted"* [DMADOC:260-261].
3. Master holds the write data until it releases BDAP at the BDRY leading edge [MASTER:255-256;
   DMADOC:266-268].

Memory only ever returns **BDRY** — no other control signal [DMADOC:272-276].

### 6.5 Completion and release

- BDRY **leading** edge → master releases its strobes/data → ST_END [MASTER:248-259].
- BDRY **trailing** edge → `dma_ack` pulse to the client, start the recovery gap, back to
  IDLE (or the buffered next request under `EARLY_REREQ`) [MASTER:263-281].

```
DMA (master):  BREQ↓  →  wait BMEM↓ (freezes requests) + INGRANT
               grant  →  release BREQ, drive ~addr + BAPR + BINPUT(dir)
               addr done → BAPR↑
               READ:  BD free + BDAP → memory drives data + BDRY → strobe ~data
               WRITE: drive ~data + BDAP → memory strobes + BDRY(accepted)
               BDRY↓ release strobes → BDRY↑ release bus, dma_ack (one word)
```

### 6.6 Build-time parameters and one open question (not assumptions — from the RTL)

`ND_DMA_MASTER.v` exposes these, with the correct default marked in the source:

- `BINPUT_HOLD` (default 0): release BINPUT with BAPR (correct — direction is latched at
  BAPR); 1 = hold to BDRY (conservative validation variant) [MASTER:42-48].
- `EARLY_REREQ` (default 0): whether a request arriving mid-transfer is buffered and BREQ
  re-asserted in the cycle tail. **Open question, both variants unit-tested** [MASTER:49-54].
- `MIN_GAP_TICKS` (default 32): recovery gap between granted cycles — **measured** on the
  full-RTL gate; a back-to-back re-request wins the grant but the RAM cycle never happens
  [MASTER:55-64].
- `TIMEOUT_TICKS`: local sim hang-guard only; the real guard is the BCU's 8 µs timer →
  MOR/PES bit 14 on a DMA memory-out-of-range [MASTER:38-41; DMADOC:192-199].

### 6.7 Implementation — the `nd_bus_master` FSM (verified against the RTL)

The master is a 5-state synchronous machine; the portable C twin
`src/bus/nd_bus_master.c` is a line-for-line port of `ND_DMA_MASTER.v`, host-tested by
`test/host/test_bus_master.c` against a BCU+memory model mirroring `nd_dma_master_tb.v`.
The states and their exact edges:

| State | Waits for | On entry / transition |
|---|---|---|
| **IDLE** | `dma_req` | latch wr/addr/wdata → REQ |
| **REQ** | BMEM + INGRANT + our request **frozen** | assert BREQ (only after the recovery gap); on grant: release BREQ, drive `~addr`+BAPR, BINPUT=dir → ADDR |
| **ADDR** | a 2-clock strobe (`phase_cnt`) | after the hold: BAPR↑; release BINPUT (unless `BINPUT_HOLD`); write → drive `~wdata`, read → free BD; assert BDAP → DATA |
| **DATA** | BDRY | read: capture data; then release BDAP/BD/BINPUT → END |
| **END** | BDRY **trailing** edge | `dma_ack`, start recovery gap; `EARLY_REREQ`? → REQ with buffered word, else IDLE |

Three details worth stating precisely (they go beyond §6.1–6.5):

- **The request-freeze is a two-part test.** `req_frozen` latches our BREQ status at the BMEM
  leading edge; `frozen_eff = req_frozen || (bmem_fall && state==REQ && BREQ asserted)` also
  covers the edge cycle itself (the register updates one clock later). Only `frozen_eff` gates
  the grant — a request raised *after* the BMEM edge is not frozen in and waits for the next
  round [MASTER:117-124, 196-210].
- **Read capture prefers the LAST DRIVEN value of the data window, not the value at the BDRY
  edge.** On the real backplane the data holds through BDRY, but the board's internal
  BDRY25/BDRY50 delay chains can release the data drivers *before* the externally visible BDRY
  edge. So the master latches BD whenever it is driven during DATA (`rd_capture`) and uses that
  in preference to `~BD_IN` sampled at the BDRY edge [MASTER:236-252]. (§6.3 said "strobe at
  the BDRY leading edge" — true as the *timing reference*, but the value taken is the
  last-driven one; this note supersedes that simplification.)
- **The granted master holds the daisy-chain token for the whole transfer.**
  `OUTGRANT = INGRANT | claiming`, where `claiming = (REQ && frozen) || ADDR || DATA || END`.
  If the token leaked past a granted master mid-cycle, a downstream requester would start its
  own cycle on the occupied bus [MASTER:126-135]. An un-frozen requester in REQ passes the
  token straight through.

---

## 7. Interrupts (BINT10-13)

A device requests an interrupt by pulling its level's **BINT** line (wired-OR, active low).
In [SLAVE] the lines are `BINT1x_n = ~int_pending[x]` — the OR of all cores' pending flags on
that level [SLAVE:68-72]. In [NDBus] `deviceManager.Tick()` returns the interrupt bitmask and
`BINT1x_n = (bits & (1<<1x)) ? 0 : 1` [NDBus:292-302]. The CPU services the request by later
issuing `IDENT PL xx` (§5) to find which device, which auto-clears that device's enable.

Standard level usage [CONN:562-565]: **10** = PIO output channels, **11** = DMA controllers,
**12** = PIO input channels, **13** = real-time clock / special.

---

## 8. Which module does the card use?

| The card is… | Uses | Drives | Responds with |
|---|---|---|---|
| a PIO/DMA **slave** answering the CPU (IOX/IDENT) | `ND_BUS_SLAVE.v` semantics | BINPUT, BDAP, BDRY, BD, BINT | on CPU's BAPR/BIOXE/BINACK/OUTIDENT |
| a **DMA bus master** moving words to/from memory | `ND_DMA_MASTER.v` semantics | BREQ, BAPR, BINPUT(dir), BDAP, BD | on BCU's BMEM/INGRANT and memory's BDRY |

A real controller is often both: it answers IOX to be programmed (slave) *and* runs DMA
(master) to move the data. The two roles use disjoint signal sets and never overlap in time —
IOX/IOXT uses BIOXE/BINACK; DMA uses BMEM/BDAP/BINPUT; IDENT uses OUTIDENT [DMADOC; MANUAL:
"the two bus cycle types use different signal sets"].

---

## 9. Cross-reference

- **Portable C twins of the two RTL modules (host-tested against the same stimuli as the
  RTL testbenches):**
  - Slave (IOX/IDENT): `src/bus/nd_bus_slave.c` ← `ND_BUS_SLAVE.v`/`NDBus.cpp`;
    tests `host_bus_slave` (fake device) + `host_bus_integration` (real registry).
  - DMA master: `src/bus/nd_bus_master.c` ← `ND_DMA_MASTER.v`; test `host_bus_master`
    (co-sim vs a BCU+memory model mirroring `nd_dma_master_tb.v`).
- Firmware classifier extraction plan (fixing the inversion / direction / IDENT-decode bugs
  this doc pins down): `docs/TESTING.md (was HOST-TESTABILITY.md)`.
- Connector pinout, buffer parts, timing windows (50 ns BAPR, 100 ns IDENT):
  `docs/BUS-PROTOCOL.md (was ND-100-BUS-C-CONNECTOR.md)`.
- Full DMA figure-by-figure derivation: `nd-120/Verilog/docs/nd100-bus-dma.md`.
- Primary manual: `NDInsight/Reference-Manuals/ND-06.016.01_NORD-100_Input_Output_System.md`
  (chapters III = IOX, IV = IDENT, V = DMA).

## ND-100 System Bus - C Connector Signal Reference

*(Was `docs/design/ND-100-BUS-C-CONNECTOR.md`.)*

### Overview

The C connector carries the standard ND-100 system bus (ND-BUS) shared between the CPU, memory, and all I/O controllers on the backplane. This connector is common to the ND-100, ND-110, and ND-120 machines.

#### Physical Connector

The C connector uses the **DIN 41612** standard connector (Type C, 3 rows x 32 pins = 96 pins), 2.54mm pitch.

| Location | Connector Type | Details |
|----------|---------------|---------|
| **Backplane** | Female socket (receptacle) | Straight through-hole, PCB solder mount, 3x32 pin |
| **CPU / Controller cards** | Male pin header | Right-angle, 3x32 pin, gold plated contacts |

The ND-BUS C connector layout is **similar to, but not identical to, the EuroBus** (IEEE 796 / Eurocard bus). Key similarities and differences:

| Feature | EuroBus | ND C-Connector |
|---------|---------|----------------|
| Connector | DIN 41612 | DIN 41612 |
| Rows | 3 (a, b, c) | 3 (A, B, C) |
| Pins per row | 32 | 32 |
| Pin 32 (a, b, c) | GND | GND |
| Pin 1 | +5V | **GND** |
| Pin 2 | -- | **+5V** |
| Power distribution | Scattered (pins 13a, 15a, 19a, 24a) | **Grouped at pins 24-31** |

**Important**: Despite sharing the same physical connector, the ND C-Connector and EuroBus are **not electrically compatible**. The different power pin assignments mean that inserting an ND card into a EuroBus backplane (or vice versa) could short power to signal pins and cause damage.

The ND design groups all power and ground pins at the edges of the connector (pins 1-2 and 24-32), keeping the signal pins concentrated in the middle range (pins 3-23). This provides good ground distribution with GND at pins 1, 11, 24, and 32 on all three rows.

#### Signal Logic Levels

> **All signals are active LOW (active low / negative logic / accent low)**

| Logic State | Voltage Range | Physical Level |
|-------------|---------------|----------------|
| Active (asserted, logic "1") | 0.0V - 0.5V | LOW |
| Inactive (negated, logic "0") | 2.4V - 5.0V | HIGH |

This is standard TTL negative logic. An "asserted" or "active" signal is driven LOW.

#### Bus Timing

One bus cycle should not last longer than **8 microseconds**.

#### Source/Used Legend

The Source and Used columns use these abbreviations:

| Code | Meaning |
|------|---------|
| C | CPU (controlling unit) |
| M | Memory |
| I | I/O interface |
| P | Power supply unit |
| E | Future extensions only |
| X | Bus expander |

**Direction from CPU perspective:**

| Source Code | CPU Direction | Meaning |
|-------------|---------------|---------|
| C | Output | CPU drives this signal |
| I | Input | I/O interface drives, CPU receives |
| M | Input | Memory drives, CPU receives |
| CI | Bidirectional | CPU or I/O can drive |
| MI | Input | Memory or I/O drives, CPU receives |
| CMI | Bidirectional | CPU, Memory, or I/O can drive (tri-state) |
| P | Power | Power supply, not a logic signal |
| E | Reserved | Future extensions |

---

### Electrical Characteristics

#### Backplane Termination (ND, 1988) - the authority for pull-ups and idle levels

**Source:** Norsk Data, "ND-100 / General Product Information - ND-100-BUS termination", dated
30 June 1988 (880630). Typed out in full in NDInsight (RetroCoreLabs/NDInsight):
`SINTRAN/Devices/BusSignals/ND-100-BUS-TERMINATION.md`. The per-signal facts are also in
ND-Schematics (RetroCoreLabs/RetroSchematic): `src/catalog/signals/nd-bus-nd100.json`
(`termination` on each signal, and the `disagreementsTermination` block).

The **backplane** ends the bus lines at **both ends** with a resistor to the supply and a resistor
to ground (a "split" or Thevenin termination). A line therefore sees two of each in parallel.

| Group | Lines | Each end | Both ends together | Idle (rest) level |
|---|---|---|---|---|
| Data / address | BD0-BD23 (24) | 220 ohm to +5V, 330 ohm to GND | 110 ohm up, 165 ohm down (66 ohm from 3.0 V) | **3.0 V** |
| Control | LOAD, BREQ, RESTART, RUN, BINT10-13, BINT15, CONTINUE, STOP, SEMRQ (a17), BLANK, BINPUT, BPARERR (b18), BDAP, BIOXE, BAPR, BERROR, BCRQ (20) | 180 ohm to +5V, 390 ohm to GND | 90 ohm up, 195 ohm down (61.6 ohm from 3.42 V) | **3.4 V** |
| Control on standby power | BREF, BDRY, BINACK, BMCL, BMEM, BMINH (6) | 180 ohm to **+5V standby**, 390 ohm to GND | as above | **3.4 V** |
| Not terminated | PA0-PA3, INCONTR/OUTCONTR, INIDENT/OUTIDENT, INGRANT/OUTGRANT | - | - | set by whatever drives them |

What follows from this for a card designer (LOKI included):

- **A card does not provide its own bus pull-ups.** Every terminated line is already pulled up
  (and down) on the backplane. Extra pull-ups on a card only add to the current a driver must sink.
- **Idle lines rest at about 3.0 V (BD) and 3.4 V (control), not at 5 V.** They are still a clean
  TTL HIGH (above 2.0 V). With a +5.25 V supply (+5 %) the control lines rest at 3.59 V and BD at
  3.15 V.
- **Current a driver must sink to pull one line LOW** (current through the two pull-ups, minus the
  small current the two pull-downs take from the line):

  | Line group | Line at 0 V | Line at 0.4 V | Line at 0.5 V |
  |---|---|---|---|
  | Control (two 180 ohm to +5V) | 5.0/90 = **55.6 mA** | 4.6/90 - 0.4/195 = **49.1 mA** | 4.5/90 - 0.5/195 = **47.4 mA** |
  | BD (two 220 ohm to +5V) | 5.0/110 = **45.5 mA** | 4.6/110 - 0.4/165 = **39.4 mA** | 4.5/110 - 0.5/165 = **37.9 mA** |

  With a +5.25 V supply add about 2.8 mA (control) and 2.3 mA (BD). If a card on the bus also
  has its own 4.7 kOhm pull-up on the line (see the 3202D notes below), add about 1 mA per such
  resistor. So a driver on a control line must sink **about 50 mA** at a valid LOW (0.4-0.5 V),
  and a BD driver **about 40 mA**. (ND's own cards use 7406/7407/7438 open-collector and 74AS648
  drivers on these lines; their output-low ratings were not looked up for this note.)
- **Settled 2026-11-30 (hardware review):** 74LVC06/07 and 74LVC245 at 3.3 V (24 mA at 0.55 V)
  cannot. LOKI rev1 now drives the control lines and BINT10-13 with N-MOSFETs (DMG1012T, VOL
  ≤ 28 mV at 55 mA) and BD0-23 with 74LVT16245B (VOL ≤ 0.5 V at 32 mA, ≤ 0.55 V at 64 mA). ND's
  own 3207 uses 7438 and 74S240 (VOL ≤ 0.55 V at 64 mA). Details: `BUS-INTERFACE-HW.md (was BUS-DRIVE-REVIEW.md)`.
- **Which slot is "an end"**, and which pack pin carries which line on a real backplane, is not on
  the sheet. The sheet is general ND-100 information; that it also applies to the ND-100 Compact
  backplane (324409) is assumed, not stated.

Where this document below says the pull-ups are "on the CPU card", that comes from reading the
ND-120 3202D CPU card schematic. It is kept as what that card carries, but it is **not** what holds
the bus lines up: the backplane termination above does that, on every line except the ten listed
as not terminated.

#### Pull-Up Resistors (on the ND-120 3202D CPU card)

All **BD (Bus Data)** signals have **4.7K pull-up resistor networks** in 4610X_101_472 SMD package format on the 3202D CPU card. These pull the bus lines HIGH (inactive) when no device is driving them. (They are in parallel with the backplane termination above, which sets the actual idle level of 3.0 V.)

The following signals have **pull-up resistors on the CPU card input side** (before the 74F244 input buffer). The pull-ups hold these lines HIGH (inactive/negated) when no device is driving them LOW. I/O controllers driving these signals **must** use open-drain/open-collector outputs.

| Signal | CPU Card Pull-Up | Input Buffer | Notes |
|--------|-----------------|--------------|-------|
| /LOAD | Yes | 74F244 | CPU crate only |
| /RESTART | Yes | 74F244 | CPU crate only |
| /CONTINUE | Yes | 74F244 | CPU crate only |
| /STOP | Yes | 74F244 | CPU crate only |
| /BREQ | Yes | 74F244 | Bus Request (DMA) |
| /BINT 10 | Yes | 74F244 | Interrupt level 10 (lowest priority) |
| /BINT 11 | Yes | 74F244 | Interrupt level 11 |
| /BINT 12 | Yes | 74F244 | Interrupt level 12 |
| /BINT 13 | Yes | 74F244 | Interrupt level 13 |
| /BINT 15 | Yes | 74F244 | Interrupt level 15 (highest priority) |

The "/" prefix denotes active-low signals.

#### CPU Input Signals via 74F244 (Tri-State Bus Receiver)

The **74F244** is an octal buffer/line driver with **tri-state outputs**, used here as a **bus receiver** on the CPU input path. It buffers incoming bus signals before they reach the CPU internal logic, providing:

- **Input protection** for the CPU's internal ICs
- **Signal conditioning** (clean TTL levels to internal logic)
- **Electrical isolation** between the bus and CPU internals

The pull-up resistors on the **input side** (bus side) of the 74F244 ensure that when no device is asserting a signal, the input reads HIGH (inactive). When an I/O controller asserts the signal (pulls LOW via open-collector/open-drain), the 74F244 passes the LOW through to the CPU.

| Signal | Direction | Input Buffer | Pull-Up | Notes |
|--------|-----------|-------------|---------|-------|
| /LOAD | Bus to CPU | 74F244 | Yes | Wired-OR. CPU crate only |
| /BREQ | Bus to CPU | 74F244 | Yes | Bus Request for DMA. Wired-OR |
| /RESTART | Bus to CPU | 74F244 | Yes | Wired-OR. CPU crate only |
| /CONTINUE | Bus to CPU | 74F244 | Yes | Wired-OR. CPU crate only |
| /STOP | Bus to CPU | 74F244 | Yes | Wired-OR. CPU crate only |
| /BINT 15 | Bus to CPU | 74F244 | Yes | Interrupt level 15 (highest). Wired-OR |
| /BINT 13 | Bus to CPU | 74F244 | Yes | Interrupt level 13. Wired-OR |
| /BINT 12 | Bus to CPU | 74F244 | Yes | Interrupt level 12. Wired-OR |
| /BINT 11 | Bus to CPU | 74F244 | Yes | Interrupt level 11. Wired-OR |
| /BINT 10 | Bus to CPU | 74F244 | Yes | Interrupt level 10 (lowest). Wired-OR |

> **Controller design confirmation**: Your controller card does **not** need to add pull-ups for these signals. Use open-collector or open-drain outputs to assert (pull LOW). When your controller releases the signal (output off), the **backplane termination** (180 ohm to +5V / 390 ohm to GND at both ends, ND 1988 sheet, see "Backplane Termination" above) returns the line to its 3.4 V idle level. The CPU card's own pull-ups, where present, are in parallel with it. (Corrected 2026-11-30: this note used to say the CPU card's pull-ups do it.)

#### CPU Input Signals via 74F244 (Without Pull-Up)

The following signals also enter the CPU through **74F244** bus receivers, but **without** pull-up resistors on the CPU card input side. These signals are either driven by other devices that provide their own pull-ups, or are actively driven (not wired-OR) and do not need pull-ups.

| Signal | Direction | Input Buffer | Pull-Up | Notes |
|--------|-----------|-------------|---------|-------|
| /SEMRQ (a17; 1980 name PANREQ) | Bus to CPU | 74F244 | **No** | Readback. CPU schematic name: SEMREQ (CPU also drives via 7438). Backplane-terminated 180/390 |
| /BINPUT | Bus to CPU | 74F244 | **No** | Bus Input readback (CPU also drives via 7407) |
| /BPARERR (b18; 1980 name BPERR) | Bus to CPU | 74F244 | **No** | Bus Parity/ECC Error from memory. Backplane-terminated 180/390 |
| /BDAP | Bus to CPU | 74F244 | **No** | Bus Data Present |
| /BDRY | Bus to CPU | 74F244 | **No** | Bus Data Ready readback (CPU also drives via 74F241) |
| /BAPR | Bus to CPU | 74F244 | **No** | Bus Address Present readback (CPU also drives via 7407) |

> **Note on readback signals**: Several signals appear in both the CPU output list (driven via 7407/7438/74F241) and this CPU input list (received via 74F244). This is because the CPU needs to **read back** the state of signals it also drives. For example, /BAPR is driven out via the 7407 open-collector buffer, but also read back via the 74F244 so the CPU can monitor the actual bus state. This is standard practice for bus controllers that participate in shared-bus protocols.

> **Controller design note**: Since these signals have **no pull-up on the CPU card**, if these are wired-OR signals, the pull-up must exist elsewhere (backplane termination or another card). If you are designing a controller that drives /BDAP or /BDRY, verify that a pull-up exists somewhere in the system. If your controller is the only device in the system besides the CPU, you may need to provide the pull-up on your card.
>
> **Settled (2026-11-30):** ND's sheet "ND-100-BUS termination" (General Product Information, 30 June 1988) says the backplane ends every control line at both ends with 180 ohm to +5V and 390 ohm to ground (BREF, BDRY, BINACK, BMCL, BMEM and BMINH to +5V standby instead), and BD0-23 with 220/330 ohm. BDAP and BDRY are therefore pulled up by the backplane, not by a card. Full table: NDInsight `SINTRAN/Devices/BusSignals/ND-100-BUS-TERMINATION.md`.

#### CPU Output Signals via 7407 (Open-Collector Buffer)

The following signals are driven **out from the ND-120 3202D CPU** through a **7407** hex buffer (non-inverting, open-collector output).

**7407 output behavior:**

- **Asserted (active)**: Output transistor turns ON -- **pulls line DOWN to GND** (sinks current)
- **Negated (inactive)**: Output transistor turns OFF -- **line floats HIGH** via external pull-up resistor

This means the 7407 can only actively drive LOW. It cannot drive HIGH -- the HIGH state is passive, provided by the pull-up resistor. Multiple open-collector outputs can safely share the same bus line (wired-OR) because no device actively drives HIGH. The HIGH-state voltage is determined by the pull-up resistor and its supply voltage, not by the 7407.

| Signal | Direction | Type | Notes |
|--------|-----------|------|-------|
| /BINPUT | CPU Output | Open-collector (7407) | Bus Input request. Wired-OR compatible |
| /BREF | CPU Output | Open-collector (7407) | Bus Refresh request to memory |
| /BAPR | CPU Output | Open-collector (7407) | Bus Address Present (address strobe). Wired-OR compatible |
| /RUN | CPU Output | Open-collector (7407) | CPU running indicator. CPU crate only |
| /BMINH | CPU Output | Open-collector (7407) | Bus Memory Inhibit during power transitions |

#### CPU Output Signal via 7406 (Open-Collector Inverting Buffer)

The **7406** is a hex **inverting** buffer with open-collector outputs (6 independent NOT gates). Same pull-down/float-high output behavior as the 7407, but the signal is **inverted** between the CPU internal logic and the bus.

**7406 output behavior:**

- **Input HIGH (internal CPU logic = 1)**: Output transistor turns ON -- **pulls line DOWN to GND**
- **Input LOW (internal CPU logic = 0)**: Output transistor turns OFF -- **line floats HIGH** via pull-up

This means the CPU's internal logic sense is **opposite** to what appears on the bus. The CPU asserts the signal internally as HIGH, and the 7406 inverts it to active-LOW on the bus.

| Signal | Direction | Type | Notes |
|--------|-----------|------|-------|
| /BMCL | CPU Output | Open-collector (7406, inverting) | Bus Master Clear. Wired-OR compatible. Inverted from CPU internal logic |

#### Bus Interface IC Summary (ND-120 3202D CPU Card)

##### CPU Outputs (driving signals onto the bus)

| IC | Type | Inverting? | Output | Signals |
|----|------|-----------|--------|---------|
| **7407** | Hex buffer | No | Open-collector, pull-down / float-high | /BINPUT, /BREF, /BAPR, /RUN, /BMINH |
| **7406** | Hex inverter | **Yes** | Open-collector, pull-down / float-high | /BMCL |
| **7438** | Quad 2-input NAND | **Yes** (NAND) | Open-collector, pull-down / float-high | /PANREQ*, /BDAP, /BMEM |
| **74F00** | Quad 2-input NAND | **Yes** (NAND) | **Push-pull (totem-pole)** | /OUTGRANT |
| **74F241** | Octal buffer/driver | Mixed | **Tri-state push-pull** | /OUTIDENT, /BIOXE, /BINACK, /BERROR, /BDRY, /IOXERR**, /MOR** |
| **74AS648** | Octal bus transceiver | **Yes** (inverting) | **Tri-state push-pull** | /BD0 - /BD23 (output direction) |

##### CPU Inputs (receiving signals from the bus)

| IC | Type | Pull-Up on Input? | Signals |
|----|------|-------------------|---------|
| **74F244** | Octal buffer (bus receiver) | **Yes** | /LOAD, /BREQ, /RESTART, /CONTINUE, /STOP, /BINT15, /BINT13, /BINT12, /BINT11, /BINT10 |
| **74F244** | Octal buffer (bus receiver) | **No** | /PANREQ*, /BINPUT, /BPERR, /BDAP, /BDRY, /BAPR |
| **74ALS534** | Octal D flip-flop (inverting) | 4.7K network | /BD0 - /BD23 (input direction) |

**Table footnotes:**

\* **Pin A17.** The 1980 bus table names it **PANREQ** (Panel Request, source I, used C). ND's 1988 termination sheet names it **SEMRQ** (source C, used M) and terminates it 180/390 ohm to +5V like any control line. The ND-120 3202D CPU card schematic labels it **SEMREQ**, and the NDInsight spreadsheet and the ND-120 Verilog (`SEMRQ_n`) also use SEMRQ. Same pin; which name and direction is right for which machine is recorded as a disagreement in ND-Schematics `src/catalog/signals/nd-bus-nd100.json` (`disagreementsTermination`) and is **not settled**. (Corrected 2026-11-30: this footnote used to say PANREQ is "the bus-level name" and SEMREQ only the CPU-internal name.)

\*\* **IOXERR** (I/O Execute Error) and **MOR** (Memory Out of Range) share the 74F241 with the bus signals but are **not exposed on the C connector**. They are CPU-internal signals only. They are listed here because they occupy channels on the same IC.

##### Output Type Summary

**Open-collector outputs** (7407, 7406, 7438): Pull LOW to assert, float HIGH via pull-up resistor. Safe for wired-OR bus signals. Controllers can safely share these lines with open-collector/open-drain drivers.

**Tri-state push-pull outputs** (74F241): Actively drive both HIGH and LOW when enabled, high-impedance when disabled. CPU enables these only during the correct bus phase. Controllers must never drive these signals at the same time as the CPU.

**Push-pull output** (74F00): Actively drives both HIGH and LOW at all times. Only safe on point-to-point connections (daisy-chain).

#### CPU Output Signal via 74F00 (Push-Pull Totem-Pole) -- OUTGRANT

The **74F00** is a quad 2-input NAND gate with **push-pull (totem-pole) outputs**. Unlike the 7406/7407 open-collector drivers, the 74F00 **actively drives both HIGH and LOW**.

**74F00 output behavior:**

- **Asserted**: Output actively drives **LOW** (transistor sinks to GND)
- **Negated**: Output actively drives **HIGH** (transistor sources from VCC)

| Signal | Direction | Type | Notes |
|--------|-----------|------|-------|
| /OUTGRANT | CPU Output | Push-pull (74F00, NAND) | DMA grant daisy-chain output. **Not wired-OR safe** |

> **WARNING -- OUTGRANT is NOT a shared bus signal**: The 74F00 push-pull output will actively fight any other driver on the same line. This is acceptable because **OUTGRANT is a point-to-point daisy-chain signal** -- it connects only to the INGRANT input of the adjacent card slot. It is never shared as a wired-OR bus signal. Each card in the chain has its own OUTGRANT driving only the next card's INGRANT.

> **Controller design rule**: Your controller card must **never drive OUTGRANT onto a shared bus line**. OUTGRANT connects only to the INGRANT of the next lower-priority slot. Your controller's OUTGRANT driver can safely be push-pull (totem-pole) because it is a dedicated point-to-point connection, not a shared bus. However, if your controller does not implement DMA, you **must** still pass INGRANT through to OUTGRANT (wire them through or use a buffer) to maintain the daisy-chain for cards in lower-priority slots.

#### CPU Output Signals via 7438 (Open-Collector NAND)

The **7438** is a quad 2-input NAND gate with **open-collector outputs**. Same pull-down/float-high behavior as the 7406/7407, but with NAND logic (output is LOW only when both inputs are HIGH).

- Can pull LOW (sink current)
- Cannot drive HIGH -- requires external pull-up resistor
- Safe for wired-OR bus signals

| Signal | Direction | Type | Notes |
|--------|-----------|------|-------|
| /PANREQ | CPU Output | Open-collector (7438, NAND) | Panel Request. CPU schematic name: SEMREQ. Wired-OR compatible |
| /BDAP | CPU Output | Open-collector (7438, NAND) | Bus Data Present. Wired-OR compatible |
| /BMEM | CPU Output | Open-collector (7438, NAND) | Bus Memory cycle. Wired-OR compatible |

> **Design implication**: /BDAP is driven open-collector from the CPU, so a DMA controller card, which must assert /BDAP itself during its own memory cycle, can safely do so with an open-collector/open-drain output. /BMEM is different: only the BCU on the CPU card drives it (it issues /BMEM when it grants a DMA request, ND-06.016.01 sec. V.4). A DMA controller reads /BMEM and never drives it. (Corrected 2026-12-01; ND's 3207 controller has /BMEM as an input only.)

#### CPU Output Signals via 74F241 (Tri-State Bus Driver)

The **74F241** is an octal buffer/line driver specifically designed for bus driving. It has **tri-state push-pull outputs** with two enable controls (active-high and active-low) for each half of the buffer (4 channels each).

**74F241 output behavior:**

- **Enabled + Asserted**: Output actively drives **LOW**
- **Enabled + Negated**: Output actively drives **HIGH**
- **Disabled (tri-state)**: Output is **high-impedance** -- completely disconnected from the bus

The 74F241 has mixed inverting/non-inverting buffers: one group of 4 is inverting, the other group of 4 is non-inverting. The CPU design selects the appropriate group for each signal.

| Signal | Direction | Type | Notes |
|--------|-----------|------|-------|
| /OUTIDENT | CPU Output | Tri-state (74F241) | Interrupt ident daisy-chain output |
| /BIOXE | CPU Output | Tri-state (74F241) | I/O Execute strobe |
| /BINACK | CPU Output | Tri-state (74F241) | Bus Input Acknowledge |
| /IOXERR | CPU Output | Tri-state (74F241) | I/O Execute Error |
| /MOR | CPU Output | Tri-state (74F241) | Memory Out of Range |
| /BERROR | CPU Output | Tri-state (74F241) | Bus Error |
| /BDRY | CPU Output | Tri-state (74F241) | Bus Data Ready |

> **CRITICAL -- Tri-state signals require careful timing**: Unlike the open-collector signals (7407/7406/7438), the 74F241 outputs actively drive **both HIGH and LOW** when enabled. The CPU enables these outputs only during the appropriate bus phase and disables them (high-impedance) at all other times. A controller card that also drives any of these signals (e.g., BDRY during DMA) **must not** drive at the same time as the CPU. Bus contention between two push-pull drivers will cause excessive current and potential damage to both the CPU's 74F241 and the controller's driver IC.

> **Controller design note for BDRY**: The CPU drives BDRY via tri-state (74F241), and I/O controllers also drive BDRY (as a wired-OR signal). This works because the CPU only enables its BDRY driver during cycles where the CPU is the responding device (e.g., memory cycles). During I/O cycles, the CPU's BDRY driver is tri-stated, and the I/O controller's open-collector BDRY is safe to assert. The bus protocol ensures only one side drives at a time.

> **Design implication for open-collector signals**: Since the 7407/7406/7438 CPU outputs are open-collector, controller cards that also need to drive BINPUT, BAPR, or BMCL (e.g., for DMA or reset) can safely do so with their own open-collector/open-drain drivers. There is no risk of bus contention on these signals because neither side has a totem-pole output that could fight the other.

> **Pull-up note**: The pull-up resistors for open-collector signals may be on the CPU card, on the backplane, or on a bus termination card. When designing a controller, do not add additional pull-ups without checking if one already exists, as parallel pull-ups reduce the effective resistance and increase the LOW-state current sink requirement.
>
> **Settled (2026-11-30):** ND's sheet "ND-100-BUS termination" (General Product Information, 30 June 1988) says the backplane ends every control line at both ends with 180 ohm to +5V and 390 ohm to ground (BREF, BDRY, BINACK, BMCL, BMEM and BMINH to +5V standby instead), and BD0-23 with 220/330 ohm. BDAP and BDRY are therefore pulled up by the backplane, not by a card. Full table: NDInsight `SINTRAN/Devices/BusSignals/ND-100-BUS-TERMINATION.md`.

#### BD 0-23 Bus Connection on ND-120 3202D CPU

The BD 0-23 bus data lines use **separate ICs for input and output** on the ND-120 3202D CPU card:

**Input path (bus to CPU):** Via **74ALS534** (x3 for 24 bits) - Octal D-type edge-triggered flip-flop with **inverting** outputs and 3-state.

- Latches bus data at a precise clock edge, providing **stable data capture** decoupled from bus timing
- ALS (Advanced Low-power Schottky) -- slower but lower power, ideal for stable sampling
- The 4.7K pull-up resistor networks on the BD lines hold them HIGH (inactive) when no device is driving (in parallel with the backplane's 220/330 ohm termination, which sets the idle level at 3.0 V)
- Output enable can isolate the latch outputs from internal CPU logic when needed

**Output path (CPU to bus):** Via **74AS648** (x3 for 24 bits) - Octal bus transceiver/register with **inverting** outputs and 3-state.

- High-speed Advanced Schottky transceiver (4-6 ns propagation delay) designed specifically for bus driving
- **Direction control** (DIR pin) selects transmit vs receive
- **Tri-state enable** (/OE pin) -- when disabled, outputs go high-impedance, freeing the bus for other devices
- AS (Advanced Schottky) -- very fast with strong drive capability, correct choice for bus output

**Design rationale -- separate input/output paths:**

| Function | IC | Speed | Why |
|----------|-----|-------|-----|
| Input sampling | 74ALS534 | Slower (ALS) | Stable capture at defined clock edge |
| Output driving | 74AS648 | Fast (AS) | Strong tri-state push-pull bus drive |

This combination is intentional: **fast out, stable in**. The CPU is never directly tied to the bus -- data always passes through a latch (input) or transceiver (output). This prevents contention and timing hazards, which is essential for a multi-master shared backplane bus.

Both ICs are **inverting**, which is consistent with the active-low bus convention. Data on the CPU's internal bus is in positive logic; the inverting buffers convert it to/from the negative-logic (active-low) external bus.

> **Note**: Unlike the wired-OR control signals (7406, 7407, 7438), the BD 0-23 data lines are **fully driven push-pull** via the 74AS648. These are high-speed data lines, not open-collector.

> **WARNING**: Bus contention (two devices driving BD lines simultaneously) can damage the CPU's 74AS648 output drivers. The 74AS648 must only drive when the CPU owns the bus. Controller cards **must** use tri-state buffers and only enable their BD drivers during their allocated data phase.

**Note on /PANREQ (SEMRQ)**: This signal is both an input and output on the CPU card. It enters via 74F244 (no pull-up on the card) and is driven out via 7438 (open-collector). The CPU card schematic uses the name **SEMREQ** (Semaphore Request); the 1980 bus table names pin A17 **PANREQ** (Panel Request); ND's 1988 termination sheet names it **SEMRQ** (source CPU, used by memory) and terminates it on the backplane 180/390 ohm. The name and direction are an open disagreement between the two ND tables (see the footnote above).

**Note on INGRANT/INIDENT**: These are **not** CPU-card signals in the traditional sense. They are daisy-chain signals that arrive at each controller card's INGRANT/INIDENT pins and are either captured or passed through to OUTGRANT/OUTIDENT. The CPU originates them via OUTGRANT (74F00) and OUTIDENT (74F241). See the daisy-chain sections for details.

**Note on IOXERR and MOR**: These signals share the 74F241 IC with bus signals but are **not on the C connector**. They are CPU-internal signals only.

**Note on /BLANK**: Output Blanking signal for process interfaces (pin B17). Source: I, Used: I -- this signal passes between I/O interfaces only. A monitoring device generates it (wired-OR) and process interfaces receive it. The CPU does **not** connect to this signal. No CPU card IC traces needed.

**Note on INCONTR/OUTCONTR**: Future extensions (E). May not be connected on the 3202D CPU card.

All C connector bus signals have been accounted for. CPU card IC traces are complete for all signals that connect to the CPU.

#### Common Buffer/Driver ICs

These are the typical ICs used on original ND controller cards for interfacing with the bus:

| IC | Type | Function | Inverting? |
|----|------|----------|------------|
| 74LS240 | Octal buffer | Bus interfacing and signal buffering | **Yes** (inverting) |
| 74LS244 | Octal buffer | Data output buffering with 3-state outputs | No (non-inverting) |
| 74LS373 | 8-bit latch | Transparent latch with 3-state outputs (address latch) | No |
| 74S374 | 8-bit flip-flop | D-type edge-triggered with 3-state outputs (data latch) | No |

#### Propagation Delay Comparison - Buffer and Level Shifter ICs

When selecting interface components, propagation delay directly impacts whether the controller can meet the **50 ns BAPR address hold** window. The table below compares original 5V TTL parts with modern level-shifting alternatives:

| Component | Type | Propagation Delay | Notes |
|-----------|------|-------------------|-------|
| **74LS240** | Octal buffer (inverting) | 10-14 ns | Original ND bus IC. 5V TTL only. Not ideal for fast or low-power designs |
| **74LS244** | Octal buffer (non-inverting) | 10-14 ns | Original ND bus IC. 5V TTL only |
| **74AS648** | Bidir bus transceiver | 4-6 ns | Advanced Schottky. Fast, 5V TTL. Good for 5V-only designs |
| **74LVC245** | Bidir transceiver | 3-6 ns | 3.3V with 5V-tolerant inputs. Deterministic direction control. Ideal for push-pull buses |
| **74LVT245** | Bidir transceiver | 3-5 ns | Similar to 74LVC245, lower power, slightly faster |
| **TXB0108** | Bidir level shifter | 1-2 ns | Fastest level shifter. Push-pull, higher-speed buses |
| **TXS0108E** | Bidir level shifter | 2.5-10 ns | Auto-direction sensing. Higher delay on direction change. Best for open-drain and low-speed buses |

##### Selection Guidelines

**For 5V-only designs** (traditional TTL controller card):
- Use original-style 74LS240/244 buffers, or upgrade to 74AS648 for faster response

**For 3.3V microcontroller designs** (e.g., RP2040):

| Signal Type | Recommended IC | Reason |
|-------------|---------------|--------|
| BD 0-23 (data/address) | **74LVC245** | Deterministic direction control, 5V tolerant inputs, 3-6 ns delay. Direction pin avoids the auto-sensing glitch risk of TXS0108E |
| BAPR, BIOXE, BINACK (input strobes) | **TXB0108** or **74LVC245** | Fastest path for time-critical signals |
| BINT, BREQ, BINPUT (wired-OR outputs) | **TXS0108E** | Open-drain compatible, auto-direction works well for wired-OR |
| BDRY, BDAP (handshake) | **74LVC245** | Predictable timing for handshake signals |

##### Critical Timing Windows

There are two tight timing constraints on the ND-100 bus:

| Timing Window | Duration | Phase | Constraint |
|---------------|----------|-------|------------|
| BAPR address hold | ~50 ns | Address cycle | Controller must latch address from BD lines within this window |
| IDENT response | ~100 ns | IDENT PLxx data cycle | Controller must place IDENT code on BD lines and respond |
| Bus cycle maximum | 8000 ns (8 us) | Full cycle | Total address + data phase must complete |

The IDENT phase is particularly demanding because the controller must:
1. Receive INIDENT through the level shifter
2. Determine if it raised the specified interrupt
3. Either pass INIDENT through to OUTIDENT, or place its IDENT code on BD lines
4. All within approximately 100 ns

##### Timing Budget with Level Shifter

```
  BAPR Address Latch (50 ns window):

  74LVC245:    3-6 ns   -> 44-47 ns remaining    Comfortable
  TXB0108:    1-2 ns   -> 48-49 ns remaining    Best margin
  TXS0108E:   2.5-10 ns -> 40-47.5 ns remaining  Marginal on direction change
  74LS240:    10-14 ns  -> 36-40 ns remaining    OK for 5V TTL

  IDENT Phase (100 ns window, round-trip through level shifter):

  74LVC245:    2x 3-6 ns  = 6-12 ns  -> 88-94 ns remaining    Good
  TXB0108:    2x 1-2 ns  = 2-4 ns   -> 96-98 ns remaining    Best
  TXS0108E:   2x 2.5-10 ns = 5-20 ns -> 80-95 ns remaining   Risky on direction change
  74LS240:    2x 10-14 ns = 20-28 ns -> 72-80 ns remaining    Tight for 5V designs
```

The IDENT phase requires **round-trip** delay accounting because the signal enters the controller (INIDENT) and a response must be driven back out (OUTIDENT or BD data). With the TXS0108E worst case of 10 ns per direction change, up to 20 ns is consumed by level shifting alone, leaving only 80 ns for the controller logic.

##### Conclusions

| Component | BAPR (50 ns) | IDENT (100 ns) | Noise Immunity | Recommendation |
|-----------|-------------|----------------|----------------|----------------|
| **74LVC245** | Good (44-47 ns left) | Good (88-94 ns left) | Excellent | **Best choice** for BD lines and handshake signals |
| **74LVT245** | Good (45-47 ns left) | Good (90-94 ns left) | Excellent | Alternative to 74LVC245, slightly faster, lower power |
| **TXB0108** | Best (48-49 ns left) | Best (96-98 ns left) | Fair | Speed priority only. Less robust on noisy backplane/long traces |
| **TXS0108E** | Marginal | Risky | Good | **Not recommended** for BD lines. Auto-direction sensing adds unpredictable delay on multiplexed bus. Acceptable for slow wired-OR signals only (BINT, BREQ) |
| **74LS240** | OK (36-40 ns left) | Tight (72-80 ns left) | Excellent | Only for 5V-only designs. Too slow for 3.3V level-shifting path |

> **Recommendation**: For RP2040-based controller cards, use **74LVC245** or **74LVT245** for all bus signals. These provide deterministic direction control (no auto-sensing surprises), 5V-tolerant inputs, and sufficient speed margin for both the 50 ns BAPR window and the 100 ns IDENT phase. Reserve TXS0108E only for slow, wired-OR signals (interrupts, BREQ) where its open-drain compatibility is useful and timing is not critical.

#### Wired-OR Signals

Several signals are **wired-OR** (active LOW, open-collector or open-drain). Multiple devices can assert the signal simultaneously. These signals require pull-up resistors; ND's 1988 termination sheet puts them on the **backplane** (180 ohm to +5V / 390 ohm to GND at both ends - see "Backplane Termination" above). A driver must sink about 50 mA to pull one of them LOW.

Wired-OR signals: `BINT10-13`, `BINT15`, `BINPUT`, `BDRY`, `BAPR`, `BMCL`, `BREQ`, `LOAD`, `RESTART`, `CONTINUE`, `STOP`, `BLANK`, `BERROR`, `BCRQ`

#### Daisy-Chain Signals

These signals propagate through card positions via daisy-chain (nearest card has highest priority):

| Signal Pair | Direction | Purpose |
|-------------|-----------|---------|
| INGRANT / OUTGRANT | From CPU outward | DMA bus grant priority chain |
| INIDENT / OUTIDENT | From CPU outward | Interrupt identification priority chain |
| INCONTR / OUTCONTR | From CPU outward | Bus control priority chain (future) |

---

### Pin Assignment Table

#### Row A (Pins 1-32)

| Pin | Signal | Full Name | Source | Used By | CPU Direction | Description |
|-----|--------|-----------|--------|---------|---------------|-------------|
| 1 | GND | Ground | P | CMI | Power | Logical ground return |
| 2 | +5V | 5 Volt | P | CMI | Power | Main logic supply voltage |
| 3 | BD 1 | Bus Data 1 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 4 | BD 3 | Bus Data 3 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 5 | BD 5 | Bus Data 5 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 6 | BD 7 | Bus Data 7 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 7 | BD 9 | Bus Data 9 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 8 | BD 11 | Bus Data 11 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 9 | BD 13 | Bus Data 13 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 10 | BD 15 | Bus Data 15 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 11 | GND | Ground | P | CMI | Power | Logical ground return |
| 12 | BREF | Bus Refresh | C | M | **Output** | CPU requests memory refresh cycle |
| 13 | PA 1 | Position Address 1 | I | I | -- | Card position code. Defines device numbers of analogue and digital process interfaces |
| 14 | PA 3 | Position Address 3 | I | I | -- | Card position code. Defines device numbers of analogue and digital process interfaces |
| 15 | BINT 10 | Bus Interrupt 10 | I | C | **Input** | Interrupt level 10 (lowest priority). Wired-OR |
| 16 | BINT 12 | Bus Interrupt 12 | I | C | **Input** | Interrupt level 12. Wired-OR |
| 17 | PANREQ (1988: SEMRQ) | Panel Request | I | C | **Input** | Signal indicating that the control panel wants to communicate with the CPU. **1988 termination sheet disagrees:** names the pin SEMRQ, source C, used M, terminated 180/390 ohm. Not settled |
| 18 | BINPUT | Bus Input | CI | C | **Input**/Output | Bus Input signalled by a unit which will transmit data. I/O interfaces must wait for BINACK before enabling data and BDRY. Wired-OR |
| 19 | BDRY | Bus Data Ready | MI | C | **Input** | Signals that data are ready or have been accepted, given by answering device. Wired-OR |
| 20 | BAPR | Bus Address Present | CI | CMI | Bidirectional | Address strobe. Signals that a valid address is present on the multiplexed data and address bus. Wired-OR |
| 21 | INCONTR | Input Control | E | E | Reserved | Response to BCRQ indicating that control over the bus is available. A unit which does not want to control the bus must issue OUTCONTR in response to INCONTR. Generated as OUTCONTR by nearest unit in a less significant board position |
| 22 | INIDENT | Input Ident | CI | CI | Bidirectional | Response to BINT10-13, together with address bits 0-5 which specify BINT number. An interface which issued BINT on the specified level shall respond by enabling its IDENT CODE onto the BD bus. Otherwise, INIDENT is passed on to OUTIDENT (next lower priority card position). Originates as OUTIDENT from controlling unit |
| 23 | INGRANT | Input Grant | CI | I | Bidirectional | Response to BREQ, indicating that the bus is available for a DMA cycle. An interface which issued BREQ may use the bus for a single memory read or write cycle. Otherwise, INGRANT is passed onto OUTGRANT (next lower priority card position). Originates as OUTGRANT from controlling unit |
| 24 | GND | Ground | P | CMI | Power | Logical ground return |
| 25 | +15V | 15 Volt | P | CMI | Power | Supply voltage for analogue interface circuits. For customer use |
| 26 | An. Return | Analog Return | P | I | Power | Separate ground line for analogue circuits. Connected to logic ground return (GND) in power supply end |
| 27 | -15V | Minus 15 Volt | P | CMI | Power | Supply voltage for analogue interface circuits. For customer use |
| 28 | +12V | 12 Volt | P | CMI | Power | Supply voltage for memory. Requires battery backup |
| 29 | POW. SENSE | Power Sense | P | CI | Power | Power monitoring sense line |
| 30 | 5V St. by | 5V Standby | P | CMI | Power | Logic supply voltage for memory retention during power fail |
| 31 | +5V | 5 Volt | P | CMI | Power | Main logic supply voltage |
| 32 | GND | Ground | P | -- | Power | Logical ground return |

#### Row B (Pins 1-32)

| Pin | Signal | Full Name | Source | Used By | CPU Direction | Description |
|-----|--------|-----------|--------|---------|---------------|-------------|
| 1 | GND | Ground | P | CMI | Power | Logical ground return |
| 2 | +5V | 5 Volt | P | CMI | Power | Main logic supply voltage |
| 3 | BD 16 | Bus Data 16 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 4 | BD 17 | Bus Data 17 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 5 | BD 18 | Bus Data 18 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 6 | BD 19 | Bus Data 19 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 7 | BD 20 | Bus Data 20 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 8 | BD 21 | Bus Data 21 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 9 | BD 22 | Bus Data 22 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 10 | BD 23 | Bus Data 23 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 11 | GND | Ground | P | CMI | Power | Logical ground return |
| 12 | LOAD | Load | I | C | **Input** | Activates the load microprogram if the CPU is in STOP mode. Wired-OR (CPU crate only) |
| 13 | RESTART | Restart | I | I | **Input** | Starts program execution in location 20 (octal) if the CPU is in STOP mode. Wired-OR (CPU crate only) |
| 14 | RUN | Running | I | C | **Input** | Indicates that the CPU is active executing a program, i.e., not in STOP mode. Generated by CPU (CPU crate only) |
| 15 | CONTINUE | Continue | I | C | **Input** | May be used to start a CPU that is in STOP mode. Wired-OR (CPU crate only) |
| 16 | STOP | Stop | I | C | **Input** | Forces the CPU to enter STOP mode after completion of the current instruction. Wired-OR (CPU crate only) |
| 17 | BLANK | Output Blanking | I | I | -- | Output Blanking signal for process interface. Wired-OR signal generated by monitoring device |
| 18 | BPERR (1988: BPARERR) | Bus Parity Error | M | CX | **Input** | Fatal or correctable error from memory, according to the ECC register. The 1988 termination sheet names it BPARERR, used C, terminated 180/390 ohm |
| 19 | BINACK | Bus Input Acknowledge | C | C | **Output** | Signals that an interface requesting an input operation may enable data. Generated by controlling unit |
| 20 | BMCL | Bus Master Clear | CI | CMI | Bidirectional | Logic initialization at power up and when Master Clear button is pushed. Wired-OR |
| 21 | BERROR | Bus Error | E | E | Reserved | Signals that an error was detected during a bus cycle, e.g., fatal memory error. Wired-OR |
| 22 | BCRQ | Bus Control Request | E | E | Reserved | Request from source wanting full control over bus (for future extensions). Wired-OR |
| 23 | BMINH | Bus Memory Inhibit | P | CMI | Power | Used to inhibit memory accesses during power down and power up sequence in systems which have battery backup for memory only. Generated by controlling unit |
| 24 | GND | Ground | P | CMI | Power | Logical ground return |
| 25 | +15V | 15 Volt | P | CMI | Power | Supply voltage for analogue interface circuits. For customer use |
| 26 | An. Return | Analog Return | P | I | Power | Separate ground line for analogue circuits. Connected to logic ground return (GND) in power supply end |
| 27 | -15V | Minus 15 Volt | P | CMI | Power | Supply voltage for analogue interface circuits. For customer use |
| 28 | +12V | 12 Volt | P | CI | Power | Supply voltage for memory. Requires battery backup |
| 29 | POW. SENSE | Power Sense | P | CMI | Power | Power monitoring sense line |
| 30 | 5V St. by | 5V Standby | P | CMI | Power | Logic supply voltage for memory retention during power fail |
| 31 | +5V | 5 Volt | P | CMI | Power | Main logic supply voltage |
| 32 | GND | Ground | P | CMI | Power | Logical ground return |

#### Row C (Pins 1-32)

| Pin | Signal | Full Name | Source | Used By | CPU Direction | Description |
|-----|--------|-----------|--------|---------|---------------|-------------|
| 1 | GND | Ground | P | CMI | Power | Logical ground return |
| 2 | +5V | 5 Volt | P | CMI | Power | Main logic supply voltage |
| 3 | BD 0 | Bus Data 0 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 4 | BD 2 | Bus Data 2 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 5 | BD 4 | Bus Data 4 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 6 | BD 6 | Bus Data 6 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 7 | BD 8 | Bus Data 8 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 8 | BD 10 | Bus Data 10 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 9 | BD 12 | Bus Data 12 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 10 | BD 14 | Bus Data 14 | CMI | CMI | Bidirectional | Multiplexed data and address bus |
| 11 | GND | Ground | P | CMI | Power | Logical ground return |
| 12 | BREQ | Bus Request | I | C | **Input** | Request for a DMA cycle. Wired-OR |
| 13 | PA 0 | Position Address 0 | I | I | -- | Card position code. Defines device numbers of analogue and digital process interfaces |
| 14 | PA 2 | Position Address 2 | I | I | -- | Card position code. Defines device numbers of analogue and digital process interfaces |
| 15 | BINT 11 | Bus Interrupt 11 | I | C | **Input** | Interrupt level 11. Wired-OR |
| 16 | BINT 13 | Bus Interrupt 13 | I | C | **Input** | Interrupt level 13. Wired-OR |
| 17 | BINT 15 | Bus Interrupt 15 | I | C | **Input** | Interrupt level 15 (highest priority). Wired-OR |
| 18 | BDAP | Bus Data Present | CI | CI | Bidirectional | Signals that data is present during DMA or memory cycles |
| 19 | BIOXE | Bus I/O Execute | C | I | **Output** | Strobe to enable data transfer to or from an I/O interface. Generated by controlling unit |
| 20 | BMEM | Bus Memory | CMI | CMI | Bidirectional | Signals that a bus cycle accesses memory. Generated by controlling unit |
| 21 | OUTCONTR | Output Control | E | E | Reserved | See INCONTR. Daisy-chain output for bus control (future extensions) |
| 22 | OUTIDENT | Output Ident | CI | CI | Bidirectional | See INIDENT. Daisy-chain output for interrupt identification |
| 23 | OUTGRANT | Output Grant | CI | I | Bidirectional | See INGRANT. Daisy-chain output for DMA bus grant |
| 24 | GND | Ground | P | CMI | Power | Logical ground return |
| 25 | +15V | 15 Volt | P | CMI | Power | Supply voltage for analogue interface circuits. For customer use |
| 26 | An. Return | Analog Return | P | P | Power | Separate ground line for analogue circuits. Connected to logic ground return (GND) in power supply end |
| 27 | -15V | Minus 15 Volt | P | CI | Power | Supply voltage for analogue interface circuits. For customer use |
| 28 | +12V | 12 Volt | P | P | Power | Supply voltage for memory. Requires battery backup |
| 29 | POW. SENSE | Power Sense | P | P | Power | Power monitoring sense line |
| 30 | 5V St. by | 5V Standby | P | P | Power | Logic supply voltage for memory retention during power fail |
| 31 | +5V | 5 Volt | P | CMI | Power | Main logic supply voltage |
| 32 | GND | Ground | P | CMI | Power | Logical ground return |

---

### Signal Groups

#### Data/Address Bus (BD 0-23) - 24-bit Multiplexed

The BD (Bus Data) lines carry both **address and data** in a time-multiplexed fashion:

1. **Address phase**: CPU asserts address on BD lines and strobes BAPR (Bus Address Present)
2. **Data phase**: Data is transferred on BD lines, direction depends on read/write

| Lines | Row | Pins | Word Bits | Purpose |
|-------|-----|------|-----------|---------|
| BD 0-15 | A + C | 3-10 | Bits 0-15 | 16-bit data word / lower address |
| BD 16-23 | B | 3-10 | Bits 16-23 | Upper 8 address bits (bank select) |

**Electrical notes:**
- All BD lines are terminated on the **backplane**, at both ends, 220 ohm to +5V and 330 ohm to GND (ND 1988 termination sheet). Idle level **3.0 V**. A driver must sink about **40 mA** to hold a BD line at 0.4-0.5 V
- The 3202D CPU card also carries **4.7K pull-up resistors** (4610X_101_472 network) on all BD lines
- Source: CMI (CPU, Memory, or I/O can drive)
- Accent low (active low)
- Directly driven, active pull-up by pull-up resistors
- Accent low means data must be inverted: a logic "1" data bit is represented as LOW on the bus

#### Interrupt Lines (BINT 10-13, 15)

| Signal | Pin | Row | Priority | Standard Usage (Norsk Data equipment) |
|--------|-----|-----|----------|---------------------------------------|
| BINT 10 | 15 | A | Lowest | Output channel of all PIO interfaces |
| BINT 11 | 15 | C | -- | All DMA controllers |
| BINT 12 | 16 | A | -- | Input channel of all PIO interfaces |
| BINT 13 | 16 | C | -- | Real-time clock(s) and PIO devices needing special attention |
| *(BINT 14)* | -- | -- | -- | *Power failure (internal to CPU, not on external bus)* |
| BINT 15 | 17 | C | Highest | Not used by ND hardware/software. Available for special purposes needing immediate access |

- **Direction**: Input to CPU (Source: I, Used: C)
- **Type**: Wired-OR (active low, open-collector from I/O devices)
- **CPU input path**: Via 74F244 with pull-up resistors on CPU card
- **Termination**: backplane, 180 ohm to +5V / 390 ohm to GND at both ends (ND 1988 sheet) - this is what holds the lines at their 3.4 V idle level when no interrupt is asserted
- These interrupt lines go directly to the **interrupt detect controller (PID register)** in the CPU

**Interrupt level priority** (low to high): 10 < 11 < 12 < 13 < 14 < 15

**Note on BINT 14**: Power failure interrupt. Internal to CPU only -- not available on the external bus. BINT 15 has **higher priority than power failure**, making it suitable for critical real-time applications that must respond even during power-down sequences.

**Note on BINT 15**: Reserved by Norsk Data -- not used by any ND-produced hardware or software. Available for customer/third-party use where immediate access at the highest possible priority is required.

#### Position Address (PA 0-3)

| Signal | Pin | Row |
|--------|-----|-----|
| PA 0 | 13 | C |
| PA 1 | 13 | A |
| PA 2 | 14 | C |
| PA 3 | 14 | A |

- **Source**: Backplane wiring (hard-wired per slot position)
- **Used by**: I/O interfaces to determine their device number
- **Direction**: Input to I/O cards (not connected to CPU)
- These are **not active signals** - they are wired HIGH or LOW per card slot on the backplane

#### CPU Control Signals (CPU Crate Only)

These signals are only valid within the CPU crate:

| Signal | Pin | Row | Direction | Description |
|--------|-----|-----|-----------|-------------|
| LOAD | 12 | B | Input to CPU | Activate load microprogram (STOP mode) |
| RESTART | 13 | B | Input to CPU | Start at address 20 octal (STOP mode) |
| RUN | 14 | B | Input to CPU | CPU is running indicator |
| CONTINUE | 15 | B | Input to CPU | Resume stopped CPU |
| STOP | 16 | B | Input to CPU | Force CPU to STOP mode |

All are wired-OR. These come from the control panel or diagnostic devices.

#### Bus Control Signals - Detailed Reference

| Signal | Pin | Row | Source | CPU Dir | Type | Description |
|--------|-----|-----|--------|---------|------|-------------|
| BAPR | 20 | A | CI | Bidir | Wired-OR | Address strobe - address valid on BD lines |
| BMEM | 20 | C | CMI | Bidir | Active | Memory cycle indicator |
| BIOXE | 19 | C | C | Output | Active | I/O execute strobe |
| BINPUT | 18 | A | CI | Input | Wired-OR | Device requests input transfer |
| BINACK | 19 | B | C | Output | Active | CPU acknowledges input request |
| BDAP | 18 | C | CI | Bidir | Active | Data present on bus |
| BDRY | 19 | A | MI | Input | Wired-OR | Data ready/accepted by responding device |
| BMCL | 20 | B | CI | Bidir | Wired-OR | Master clear (power-up/reset) |
| BREF | 12 | A | C | Output | Active | Memory refresh request |
| BREQ | 12 | C | I | Input | Wired-OR | DMA bus request |
| BPERR (1988: BPARERR) | 18 | B | M | Input | Active | Parity/ECC error from memory |

##### BAPR - Bus Address Present (Address Strobe)

**Full name**: Bus Address Present
**Active on**: BD 23:00 (all 24 address/data lines)

Indicates that a valid address is present on the BD 0-23 bus lines. This is the address strobe that initiates every bus cycle. The address is held valid for approximately 50 ns after the leading edge of BAPR. All devices must latch the address on the leading edge of BAPR.

Used during: IOX/IOXT (device register address), IDENT PLxx (interrupt level), DMA (physical memory address).

##### BDAP - Bus Data Present

**Full name**: Bus Data Present

Signals that valid data is present on the BD lines during the data phase of a bus cycle. Used primarily in DMA write (memory input) cycles where the DMA controller indicates it has placed write data on the bus.

##### BDRY - Bus Data Ready

**Full name**: Bus Data Ready

Asynchronous handshake response from the accessed device signalling that data has been **accepted** (write cycle) or is **valid and ready for reading** (read cycle). This is the "transfer completed" signal that terminates the data phase and releases the bus cycle. Wired-OR line.

##### BERROR - Bus Error

**Full name**: Bus Error

Signals that a bus cycle failed. Active low, wired-OR, terminated like the other control lines (rests at 3.4 V). Driven by the CPU on bus timeout as a ~50 ns pulse together with BDRY~ (see "Bus Cycle Termination and Timeout"); the manual also names a fatal memory error as a cause. Read by DMA controllers (the 3207 latches it into a status bit). Not reserved: ND's own cards use it.

##### BINACK - Bus Input Acknowledge

**Full name**: Bus Input Acknowledge

Generated by the CPU (controlling unit) in response to BINPUT. Signals that an I/O interface requesting an input operation may now enable its data onto the BD lines. The interface must wait for BINACK before driving the bus.

##### BIOXE - Bus I/O Execute

**Full name**: Bus I/O Execute

CPU-generated strobe that enables data transfer to or from an I/O interface during IOX/IOXT instruction execution. All I/O interfaces check the device register address (from the address phase) against their own address when BIOXE is asserted. Only the matching interface responds.

##### BINPUT - Bus Input

**Full name**: Bus Input

Asserted by an I/O interface that wants to transmit data to the CPU. The interface must wait for **BINACK** before enabling data and asserting BDRY. Wired-OR line - multiple devices can request simultaneously; the CPU handles arbitration.

##### INGRANT - Bus Input Grant

**Full name**: Bus Input Grant (DMA Grant)

Daisy-chain signal responding to BREQ, indicating that the bus is available for a DMA cycle. An interface that issued BREQ prior to the last leading edge of BAPR may use the bus for a single memory read or write cycle. If the interface did not issue BREQ, it must pass INGRANT through to OUTGRANT, connecting to INGRANT of the next lower-priority card position. INGRANT originates as OUTGRANT from the CPU (controlling unit).

##### INIDENT - Bus Input Ident

**Full name**: Bus Input Ident (Interrupt Identification)

Daisy-chain signal responding to BINT 10-13. Combined with address bits 0-5 which specify the BINT number. An interface that issued BINT on the specified level prior to the last leading edge of BAPR responds by enabling its **IDENT CODE** onto the BD bus. If the interface did not issue the interrupt, it passes INIDENT through to OUTIDENT, connecting to INIDENT of the next lower-priority card position. INIDENT originates as OUTIDENT from the CPU.

#### DMA Grant Daisy-Chain

| Signal | Pin | Row | Description |
|--------|-----|-----|-------------|
| INGRANT | 23 | A | Grant input - arrives from CPU or previous card |
| OUTGRANT | 23 | C | Grant output - connects to INGRANT of next slot |

The daisy-chain originates at the CPU's OUTGRANT (driven by 74F00 push-pull) and propagates through each card slot in order. The card nearest to the CPU has the highest priority.

**Default behavior**: INGRANT passes through to OUTGRANT. Every controller card **must** connect INGRANT to OUTGRANT by default to maintain the chain for lower-priority cards.

**Capture behavior**: If the controller card has previously asserted BREQ (Bus Request for DMA), it **captures** the grant:
- It does **not** pass INGRANT through to OUTGRANT
- It becomes bus master for a single memory cycle
- After the cycle completes, it releases BREQ and the chain resumes

> **UNVERIFIED**: The exact mechanism of how INGRANT is captured vs passed through needs validation against hardware schematics. The belief is that the default state is pass-through, and only an active BREQ from the card causes capture. This needs to be confirmed on actual controller card designs.

#### Interrupt Identification Daisy-Chain

| Signal | Pin | Row | Description |
|--------|-----|-----|-------------|
| INIDENT | 22 | A | Ident input - arrives from CPU or previous card |
| OUTIDENT | 22 | C | Ident output - connects to INIDENT of next slot |

The daisy-chain originates at the CPU's OUTIDENT (driven by 74F241 tri-state) and propagates through each card slot in order. The card nearest to the CPU has the highest priority.

**Default behavior**: INIDENT passes through to OUTIDENT **with the smallest possible delay**. Every controller card **must** connect INIDENT to OUTIDENT by default to maintain the chain for lower-priority cards. The pass-through delay directly impacts the IDENT response time -- each card in the chain adds its propagation delay before INIDENT reaches the next card.

**Capture behavior**: During an IDENT PLxx cycle, the CPU places the interrupt level number (10, 11, 12, or 13) on the BD bus during the address phase. When INIDENT arrives at the controller card:
- The card checks if it has an active interrupt ("flag") on the level currently specified on the BD bus
- If **flag is NOT set**: card passes INIDENT through to OUTIDENT as fast as possible
- If **flag IS set**: card **captures** INIDENT (does not pass to OUTIDENT), places its IDENT CODE on the BD lines, and asserts BDRY

Although several I/O interfaces may simultaneously have interrupts waiting for service on the same level, only one is handled per IDENT PLxx instruction. The daisy-chain ensures the **nearest card to the CPU** with the matching interrupt flag is always selected first.

> **Note on signal naming**: The ND documentation uses **BINIDENT** for the signal entering a module and **BOUTIDENT** for the signal leaving a module. These correspond to the bus connector signals **INIDENT** (pin A22) and **OUTIDENT** (pin C22).

> **Confirmed from ND documentation**: The response is to BINT10-13, together with address bits 0-5 which specify the BINT number. An interface which issued BINT on the specified level prior to the last leading edge of BAPR shall respond by enabling its IDENT CODE onto the BD bus. Otherwise, INIDENT is passed on to OUTIDENT which is connected to INIDENT of the next lower priority card position (further removed from controlling unit). INIDENT originates in the OUTIDENT from controlling unit.

#### Bus Control Daisy-Chain (Future Extensions)

| Signal | Pin | Row | Description |
|--------|-----|-----|-------------|
| INCONTR | 21 | A | Control input - arrives from CPU or previous card |
| OUTCONTR | 21 | C | Control output - connects to INCONTR of next slot |

Both signals are marked **E** (future extensions) in the bus specification. This is a third daisy-chain following the same pattern as INGRANT/OUTGRANT and INIDENT/OUTIDENT, but for **full bus control** requests via BCRQ (Bus Control Request).

**Default behavior**: INCONTR passes through to OUTCONTR. A unit which does not want to control the bus must issue OUTCONTR in response to INCONTR. INCONTR is generated as OUTCONTR by the nearest unit in a less significant board position.

**Capture behavior**: Response to BCRQ indicating that control over the bus is available. A unit wanting full bus control captures INCONTR and does not pass it to OUTCONTR.

> **Note**: INCONTR/OUTCONTR and BCRQ are reserved for future extensions (Source: E, Used: E) and may not be connected on the ND-120 3202D CPU card. **BERROR is not reserved**: the ND-120 drives it on bus timeout and the 3207 reads it (see "Bus Cycle Termination and Timeout"). For controller card design, these pins should be left unconnected or passed through (INCONTR to OUTCONTR) to maintain compatibility with future systems.

---

### Power Pins Summary

| Signal | Pins | Rows | Description |
|--------|------|------|-------------|
| GND | 1, 11, 24, 32 | A, B, C | Logical ground return (12 pins total) |
| +5V | 2, 31 | A, B, C | Main logic supply (6 pins total) |
| +12V | 28 | A, B, C | Memory supply, battery backup |
| +15V | 25 | A, B, C | Analogue interface supply |
| -15V | 27 | A, B, C | Analogue interface supply |
| 5V St. by | 30 | A, B, C | Standby power for memory retention |
| An. Return | 26 | A, B, C | Separate analogue ground |
| POW. SENSE | 29 | A, B, C | Power monitoring |
| BMINH | 23 | B | Memory inhibit during power transitions |

---

### Design Guidelines for Controller Cards

#### Signal Direction Summary (from I/O Controller Perspective)

**Signals your controller can DRIVE (active low, accent low):**

| Signal | Type | Notes |
|--------|------|-------|
| BD 0-23 | Tri-state | Only drive during your data phase. Use 74LS244 or 74LS240 buffers |
| BINT 10-13, 15 | Open-collector | Assert your interrupt level. Must be wired-OR compatible |
| BINPUT | Wired-OR | Assert when requesting input transfer |
| BDRY | Wired-OR | Assert when data ready (memory/DMA responses) |
| BREQ | Wired-OR | Assert when requesting DMA cycle |
| BDAP | Wired-OR | As DMA master only. Write: assert when your data is on the bus. Read: assert when your address is off the bus, so memory may drive it |
| BAPR | Wired-OR | Assert when driving address (DMA only) |

**Signals your controller must only READ (never drive):**

| Signal | Notes |
|--------|-------|
| BIOXE | I/O execute strobe from CPU |
| BINACK | Input acknowledge from CPU |
| BMEM | Memory cycle, from the BCU. Its falling edge freezes the DMA request status (see "DMA cycle: who drives what") |
| BREF | Refresh request from CPU |
| INGRANT | DMA grant daisy-chain input |
| INIDENT | Interrupt ident daisy-chain input |
| PA 0-3 | Slot position (backplane wired) |

**Daisy-chain signals (pass through or capture):**

| Input | Output | Rule |
|-------|--------|------|
| INGRANT | OUTGRANT | Capture if you requested DMA; otherwise pass through |
| INIDENT | OUTIDENT | Capture if you asserted the identified interrupt; otherwise pass through |

#### Device Register Address Decoding (IOX/IOXT)

When the CPU executes an IOX/IOXT instruction, the device register address on the BD lines contains two fields:

| Field | Purpose |
|-------|---------|
| Device number | Identifies which I/O device is being addressed |
| Register number | Selects which register within the device (3 bits = up to 8 registers) |

**Hardware implementation on a controller card:**

1. **Device number PROMs**: The controller's device number is stored in a PROM (Programmable Read Only Memory). The PROM location is selected by a **thumbwheel switch**, making it easy to change the device number without hardware modifications. On multi-peripheral controllers, each peripheral type has its own PROM, thumbwheel, and comparator.

2. **Address comparison**: When BIOXE goes active, the controller compares the device number field from the BD lines against its PROM. Only **one** interface should find "device equal".

3. **Register decoding**: The device that finds "equal" decodes the register number field using a **3-to-8 line decoder**. The active decoder output selects the specific register.

4. **Output register access**: The active decoder output directly **clocks** the BD line content into the selected device output register.

5. **Input register access**: The active decoder output **AND** BINACK together enable the selected device input register onto the BD lines. BINACK confirms the CPU has released the BD lines and the controller may now drive them.

> **Controller design note**: The address comparison and register decode logic is the minimum your controller must implement to participate in IOX/IOXT transfers. The thumbwheel/PROM approach is the standard ND pattern, but a modern controller could use DIP switches, jumpers, or even software-configured address registers.

#### Protecting the CPU

1. **Never drive output-only signals** (BIOXE, BINACK, BREF) - this will cause bus contention and may damage the CPU
2. **Use tri-state buffers** (74LS244, 74LS240) for BD lines - only enable during your data phase
3. **Use open-collector/open-drain drivers** for wired-OR signals (interrupts, BREQ, BINPUT, BDRY)
4. **Respect bus timing** - release the bus within 8 microseconds
5. **Implement proper daisy-chain** - INGRANT/OUTGRANT and INIDENT/OUTIDENT must pass through when not captured
6. **Observe BMCL** - your controller must reset on Bus Master Clear
7. **Do not drive BD lines during address phase** unless you are the bus master (DMA)

#### Open-Collector / Wired-OR Implementation

For wired-OR signals, your controller must use open-collector (or open-drain) outputs. The backplane provides the pull-ups (180/390 ohm at both ends, ND 1988 sheet), so each output must sink about **50 mA** at a valid LOW (49.1 mA at 0.4 V, 47.4 mA at 0.5 V; see "Backplane Termination"). Check the chosen part's output-low rating against that. Recommended drivers (not yet checked against 50 mA):

- **74LS05** - Hex inverter, open-collector
- **74LS38** - Quad 2-input NAND, open-collector
- **74LS01** - Quad 2-input NAND, open-collector

Never use totem-pole outputs on wired-OR bus signals.

#### 5V to 3.3V Level Shifting - Timing Considerations

When interfacing modern 3.3V microcontrollers (e.g., RP2040) with the 5V ND-100 bus, a level shifter is required. The **TXS0108E** bidirectional level shifter is a common choice, but its propagation delay must be accounted for in the bus timing budget.

##### Critical Timing Parameters

| Parameter | Value | Source |
|-----------|-------|--------|
| BAPR address hold time | ~50 ns | CPU bus handshake logic |
| Maximum bus cycle duration | 8 us (8000 ns) | Bus specification |
| TXS0108E propagation delay | ~2.5-5 ns per channel | TXS0108E datasheet |

##### Timing Budget for Address Latching

The CPU holds the address on BD 0-23 for approximately **50 ns** after the leading edge of BAPR. This is the window in which the controller must latch the address.

With a TXS0108E level shifter in the signal path:

```
  BAPR leading edge (5V side)
    |
    +-- TXS0108E delay on BAPR:  ~2.5-5 ns
    |
    +-- BAPR arrives at RP2040:  ~5 ns after bus edge
    |
    +-- BD lines through TXS0108E: ~2.5-5 ns delay (parallel with BAPR)
    |
    +-- RP2040 GPIO input latency: ~few ns
    |
    +-- Software/PIO latch time:   variable
    |
    = Total delay budget:          ~10-15 ns consumed by level shifting
    = Remaining window:            ~35-40 ns for RP2040 to latch address
```

##### Recommendations

1. **Use PIO state machines** on the RP2040 for bus signal capture, not software polling. PIO operates at system clock speed (up to 133 MHz = 7.5 ns per cycle) and can react within 1-2 clock cycles
2. **Latch address externally** using a 74LVC373 (3.3V version of 74LS373) triggered by BAPR, before the level shifter. This captures the address at bus speed and lets the RP2040 read it at leisure
3. **The 8 us bus cycle limit is generous** - the 50 ns address hold is the tight constraint. Once the address is latched, you have nearly 8 us to complete the data phase handshake
4. **Account for round-trip delay** if driving signals back to the bus: the TXS0108E delay applies in both directions, so a response signal has ~5-10 ns added to its path
5. **Consider using 74LVC245** (3.3V octal transceiver) instead of TXS0108E for the BD data lines. The 74LVC245 has 5V-tolerant inputs and faster propagation (~3.5 ns), and its direction control is explicit rather than auto-sensing

##### Voltage Concerns

The ND-100 bus operates at 5V TTL levels. Because the backplane terminates the lines with a divider (220/330 or 180/390 ohm), idle lines do **not** rise to the supply: they rest at about 3.0 V (BD) and 3.4 V (control), or 3.15 V / 3.59 V with a 5.25 V supply (ND 1988 termination sheet). (Corrected 2026-11-30: this paragraph used to say the pull-ups pull idle lines to the full supply voltage.) A push-pull driver on another card can still drive a line up to about 5 V while it is enabled, so 3.3 V parts must still be protected. The TXS0108E is rated for VCCA up to 3.6V and VCCB up to 5.5V, so it can handle slight overvoltage on the bus side. The RP2040 GPIO inputs are **not** 5V tolerant - they must never see more than 3.3V + 0.3V = 3.6V.

---

### Validation Checklist

#### Active Low Confirmation

The spreadsheet note states: **"All signals are inverted (active low)"** and the Signal Names sheet confirms: **"Signals are active LOW"** with voltage levels:

- Logic "0" (active/asserted) = 0.0V - 0.5V
- Logic "1" (inactive/negated) = 2.4V - 5.0V

This is consistent with standard TTL negative logic as used throughout the ND-100 bus system. **VALIDATED**: All bus signals use active-low convention.

#### Signal Count Summary

| Category | Count | Signals |
|----------|-------|---------|
| Data/Address | 24 | BD 0-23 |
| Interrupts | 5 | BINT 10-13, 15 |
| Bus Control | 11 | BAPR, BMEM, BIOXE, BINPUT, BINACK, BDAP, BDRY, BMCL, BREF, BREQ, BPERR (1988: BPARERR) |
| CPU Control | 5 | LOAD, RESTART, RUN, CONTINUE, STOP |
| Daisy-chain | 6 | INGRANT/OUTGRANT, INIDENT/OUTIDENT, INCONTR/OUTCONTR |
| Position | 4 | PA 0-3 |
| Panel | 2 | PANREQ (1988: SEMRQ, see A17 footnote), BLANK |
| Power | 8 types | GND, +5V, +12V, +/-15V, 5V Standby, An.Return, POW.SENSE |
| Memory Ctrl | 1 | BMINH |
| Future | 2 | BERROR, BCRQ |
| **Total logic** | **60** | (excluding power and ground) |

---

### Bus Cycles

#### Bus Requestors and the Bus Control Unit (BCU)

The NORD-100 bus is a **shared common resource** between three types of bus requestors:

| Requestor | Request Signal | Grant Signal | Purpose |
|-----------|---------------|--------------|---------|
| **CPU** | BUSRQ (internal) | (internal) | Instruction fetch, operand read/store, indirect address read, I/O access, system control register access |
| **DMA controllers** | BREQ (external bus) | INGRANT (daisy-chain) | Direct memory access by I/O controllers |
| **Memory refresh** | RFRQ (internal) | (internal) | Periodic refresh of dynamic memory |

Only **one requestor** can use the bus at a time. The **Bus Control Unit (BCU)**, physically implemented on the CPU module, arbitrates access and decides which requestor gets the next bus cycle.

Each requestor has its own **unique request line** input to the BCU's priority allocation arbiter. The three requestors operate **completely asynchronously** -- requests may arrive at the BCU simultaneously. The BCU's priority arbiter resolves conflicts: based on a priority algorithm and the currently active requests, one requestor is selected for the next bus cycle while other active requests must wait.

```mermaid
block-beta
    columns 5

    block:cpumod["NORD-100 CPU MODULE"]:4
        columns 4
        space:4
        busrq["CPU\nBUSRQ"]:1
        arbiter["NORD-100 BUS\nPRIORITY ALLOCATION\nARBITER"]:2
        space:1
        space:4
        space:1
        refresh["REFRESH\nOSCILLATOR"]:2
        space:1
    end

    block:busside["NORD-100 BUS"]:1
        columns 1
        vcc["Vcc + Pull-up"]
        breq["BREQ\nDMA REQUEST\n(Wired-OR)"]
    end

    busrq --> arbiter
    refresh -- "RFRQ" --> arbiter
    breq --> arbiter

    style cpumod fill:#E3F2FD,stroke:#0D47A1,color:#0D47A1
    style busside fill:#FFF3E0,stroke:#E65100,color:#E65100
    style arbiter fill:#E0F7FA,stroke:#00838F,color:#00838F
    style busrq fill:#E3F2FD,stroke:#0D47A1,color:#0D47A1
    style refresh fill:#E8F5E9,stroke:#2E7D32,color:#2E7D32
    style breq fill:#FFF3E0,stroke:#E65100,color:#E65100
    style vcc fill:#FFF3E0,stroke:#E65100,color:#E65100
```

*Figure: BCU allocation logic. BUSRQ and RFRQ are internal to the CPU module. BREQ comes from the external bus with a pull-up resistor to Vcc (float high when no DMA controller is requesting). On the real bus that pull-up is the backplane termination, 180 ohm to +5V / 390 ohm to GND at both ends, idle 3.4 V (ND 1988 sheet).*

##### BCU Priority Allocation Rules

The BCU controls bus access based on these rules:

1. **Non-preemptive**: An already allocated bus cycle is **not interruptible**
2. **Timeout**: A bus cycle is **aborted** if it exceeds the **8 microsecond** time limit
3. **Single request**: If the bus is idle and only one request appears: **first come, first served**
4. **RFRQ vs BREQ**: Both are handled as DMA requests, but **RFRQ has highest priority** (refresh must not be delayed to prevent data loss)
5. **DMA vs CPU conflict**: If both DMA requests (RFRQ or BREQ) and CPU request (BUSRQ) are present simultaneously, priority is given to **the one that did NOT have the previous cycle** (toggled priority)

The toggled priority rule (rule 5) prevents either the CPU or DMA from starving the other. If the CPU had the last cycle, a competing DMA request wins the next cycle, and vice versa. This ensures fair access even under heavy contention.

##### Bus Request Signal Timing (BUSRQ Example)

The following shows how the CPU bus request signal maps to the bus cycle phases:

```
  BUSRQ
  (CPU)     ___       //////[============]___
               |      |     |            |
              (1)    (2)   (3)          (4)

  (1) BUSRQ inactive - CPU is not requesting the bus
  (2) BUSRQ goes active - CPU requests the bus
      ////// = Waiting for grant (bus is busy with another cycle)
  (3) Bus granted to CPU
      [====] = CPU performing its bus cycle (address + data transfer)
  (4) BUSRQ goes inactive - CPU has finished, releases the bus
```

The same pattern applies to BREQ from DMA controllers on the external bus: assert to request, wait for grant (INGRANT), perform one transfer, release.

##### Example 1: CPU Requests the Bus First After Previous Allocation is Released

The CPU requests the bus first after the previous allocation is released. Since the bus is idle and the CPU request arrives first: first come, first served.

```
  Time -->                                              ~15 us
                                                   |<------------>|
  RFREQ   ______|=|__________________________________________|=|____
                320ns                                        320ns
                (refresh cycle)                    (next refresh)

  BREQ    ________|//////[===]//////[===]//////[===]//////|_________
                  |<-------- ~6 us (e.g., 10 MB disk) ------->|
                         550ns      550ns      550ns
                      (one DMA transfer per grant)

  BUSRQ   ___[===]__________[===]__________[===]___________________
              |  |          |  |          |  |
           200-320ns     200-320ns     200-320ns
           (one CPU     (one CPU      (one CPU
            bus cycle)   bus cycle)    bus cycle)
              ^
              |
        previous allocation
             released

  Legend:
    [===]  = Bus granted, performing transfer
    //////  = Requesting, waiting for grant
    __|=|__ = Short pulse (refresh)
```

**Typical cycle durations:**

| Requestor | Cycle Duration | Notes |
|-----------|---------------|-------|
| CPU (BUSRQ) | 200-320 ns | Short discrete cycles. Gap between cycles depends on CPU internal activity (instruction execution) |
| DMA (BREQ) | 550 ns per transfer | Continuous request over ~6 us for high-speed devices (e.g., 10 MB disk). Each INGRANT yields one word transfer |
| Refresh (RFRQ) | 320 ns | Periodic every ~15 us. Short address-only cycle |

**How the toggled priority works in practice:**

When both BUSRQ and BREQ are active, the BCU alternates between them. This interleaving means the CPU is never blocked for more than one DMA cycle (~550 ns), and the DMA controller is never blocked for more than one CPU cycle (~320 ns). Refresh (RFRQ) preempts both when its 15 us interval arrives.

##### Example 2: All Requests Appear Simultaneously, CPU Had the Previous Cycle

All three requests (CPU, DMA, refresh) appear at the same time, but the CPU had the previous bus cycle. The toggled priority rule means the CPU does **not** get priority again -- DMA/refresh go first.

Since RFRQ has highest priority among DMA-class requests, refresh goes first (320 ns), then DMA gets its transfer (~650 ns), and the CPU must wait.

```
  Time -->
        |
    all requests
    appear here
        |
        v
  RFREQ   [=]__________________________________________________
          320ns
          (refresh wins -
           highest priority)

  BREQ    /[========]___________________________________________
           650ns
           (DMA next - CPU had
            previous cycle, so
            DMA wins toggled priority)
           |<-- ~1.4 us (37.5-288 MB disk) -->|

  BUSRQ   ////////[===]________________________________________
                  200-320ns
                  (CPU last - had
                   previous cycle,
                   must wait for
                   refresh + DMA)

  Legend:
    [===]   = Bus granted, performing transfer
    //////  = Requesting, waiting for grant
```

**Priority resolution order:**

1. **RFRQ wins** -- refresh has highest priority among DMA-class requests (rule 4)
2. **BREQ next** -- CPU had the previous cycle, so toggled priority gives DMA the next cycle (rule 5)
3. **BUSRQ last** -- CPU waits for both refresh and DMA to complete before getting the bus

> **Note on disk speed and DMA timing**: The 650 ns DMA transfer duration and ~1.4 us total DMA window shown here is typical of faster disk controllers (37.5-288 MB disks). Slower devices like the 10 MB disk in Example 1 have ~550 ns transfers over ~6 us. The DMA cycle time depends on the disk's data rate.

##### Example 3: CPU and DMA Request Simultaneously, Previous Cycle was DMA (RFRQ)

CPU bus request and DMA request appear simultaneously (DMA cycle steal), but the previous cycle was for DMA (RFRQ). Since the previous cycle was a DMA-class request (refresh), the toggled priority now favours the **CPU**.

```
  Time -->
        |
    CPU + DMA requests
    appear here
    (previous cycle
     was RFRQ)
        |
        v
  RFREQ   [=]__________________________________________________
          (previous cycle
           was this refresh)

  BREQ    ////////[===]_________________________________________
                  550ns
                  (DMA must wait -
                   previous cycle was
                   DMA-class, so CPU
                   wins toggled priority)

  BUSRQ   [=====]______________________________________________
          200-320ns
          (CPU wins - previous
           cycle was DMA-class,
           toggled priority
           favours CPU)

  Legend:
    [===]   = Bus granted, performing transfer
    //////  = Requesting, waiting for grant
```

**Priority resolution:**

1. **BUSRQ wins** -- previous cycle was DMA-class (RFRQ), so toggled priority gives CPU the next cycle (rule 5)
2. **BREQ next** -- DMA gets the bus after CPU completes its short cycle

> **This is DMA "cycle stealing"**: The DMA controller "steals" bus cycles between CPU operations. The CPU always gets the bus back quickly (200-320 ns), so the impact on CPU performance is minimal. The DMA controller inserts its transfers in the gaps.

##### Bus Cycle Termination and Timeout

The bus is allocated and released on a **one cycle basis** -- one word transfer or one memory refresh cycle. The BCU monitors cycle duration and enforces the 8 microsecond limit.

**Normal termination:**

At the time of allocation, the BCU starts a **timeout timer**. The timer is reset when the accessed device asserts **BDRY** (Bus Data Ready), which is the handshake signal indicating "transfer completed". Once BDRY is received, the bus cycle terminates normally and the bus is released for the next requestor.

**Timeout abort:**

If no BDRY arrives in time, the CPU ends the stuck cycle **itself, by driving BDRY~ and BERROR~
low**, so the cycle closes as if a device had answered and BERROR~ says that it did not. The
missing answer is also reported inside the CPU as an internal interrupt on **level 14**.

- **Who drives it (ND-120, 3202D rev D, sheet 7, chip 3A):** the timer output TOUT enables a
  74F241. Its output 2Y3 (input tied to GND) pulls **BERROR~** low; 2Y4, whose input is the
  BERROR~ net itself, pulls **BDRY~** low one gate delay later. (Wiring: shown on the drawing.)
- **How long BERROR~ is low:** a **pulse of about 50 ns**. The CPU's own BDRY~ returns through a
  50 ns delay line (BDRY50_n), sets A631, drops TOUT and releases the 74F241; BERROR~ and BDRY~
  release together. (Inferred from the nd-120 Verilog, `DECODE_DGA_POW.v`; the manuals do not
  give the duration.)
- **Order:** BERROR~ falls **before** BDRY~. A card that samples BERROR~ only after it has seen
  BDRY~ may catch the end of the pulse or miss it: latch BERROR~ over the whole cycle instead.
- **Timeout length - the manuals disagree:** 8 us (ND-06.016.01 p94 sec II.4.2: BCU timer started
  at bus allocation, reset by BDRY), 10 us (ND-06.015.02 p189, IOX), 15 us (ND-06.015.02 p169;
  ND-06.026 p155, p165). The ND-120 has no per-cycle counter: a refresh watchdog in the DECODE
  gate array (A630/A631/A633/A636, TOUT = NOR(A631.Q, RFCLK), RFCLK = 39.3216 MHz / 512 =
  76.8 kHz) fires about 19.5-32.6 us after a stuck cycle starts (inferred). **Design for 8 us.**
- **Level 14 is the internal-interrupt level**, not "the power-fail level": ND-06.016.01 Fig II.4.2
  (p95) lists four causes - power fail, memory out of range (MOR), parity error and IOX error
  (IOXERR). The CPU's level-14 handler reads which one it was.
- **Other drivers:** ND-06.016.01 p215 says BERROR~ reports "an error detected during a bus cycle,
  e.g. fatal memory error" (the 1988 termination sheet lists sources C and M). No memory-card
  drawing has been found, so whether a memory card drives it is not known.

```
  Normal cycle:

  BCU timer  [============================]
  BDRY~      ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~|____  device answers, timer stops
  BERROR~    ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~  stays high

  Timeout (nobody answers):

  BCU timer  [==============================X    (8-15 us by the manuals)
  BERROR~    ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~|_|~~ ~50 ns pulse, falls first
  BDRY~      ~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~~|_|~ driven by the CPU, one gate later
                                              ^ cycle closed; level 14 inside the CPU
```

> **Controller card design rules:**
> - **As an IOX slave:** assert BDRY well inside 8 us of being addressed. If BERROR~ is seen in a
>   cycle addressed to this card, the card answered too late (log it). A removed or failed card
>   causes a timeout on every access to its addresses.
> - **As a DMA master:** BDRY~ alone is **not** success, because on a timeout the CPU drives BDRY~
>   too. Success = BDRY~ with **no BERROR~ during that cycle**. Latch BERROR~ while waiting for
>   BDRY~ (ND's 3207 presets a 74LS74 status flip-flop from BERROR~ during its own DMA cycle,
>   cleared by software). On BERROR~ the read data are invalid / the write did not happen:
>   abort, release the bus, report the error in the controller status, no blind retry.
> - LOKI reads BERROR~ on GPIO39 through a 74LVC14 (`NDB_PIN_BERROR_IN`, active high) and never
>   drives it. See `docs/BUS-INTERFACE-HW.md (was BUS-DRIVE-REVIEW.md)`.

##### CPU Allocation Request (BUSRQ)

The CPU may request the bus for one of six reasons:

| Reason | Access Type |
|--------|-------------|
| Instruction fetch | Memory access |
| Operand read | Memory access |
| Indirect address read | Memory access |
| Operand store | Memory access |
| Programmed I/O access (IOX/IOXT, IDENT) | I/O system access |
| System control register access (e.g., ECC register on memory modules) | System control register access |

When any of these operations is in progress, the CPU microprogram activates the internal signal **BUSRQ** (CPU bus request) to the BCU allocation arbiter. In addition to BUSRQ, the microprogram informs the CPU **bus-handshake logic** which type of transfer is to be performed. The handshake logic is then ready to start the transfer as soon as it receives the allocation acknowledge from the BCU.

> **Note**: BUSRQ is an internal CPU signal -- it does not appear on the external bus. The CPU is always physically present on the bus (it hosts the BCU), so it does not need an external request/grant mechanism like DMA controllers do.

##### DMA Allocation Request (BREQ / INGRANT)

A DMA controller requests the bus when it needs more data to output or has a word ready to be written to memory. The request is made via the external **BREQ** signal (wired-OR, active low). The controller must then wait for the BCU to acknowledge the request before any exchange can be performed.

When multiple DMA controllers are present, each controller's request signal is **wired-OR** to a single BREQ line input to the BCU. BREQ may be driven from any slot position in the bus.

To select only **one** DMA controller as the granted bus user at a time, the acknowledge signal is **daisy-chained** in the bus backplane via the INGRANT/OUTGRANT signal pair. The daisy-chain establishes a **sequential priority scheme** -- the controller nearest to the CPU has the highest DMA priority (see DMA Transfer section and DMA Grant Daisy-Chain section for details).

##### Memory Refresh Request (RFRQ / BREF)

Refresh is a periodic operation required by the dynamic MOS memory circuits used in the NORD-100 main memory. By allocating the bus during the refresh period, two problems are solved:

1. **Synchronization**: The refresh cycle is synchronized to other bus activities
2. **Memory protection**: The memory system is inaccessible during refresh since the bus is allocated (blocked)

The refresh request is initiated every **15 microseconds** by an oscillator on the CPU module, activating the internal signal **RFRQ** (Refresh Request) to the BCU. The external bus signal **BREF** (Bus Refresh) is then asserted. A refresh cycle is an address-only, dataless cycle -- the memory system uses the address to select which row to refresh.

#### Bus Cycle Structure

A NORD-100 bus cycle consists of three events:

```
  |  Allocation  |    Transfer    |  Release  |
  |              |                |           |
  |  BCU grants  |  One word      |  Bus      |
  |  bus access  |  exchanged     |  freed    |
  |  to one      |  (address +    |  for next |
  |  requestor   |  data phases)  |  request  |
  |              |                |           |
  <------------- One Bus Cycle -------------->
                                   (max 8 us)
```

1. **Allocation**: The BCU grants the bus to one of the three requestors
2. **Transfer**: The granted bus user exchanges one word with the accessed device (I/O interface or memory). This consists of an Address Cycle followed by a Data Cycle. In the case of memory refresh, the transfer is an address-only, dataless refresh cycle
3. **Release**: The bus cycle terminates (BDRY received) and the bus is freed for the next requestor

> **Important**: The BCU is **not involved** in the data transfer phase. Once the bus is allocated, the data exchange is completely controlled by the granted bus user in handshake with its accessed device. This allows fully asynchronous operation independent of CPU speed and clock frequencies. The BCU only monitors the 8 us timeout.

Only CPU and DMA cycles include actual data exchange. Memory refresh cycles are address-only (dataless). Therefore, when discussing data transfers, the granted bus user is either the CPU or a DMA controller.

Due to the multiplexing of addresses and data on the same physical BD 0-23 lines, the transfer phase is divided into two subcycles: an **Address Cycle** followed by a **Data Cycle**.

#### Address Cycle and Data Cycle

Every bus transfer consists of two phases: an **Address Cycle** followed by a **Data Cycle**. The granted bus user (CPU or DMA controller) drives the address phase, and then an asynchronous handshake governs the data exchange.

#### Address Cycle

When combined with the address strobe **BAPR** (Bus Address Present), the multiplexed address/data lines **BD 0-23** carry addresses.

In the address cycle, the granted bus user presents an address to the device that is to be accessed:

- **Physical memory address** to the memory system, or
- **Device register address** to the I/O interfaces

In addition, the address cycle specifies which of the interrupt levels (10, 11, 12, or 13) is to be investigated by the **IDENT PLxx** instruction.

The CPU bus handshake logic holds the address for approximately **50 ns** after the leading edge of BAPR before continuing to the data cycle. This is the only time-critical constraint in the bus protocol.

#### Data Cycle

In the data cycle, data is exchanged between the I/O register or memory location specified in the address cycle.

Unlike the address cycle, the data cycle uses an **asynchronous handshake** between the granted bus user and the accessed device:

1. The granted bus user issues a control signal indicating **"start of data cycle"**
2. The accessed device completes the transfer and activates a signal indicating **"transfer completed"**
3. The bus cycle is released

Depending on the transfer direction, the "start of data cycle" and "transfer completed" signals also serve as **data strobes**.

The data cycle control signal determines the type of bus operation:

| Control Signal | Operation Type | Description |
|----------------|---------------|-------------|
| **BIOXE** | IOX / IOXT | CPU I/O register access |
| **INIDENT** | IDENT PLxx | Interrupt identification |
| **BMEM** | DMA | Direct memory access by I/O controller |

> **Timing constraint**: One bus cycle (address + data) must not last longer than **8 microseconds**. This gives an I/O controller enough time to read data or assert BINPUT to respond to a read request.

---

#### IOX/IOXT Execution (CPU to I/O Register)

The IOX/IOXT instructions transfer data between the CPU A register and an I/O device register. The CPU is the bus master. The CPU microprogram and bus handshake logic are **direction-agnostic** -- the I/O interface determines whether it is a read or write based on the target register type.

##### Internal CPU Data Path

```
  Address cycle:  DEV.ADDR --> IDB --> WDA --> BD 0-23 (to bus)
  Data cycle:     A register --> IDB --> WDA --> BD 0-23 (to bus)
  Completion:     WDA --> DBR --> A register (echo/confirmation)
```

- **IDB** = Internal Data Bus (CPU internal)
- **WDA** = Write Data Address buffer (last stage before bus)
- **DBR** = Data Bus Register (read-back path from bus)

##### IOX/IOXT Address Phase (Common to Both Directions)

1. CPU receives bus allocation acknowledge from BCU
2. CPU handshake logic enables **WDA** (device register address) onto the BD lines
3. CPU asserts **BAPR** (address strobe)
4. All I/O interfaces latch the device register address from BD lines
5. CPU holds address for ~50 ns after leading edge of BAPR

---

##### IOX/IOXT Output (Write) -- CPU to Device

6. CPU microprogram moves the **A register** via IDB to WDA
7. Bus handshake logic passes WDA to the BD lines
8. When data (A register content) is valid on BD lines, CPU asserts **BIOXE**
9. All I/O interfaces compare the latched address with their own address
10. The matching interface strobes the BD line content into its device register
11. The matching interface asserts **BDRY** ("data accepted")
12. CPU strobes BD content into **DBR** on leading edge of BDRY
13. CPU turns off **BIOXE** in response to BDRY
14. I/O interface detects BIOXE off, turns off **BDRY** -- bus is released
15. Microprogram moves **DBR** to the **A register** (echo path -- A register is left **unchanged**)

###### IOX Output - Signal Timing

```
         Address Phase                    Data Phase (Write)
         |                                |
  /BD 0-23  ====[ DEV REG ADDR ]====xxxx====[ A REGISTER DATA ]========xxxx

          ______                            _______________
  /BAPR         |__________________________|               |__________  --> CPU (out)

          ________                          ___________
  /BIOXE          |________________________|           |______________  --> CPU (out)

          _________________________________________
  /BDRY                                            |___|______________  <-- device (in)
         |       |                          |       |   |
         |    ~50ns                         |    data   |
         |     hold                      data   accepted
       address                          on BD  (strobed
       valid                            valid   into DBR)

  Active LOW: signal idles HIGH, drops LOW when asserted
  Release: /BDRY low -> /BIOXE high -> /BDRY high -> bus free
```

###### IOX Output - Sequence Diagram

```mermaid
sequenceDiagram
    participant CPU as CPU<br/>(Bus Master)
    participant BUS as NORD-100 Bus<br/>(BD 0-23)
    participant DEV as I/O Interface<br/>(Matching Device)

    rect rgb(227, 242, 253)
    Note over CPU,DEV: Address Phase
    CPU->>BUS: BD 0-23 = device register address
    CPU->>BUS: /BAPR asserted (CPU drives)
    BUS->>DEV: Address latched by all interfaces
    Note over CPU: Hold address ~50ns
    end

    rect rgb(232, 245, 233)
    Note over CPU,DEV: Data Phase (IOX Write)
    CPU->>BUS: BD 0-23 = A register content
    CPU->>BUS: /BIOXE asserted (CPU drives)
    BUS->>DEV: Device compares address
    DEV->>DEV: Match! Clock BD into output register
    DEV->>BUS: /BDRY asserted (device drives)
    BUS->>CPU: BDRY strobes BD into DBR
    end

    rect rgb(255, 243, 224)
    Note over CPU,DEV: Release
    CPU->>BUS: /BIOXE released (CPU drives)
    DEV->>BUS: /BDRY released (device drives)
    Note over BUS: Bus free
    CPU->>CPU: DBR to A register (unchanged)
    end
```

---

##### IOX/IOXT Input (Read) -- Device to CPU

The address cycle is identical to the output case. The data cycle also **starts identically** -- the CPU places the A register on the BD lines and asserts BIOXE. The **I/O interface** determines the direction by asserting BINPUT when the target register is an input register. This triggers a **bus turnaround** where the CPU releases the BD lines and the device takes over.

6. CPU moves **A register** via IDB to WDA, drives onto BD lines (same as output)
7. CPU asserts **BIOXE** (same as output)
8. Matching interface detects the target register is an **input register**
9. Interface asserts **BINPUT** ("this is an input transfer")
10. CPU detects BINPUT, **closes WDA buffer** (releases BD lines)
11. CPU asserts **BINACK** ("BD lines are free, go ahead")
12. Interface detects BINACK, enables its **input register data** onto BD lines
13. Interface asserts **BDRY** ("data valid on BD lines")
14. CPU strobes BD content into **DBR** on leading edge of BDRY
15. CPU releases **BINACK** and **BIOXE**
16. Interface detects BIOXE off, releases **BINPUT**, **BDRY**, and BD lines
17. Bus is free
18. Microprogram moves **DBR** to the **A register** (now contains input data)

###### IOX Input - Signal Timing

```
         Address Phase            Data Phase (Input)
         |                        |
  /BD 0-23  ==[ ADDRESS ]==xxxx=[A REG]=xx=====[ I/O REG DATA ]========xxxx

          ______
  /BAPR         |_____________________________________________________  --> CPU (out)

          ________                 ___________________________________
  /BIOXE          |_______________|                                   |  --> CPU (out)

          ___________________
  /BINPUT                    |________________________________________|  <-- device (in)

          __________               ________________________________
  /BINACK           |_____________|                                |__  --> CPU (out)

          _____________________________________________________
  /BDRY                                                        |__|__  <-- device (in)

         |      |          |    |   |                           |  |
         |   ~50ns         | /BINPUT: /BINACK:               data  |
         |    hold         | "input"  "BD free"              valid CPU releases
       address             |                                       /BINACK +
       valid            CPU places                                 /BIOXE
                        A reg on BD
                        (same start as output)

  Active LOW: signal idles HIGH, drops LOW when asserted
  Controller holds /BINPUT, /BDRY, and BD data LOW until /BIOXE goes HIGH.
```

###### IOX Input - Sequence Diagram

```mermaid
sequenceDiagram
    participant CPU as CPU<br/>(Bus Master)
    participant BUS as NORD-100 Bus<br/>(BD 0-23)
    participant DEV as I/O Interface<br/>(Matching Device)

    rect rgb(227, 242, 253)
    Note over CPU,DEV: Address Phase (same as output)
    CPU->>BUS: BD 0-23 = device register address
    CPU->>BUS: /BAPR asserted (CPU drives)
    BUS->>DEV: Address latched by all interfaces
    end

    rect rgb(243, 229, 245)
    Note over CPU,DEV: Data Phase Start (CPU doesn't know direction yet)
    CPU->>BUS: BD 0-23 = A register content
    CPU->>BUS: /BIOXE asserted (CPU drives)
    BUS->>DEV: Device compares address
    DEV->>DEV: Match! Target is INPUT register
    end

    rect rgb(232, 245, 233)
    Note over CPU,DEV: Bus Turnaround (direction resolved)
    DEV->>BUS: /BINPUT asserted (device drives)
    BUS->>CPU: CPU detects BINPUT
    CPU->>CPU: Close WDA buffer (stop driving BD)
    CPU->>BUS: /BINACK asserted (CPU drives)
    BUS->>DEV: Device sees BINACK = BD lines free
    DEV->>BUS: BD 0-23 = input register data (device drives)
    DEV->>BUS: /BDRY asserted (device drives)
    BUS->>CPU: BDRY strobes BD into DBR
    end

    rect rgb(255, 243, 224)
    Note over CPU,DEV: Release
    CPU->>BUS: /BINACK released (CPU drives)
    CPU->>BUS: /BIOXE released (CPU drives)
    DEV->>BUS: /BINPUT released (device drives)
    DEV->>BUS: /BDRY released (device drives)
    DEV->>BUS: BD lines released (device tri-states)
    Note over BUS: Bus free
    CPU->>CPU: DBR to A register (input data)
    end
```

###### IOX Release Ordering

**IOX Output release** (confirmed from ND-06.016.01):
1. Interface asserts /BDRY (data accepted)
2. CPU releases /BIOXE
3. Interface detects /BIOXE high, releases /BDRY
4. Bus free

**IOX Input release** (controller card perspective):
1. Interface asserts /BDRY (data valid on BD lines)
2. CPU strobes BD into DBR
3. CPU releases /BINACK and /BIOXE
4. Interface detects /BIOXE high, releases /BINPUT, /BDRY, and BD lines
5. Bus free

> **Controller design rule**: For IOX input, hold /BINPUT, /BDRY, and BD data stable until /BIOXE goes inactive (HIGH), then release everything. This is the safe approach.

> **Note**: IOX/IOXT uses /BIOXE and /BINACK. DMA uses /BMEM, /BDAP, and /BINPUT for direction. The two bus cycle types use **different** signal sets.

---

#### IDENT PLxx Execution (Interrupt Identification)

The IDENT PLxx instruction identifies which device raised an interrupt on a specific priority level. Multiple devices share each interrupt line, so the CPU must identify **which** device caused the interrupt.

**Instruction format**: `IDENT PL xx` where xx = 10, 11, 12, or 13. Searches only the specified level.

##### Ident Code

Each I/O device controller has a unique **ident code** (interrupt vector). There is a one-to-one correspondence between device, device number, and ident code. The ident code is selectable via a **thumbwheel switch** on the interface card, allowing identical hardware to be configured for different device numbers.

The returned ident code is used via an ident code table to find the device's driver program and IOX device register addresses.

##### The Three-Step Search Mechanism

**Step 1 - Present the level (Address Phase):**

1. CPU places the interrupt level number (10, 11, 12, or 13) on the BD lines
2. CPU asserts **BAPR** (address strobe) -- interfaces have ~100 ns to settle
3. All I/O interfaces latch the level; those with an active interrupt on that level set an internal "flag"

**Step 2 - Search via daisy-chain (Data Phase):**

4. CPU asserts **INIDENT** (via its OUTIDENT output into the daisy-chain)
5. INIDENT propagates through card slots (nearest to CPU = highest priority)
6. Each card checks its "flag":
   - **Flag NOT set**: pass INIDENT through to OUTIDENT with minimal delay
   - **Flag IS set**: **capture** INIDENT -- search stops

**Step 3 - Return ident code:**

7. Capturing interface enables its **ident code** onto the BD lines
8. Interface asserts **BDRY** (identification complete)
9. CPU reads ident code from BD lines into the **A register**
10. Interface **resets its interrupt enable bit** (driver must re-enable later)

> **Important**: The interface's interrupt is auto-disabled after IDENT. The driver must re-enable it after servicing.

###### IDENT PLxx - Signal Timing

```
         Step 1: Present level      Step 2+3: Search and return ident code

  /BD 0-23  ====[ INT LEVEL ]========xxxx====[ IDENT CODE ]============xxxx

          ______
  /BAPR         |_____________________________________________________  --> CPU (out)

          __________________________
  /INIDENT                          |_______________|_________________  --> CPU (out, daisy-chain)

          ________________________________________________
  /BDRY                                                   |___|_______  <-- device (in)
                                    |               |      |
                                  search          code   done
                                  starts          valid
                                 (100ns        (to A register)
                                  window)

  Active LOW: signal idles HIGH, drops LOW when asserted
```

###### IDENT PLxx - Sequence Diagram

```mermaid
sequenceDiagram
    participant CPU as CPU<br/>(Bus Master)
    participant BUS as NORD-100 Bus<br/>(BD 0-23)
    participant C1 as Card Slot N<br/>(No interrupt)
    participant C2 as Card Slot N+1<br/>(Has interrupt!)

    rect rgb(227, 242, 253)
    Note over CPU,C2: Step 1 - Present Level (Address Phase)
    CPU->>BUS: BD 0-23 = interrupt level (10-13)
    CPU->>BUS: /BAPR asserted (CPU drives)
    BUS->>C1: Latch level, check interrupt
    BUS->>C2: Latch level, check interrupt
    C1->>C1: No interrupt on this level
    C2->>C2: Has interrupt! Set flag
    Note over CPU: ~100ns for interfaces to settle
    end

    rect rgb(243, 229, 245)
    Note over CPU,C2: Step 2 - Daisy-chain Search (Data Phase)
    CPU->>BUS: /OUTIDENT asserted (CPU drives)
    BUS->>C1: /INIDENT arrives
    C1->>C1: Flag NOT set, pass through
    C1->>BUS: /OUTIDENT asserted (card drives)
    BUS->>C2: /INIDENT arrives
    C2->>C2: Flag IS set! Capture INIDENT
    Note over C2: Search stops here
    end

    rect rgb(232, 245, 233)
    Note over CPU,C2: Step 3 - Return Ident Code
    C2->>BUS: BD 0-23 = ident code (device drives)
    C2->>BUS: /BDRY asserted (device drives)
    BUS->>CPU: BDRY strobes BD into DBR
    C2->>C2: Reset interrupt enable bit
    end

    rect rgb(255, 243, 224)
    Note over CPU,C2: Release
    Note over BUS: Bus free
    CPU->>CPU: DBR to A register (ident code)
    end
```

###### IDENT Critical Design Rules

- **No empty slots**: An empty slot permanently blocks the daisy-chain. Use pass-through jumpers (INIDENT to OUTIDENT, INGRANT to OUTGRANT) in unused slots.
- **Priority within a level**: Nearest card to CPU has highest priority within the same interrupt level.
- **Level search order**: CPU typically executes IDENT PL 13 first, then 12, 11, 10. Lower-level interrupts remain pending until served.

---

#### Memory Reference Cycles (CPU and DMA)

Both CPU-initiated and DMA-initiated memory cycles use the **same bus protocol**. The only difference is in how the bus is allocated (BCU internal grant for CPU, BREQ/INGRANT daisy-chain for DMA).

##### Memory Cycle Signals

| Signal | Function |
|--------|----------|
| **/BAPR** | Address strobe -- memory address valid on BD 0-23 |
| **/BMEM** | Memory cycle indicator |
| **/BINPUT** | Direction: HIGH (inactive) = read, LOW (active) = write |
| **/BDAP** | Read: "BD free for memory data". Write: "data valid from bus master" |
| **/BDRY** | Transfer complete (from memory). Leading edge = grant done, trailing edge = bus free |
| **/BPERR** | Parity/ECC error from memory (if applicable) |

> **Note**: /BIOXE and /BINACK are **not used** in memory cycles. They are exclusive to IOX/IOXT.

##### Memory Read (CPU or DMA)

1. Bus master places **memory address** on BD 0-23
2. Bus master asserts **/BAPR** (address strobe)
3. **/BMEM** (memory cycle) is asserted by the BCU on the CPU card. In a DMA cycle it is already low from the grant, before step 1; a DMA controller never drives it
4. **/BINPUT** remains inactive (HIGH) = **read** direction
5. Bus master removes address, asserts **/BDAP** ("BD lines free for data from memory")
6. Memory places read data on BD 0-15, asserts **/BDRY** (data valid)
7. Bus master strobes BD content on BDRY leading edge
8. Trailing edge of /BDRY releases the bus

##### Memory Write (CPU or DMA)

1. Bus master places **memory address** on BD 0-23
2. Bus master asserts **/BAPR** (address strobe)
3. **/BMEM** (memory cycle) is asserted by the BCU on the CPU card. In a DMA cycle it is already low from the grant, before step 1; a DMA controller never drives it
4. Bus master asserts **/BINPUT** (LOW) = **write** direction
5. Bus master places write data on BD 0-15
6. Bus master asserts **/BDAP** (data present -- data valid on BD lines)
7. Memory strobes data on BDAP
8. Memory asserts **/BDRY** ("data accepted")
9. Trailing edge of /BDRY releases the bus

##### DMA cycle: who drives what

Source: ND-06.016.01 NORD-100 Input/Output System, sec. V.4, Fig. V.4.1 (DMA output = memory read)
and Fig. V.4.2 (DMA input = memory write). Corrected 2026-12-01: an earlier version of this section
had the DMA controller driving /BMEM.

| Line | Driven by | Meaning in a DMA cycle |
|---|---|---|
| /BREQ | DMA controller | Request. May be released once the grant is taken |
| /BMEM | **BCU on the CPU card** | Issued as the request is granted. Enables memory and **freezes** the request status of all DMA controllers. A DMA controller never drives it |
| /INGRANT, /OUTGRANT | BCU, then each card in the chain | Search chain. The winner keeps its /OUTGRANT inactive for the whole cycle |
| BD address, /BAPR | DMA controller | Address phase. /BAPR is never active in the data phase |
| /BINPUT | DMA controller | Low = write to memory, high = read. Asserted with the address |
| /BDAP | **DMA controller**, in both directions | Write: "my data is valid, take it". Read: "the address is off the bus, memory may drive it" |
| /BDRY | **Memory** | Write: "data accepted". Read: "my data is valid, take it" |

Rules for a DMA controller:

1. A controller may take the grant only if its /BREQ was already asserted **when /BMEM fell**. If
   /INGRANT arrives and that was not the case, it must pass the grant on to /OUTGRANT.
2. Write: put the data on BD first, then assert /BDAP. Read: remove the address (no feedback from
   memory), then assert /BDAP, and take the data when /BDRY falls.
3. The handshake ends in this order: /BDRY falls -> /BDAP rises -> /BDRY rises. The leading edge of
   /BDRY ends the grant: the BCU releases /BMEM and /INGRANT there, while /BDAP is still low. That is
   normal, not an abort. The trailing edge of /BDRY ends the bus cycle.

###### Memory Cycles - Signal Timing

```
  Memory READ (CPU or DMA):

  /BD 0-23  ====[ MEM ADDRESS ]==========xxxx=====[ READ DATA ]========xxxx
                                                    (driven by memory)
          ______
  /BAPR         |_____________________________________________________  --> bus master (out)

          ____________          ___________________________
  /BMEM               |_______|                           |___________  --> BCU on the CPU card (out)

  /BINPUT ____________________________________________________________  (stays HIGH = read)

          ____________________          ___________________
  /BDAP                       |________|                   |__________  --> bus master (out)
                                       "BD free for
          _______________________________________________  memory"
  /BDRY                                                  |___|________  <-- memory (in)
                                                        data  trailing
                                                       valid  edge =
                                                              bus free

  Memory WRITE (CPU or DMA):

  /BD 0-23  ====[ MEM ADDRESS ]==========xxxx=====[ WRITE DATA ]=======xxxx
                                                    (driven by bus master)
          ______
  /BAPR         |_____________________________________________________  --> bus master (out)

          ____________          ___________________________
  /BMEM               |_______|                           |___________  --> BCU on the CPU card (out)

          ____________          ___________________________
  /BINPUT              |_______|                           |__________  --> bus master (out)
                                        (LOW = write)

          ____________________          ___________________
  /BDAP                       |________|                   |__________  --> bus master (out)
                                       "data valid
          _______________________________________________  from master"
  /BDRY                                                  |___|________  <-- memory (in)
                                                        data  trailing
                                                      accepted edge =
                                                       by mem  bus free

  Active LOW: signal idles HIGH, drops LOW when asserted
```

###### Memory Read - Sequence Diagram

```mermaid
sequenceDiagram
    participant CPU as CPU<br/>(Bus Master)
    participant BUS as NORD-100 Bus<br/>(BD 0-23)
    participant MEM as Memory<br/>System

    rect rgb(227, 242, 253)
    Note over CPU,MEM: Memory READ (Instruction Fetch / Operand Read)
    CPU->>BUS: BD 0-23 = memory address (CPU drives)
    CPU->>BUS: /BAPR asserted (CPU drives)
    CPU->>BUS: /BMEM asserted (CPU drives)
    Note over BUS: /BINPUT inactive = READ direction
    CPU->>BUS: /BDAP asserted (CPU drives) = BD free for memory
    MEM->>BUS: BD 0-23 = read data (memory drives)
    MEM->>BUS: /BDRY asserted (memory drives) = data valid
    BUS->>CPU: CPU strobes data
    MEM->>BUS: /BDRY released (memory drives)
    Note over BUS: Trailing edge of BDRY = bus free
    end
```

###### Memory Write - Sequence Diagram

```mermaid
sequenceDiagram
    participant CPU as CPU<br/>(Bus Master)
    participant BUS as NORD-100 Bus<br/>(BD 0-23)
    participant MEM as Memory<br/>System

    rect rgb(232, 245, 233)
    Note over CPU,MEM: Memory WRITE (Operand Store)
    CPU->>BUS: BD 0-23 = memory address (CPU drives)
    CPU->>BUS: /BAPR asserted (CPU drives)
    CPU->>BUS: /BMEM asserted (CPU drives)
    CPU->>BUS: /BINPUT asserted (CPU drives) = WRITE direction
    CPU->>BUS: BD 0-23 = write data (CPU drives)
    CPU->>BUS: /BDAP asserted (CPU drives) = data valid
    BUS->>MEM: Memory strobes data on BDAP
    MEM->>BUS: /BDRY asserted (memory drives) = data accepted
    MEM->>BUS: /BDRY released (memory drives)
    Note over BUS: Trailing edge of BDRY = bus free
    end
```

---

#### DMA Transfer (I/O Controller as Bus Master)

A DMA transfer has two parts:
1. **Allocation**: BCU grants the bus via BREQ/BMEM/INGRANT
2. **Memory reference**: Granted DMA controller performs a standard memory read or write. The BCU is **passive** but monitors the 8 us timeout.

##### DMA Bus Request and Grant

1. DMA controller asserts **/BREQ** (wired-OR)
2. BCU grants the request, issues **/BMEM** which:
   - Enables the memory system
   - **Freezes DMA request status** for stable INGRANT/OUTGRANT daisy-chain
3. **Leading edge of /BMEM** = last chance for a DMA request to be served by current INGRANT search
4. INGRANT propagates through daisy-chain. Controller that has BREQ active at BMEM edge and receives INGRANT **captures** the grant (does not pass to OUTGRANT)

##### DMA Address Phase

5. Granted controller places **memory address** on BD 0-23
6. Controller asserts **/BAPR** (address strobe)
7. Memory latches address
8. Controller removes address (no feedback from memory needed)

##### DMA Output -- Memory Read (Memory to Controller)

**/BINPUT inactive** (HIGH) = memory **read** direction.

9. Controller asserts **/BDAP** ("BD lines free for data from memory")
10. Memory places data on BD 0-15, asserts **/BDRY** (data valid)
11. Controller strobes BD content into its data buffer on /BDRY leading edge
12. /BDRY leading edge: terminates grant mechanism
13. /BDRY trailing edge: releases bus

###### DMA Output (Memory Read) - Signal Timing

```
          ___________________                                 _______
  /BREQ                      |_______________________________|          <-- DMA ctrl (out)

          __
  /BMEM    |_____________________________________________|__________    --> BCU (out)
                (freezes DMA request status)
          _____
  /INGRANT     |____________________|___________________________        --> BCU (out, daisy-chain)
                (captured by requesting controller)

  /BD 0-23  ==========[ MEM ADDRESS ]========xxxx====[ READ DATA ]====xxxx
                                                      (driven by memory)
          ______
  /BAPR         |___________________________________________________    --> DMA ctrl (out)

  /BINPUT _________________________________________________________     (stays HIGH = read)

          ________________________________
  /BDAP                                   |__________|______________    --> DMA ctrl (out)
                                          "BD free
          _______________________________________________  for memory"
  /BDRY                                                  |___|______    <-- memory (in)
                                                        data trailing
                                                       valid  edge =
                                                     (strobe  bus
                                                      into    released
                                                     buffer)

  Active LOW: signal idles HIGH, drops LOW when asserted
```

###### DMA Output (Memory Read) - Sequence Diagram

```mermaid
sequenceDiagram
    participant DMA as DMA Controller<br/>(Requesting)
    participant BCU as BCU<br/>(on CPU module)
    participant BUS as NORD-100 Bus<br/>(BD 0-23)
    participant MEM as Memory<br/>System

    rect rgb(243, 229, 245)
    Note over DMA,MEM: Allocation Phase
    DMA->>BUS: /BREQ asserted (DMA drives, wired-OR)
    BUS->>BCU: BCU detects BREQ
    BCU->>BUS: /BMEM asserted (BCU drives)
    Note over BUS: BMEM freezes DMA request status
    BCU->>BUS: /OUTGRANT asserted (BCU drives)
    BUS->>DMA: /INGRANT arrives via daisy-chain
    DMA->>DMA: Had BREQ at BMEM edge? YES = capture grant
    end

    rect rgb(227, 242, 253)
    Note over DMA,MEM: DMA Output - Memory READ
    DMA->>BUS: BD 0-23 = memory address (DMA drives)
    DMA->>BUS: /BAPR asserted (DMA drives)
    Note over BUS: /BINPUT inactive = READ
    DMA->>BUS: /BDAP asserted (DMA drives) = BD free for memory
    MEM->>BUS: BD 0-23 = read data (memory drives)
    MEM->>BUS: /BDRY asserted (memory drives) = data valid
    BUS->>DMA: DMA strobes data into buffer
    MEM->>BUS: /BDRY released (memory)
    Note over BUS: BDRY trailing edge = bus free
    end
```

##### DMA Input -- Memory Write (Controller to Memory)

**/BINPUT active** (LOW) = memory **write** direction.

9. Controller places write data on BD 0-15
10. Controller asserts **/BDAP** (data valid on BD lines)
11. Memory strobes data into its buffer on /BDAP
12. Memory asserts **/BDRY** ("data accepted")
13. /BDRY leading edge: terminates grant mechanism
14. /BDRY trailing edge: releases bus

###### DMA Input (Memory Write) - Signal Timing

```
          ___________________                                 _______
  /BREQ                      |_______________________________|          <-- DMA ctrl (out)

          __
  /BMEM    |_____________________________________________|__________    --> BCU (out)
                (freezes DMA request status)
          _____
  /INGRANT     |____________________|___________________________        --> BCU (out, daisy-chain)
                (captured by requesting controller)

  /BD 0-23  ==========[ MEM ADDRESS ]========xxxx====[ WRITE DATA ]===xxxx

          ______
  /BAPR         |___________________________________________________    --> DMA ctrl (out)

          ______________________
  /BINPUT                       |___________________________|_______    --> DMA ctrl (out)
                                         (LOW = write)

          _________________________________
  /BDAP                                    |__________|_____________    --> DMA ctrl (out)
                                           data
          _______________________________________________  valid
  /BDRY                                                  |___|______    <-- memory (in)
                                                  from  data trailing
                                                  ctrl accepted edge =
                                                         by     bus
                                                        memory released

  Active LOW: signal idles HIGH, drops LOW when asserted
```

###### DMA Input (Memory Write) - Sequence Diagram

```mermaid
sequenceDiagram
    participant DMA as DMA Controller<br/>(Requesting)
    participant BCU as BCU<br/>(on CPU module)
    participant BUS as NORD-100 Bus<br/>(BD 0-23)
    participant MEM as Memory<br/>System

    rect rgb(243, 229, 245)
    Note over DMA,MEM: Allocation Phase
    DMA->>BUS: /BREQ asserted (DMA drives, wired-OR)
    BUS->>BCU: BCU detects BREQ
    BCU->>BUS: /BMEM asserted (BCU drives)
    Note over BUS: BMEM freezes DMA request status
    BCU->>BUS: /OUTGRANT asserted (BCU drives)
    BUS->>DMA: /INGRANT arrives via daisy-chain
    DMA->>DMA: Had BREQ at BMEM edge? YES = capture grant
    end

    rect rgb(232, 245, 233)
    Note over DMA,MEM: DMA Input - Memory WRITE
    DMA->>BUS: BD 0-23 = memory address (DMA drives)
    DMA->>BUS: /BAPR asserted (DMA drives)
    DMA->>BUS: /BINPUT asserted (DMA drives) = WRITE
    DMA->>BUS: BD 0-23 = write data (DMA drives)
    DMA->>BUS: /BDAP asserted (DMA drives) = data valid
    BUS->>MEM: Memory strobes data on BDAP
    MEM->>BUS: /BDRY asserted (memory drives) = data accepted
    MEM->>BUS: /BDRY released (memory)
    Note over BUS: BDRY trailing edge = bus free
    end
```

##### DMA Signal Summary

| Signal | DMA Read (Output) | DMA Write (Input) |
|--------|-------------------|-------------------|
| /BINPUT | HIGH (inactive) = read | LOW (active) = write |
| /BDAP | "BD free for memory data" | "Controller data valid on BD" |
| /BDRY leading edge | Terminates grant mechanism | Terminates grant mechanism |
| /BDRY trailing edge | Releases bus | Releases bus |

##### DMA Notes

- A DMA controller gets **one bus cycle** per BREQ/INGRANT exchange. For block transfers, re-assert BREQ for each word.
- "DMA Input/Output" is named from the **memory's perspective** (Input = data into memory = write, Output = data from memory = read).
- **/BINPUT dual role**: In IOX, the I/O interface asserts BINPUT to indicate "input register". In DMA, the bus master uses BINPUT to signal **write direction** to memory.
- **MOR (Memory Out of Range)**: If /BDRY is not received within 8 us, BCU aborts. Reported in PES register (bit 14 = DMA, bit 15 = Fetch).
- **Empty slots break the INGRANT/OUTGRANT chain**. Unused slots must strap INGRANT to OUTGRANT.

---

### Signal Polarity

All control signals on the NORD-100 bus are **active LOW** (negated). On the physical bus:

- **Asserted/Active** = signal pulled LOW (0.0 - 0.5V) by the driving device
- **Released/Inactive** = signal floats HIGH (2.4 - 5.0V) via pull-up resistors; with the backplane termination (ND 1988 sheet) a released line actually rests at about 3.4 V (control) or 3.0 V (BD)

All ASCII timing diagrams show **correct physical polarity**: HIGH (---) = idle, LOW (___) = asserted. Signal names use the "/" prefix (e.g., /BAPR, /BDRY). Direction arrows: `-->` = drives (out), `<--` = drives (in).

**BD 0-23 data lines**: Also active-low. A data bit with logical value "1" is LOW on the bus. The inverting buffers on the CPU card (74ALS534 input, 74AS648 output) handle the conversion between positive-logic internal data and negative-logic bus data.

---

### Source Data

Data extracted from: `ND-120 Commands.xlsx` (Ronny's private spreadsheet, not in any repo)
- Sheets: "C-BUS", "C-PLUG (ND-BUS)", "Signal Names"

Bus cycle protocols from: ND-06.016.01 NORD-100 Input/Output System reference manual
