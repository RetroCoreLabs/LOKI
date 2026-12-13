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
| **[CONN]** | [ND-100-BUS-C-CONNECTOR.md](https://github.com/RetroCoreLabs/NDInsight/blob/main/SINTRAN/Devices/BusSignals/ND-100-BUS-C-CONNECTOR.md) (in NDInsight) — signal/connector reference |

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
> data word inverted. See `docs/TESTING.md` §7.4 (the three bugs the old classifier had).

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
  this doc pins down): `docs/TESTING.md` §7.4.
- Connector pinout, buffer parts, timing windows (50 ns BAPR, 100 ns IDENT):
  [ND-100-BUS-C-CONNECTOR.md](https://github.com/RetroCoreLabs/NDInsight/blob/main/SINTRAN/Devices/BusSignals/ND-100-BUS-C-CONNECTOR.md) (in NDInsight).
- Full DMA figure-by-figure derivation: `nd-120/Verilog/docs/nd100-bus-dma.md`.
- Primary manual: `NDInsight/Reference-Manuals/ND-06.016.01_NORD-100_Input_Output_System.md`
  (chapters III = IOX, IV = IDENT, V = DMA).

## ND-100 System Bus - C Connector Signal Reference

The full C connector reference (pinout, every signal, backplane termination, bus drivers, bus
cycles, level shifting) is kept in the NDInsight repository, which is the reference for Norsk Data
hardware facts:
[ND-100-BUS-C-CONNECTOR.md](https://github.com/RetroCoreLabs/NDInsight/blob/main/SINTRAN/Devices/BusSignals/ND-100-BUS-C-CONNECTOR.md).

Correct or extend it there, not here.
