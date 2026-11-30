# LOKI-CPU — analysis of a dedicated ND-100/120 CPU-slot card

Status: architecture analysis, no schematic yet. Working name **LOKI-CPU**. Bus facts from
`docs/design/ND-100-BUS-C-CONNECTOR.md` (ND-120 3202D CPU traces); LOKI facts from the rev1 netlist.
Companion to `CPU-MODE-ANALYSIS.md` (which compared dual-mode LOKI vs. separate card).

> **Correction (2026-11-30) - bus termination is on the backplane.** ND's "ND-100-BUS termination"
> sheet (General Product Information, 30 June 1988; typed out in NDInsight
> `SINTRAN/Devices/BusSignals/ND-100-BUS-TERMINATION.md`) terminates the bus on the **backplane** at
> both ends: BD0–23 220 Ω to +5V / 330 Ω to GND (idle 3.0 V); 20 control lines (including BREQ,
> BINT10–13/15, LOAD, RESTART, CONTINUE, STOP) 180/390 Ω to +5V (idle 3.4 V); BREF, BDRY, BINACK,
> BMCL, BMEM, BMINH 180/390 Ω to +5V standby; PA0–3 and the daisy-chain pairs not terminated. The
> "CPU-card pull-ups" below copy what the 3202D carries; they are not what holds the bus up, and on a
> backplane built to that sheet LOKI-CPU does not need them (each one only adds about 1 mA to every
> driver's sink load). Whether to keep them is **open**. Every driver on the bus must sink about
> **50 mA** per control line (49.1 mA at 0.4 V) and **40 mA** per BD line (39.4 mA at 0.4 V).
> Pin names: A17 is PANREQ in the 1980 table but SEMRQ on the 1988 sheet (open disagreement); B18
> BPERR is BPARERR on the 1988 sheet.

## 1. Purpose and scope

A card for the **CPU slot** of an ND-100 crate / LOKI test backplane that does everything the bus
sees from the 3202D CPU card:

- master IOX/IOXT, IDENT PLxx and memory cycles; answer DMA memory cycles when no ND memory card is
  fitted,
- be the **BCU**: arbitrate BREQ, originate the OUTGRANT and OUTIDENT daisy chains,
- generate BREF (refresh), BMCL (master clear), RUN, BMINH,
- receive BINT10–13/15, BPERR and the panel lines LOAD/STOP/CONTINUE/RESTART/PANREQ,
- carry the **CPU-card pull-ups** (BD0–23 and the ten wired-OR control inputs).

Brain: either a **Tang Nano 20K** (ND-120 core from the nd-120 repo → real instruction execution) or an
**Olimex RP2350-PICO2-BB48R** (bus exerciser / software emulator). One PCB, host-agnostic (§4).

## 2. Signal list — what the CPU card drives and receives

| Signal | J1 | CPU card role | 3202D driver | LOKI-CPU driver | Host class |
|---|---|---|---|---|---|
| BD0–23 | A/C 3–10, B 3–10 | drive addr+data / read data | 74AS648 3-state / 74ALS534 | 3× 74LVC574 out-latch + 3× 74LVC245 / 3× 74LVC574 in-latch | muxed (DBUS) |
| BAPR | A20 | drive + read back | 7407 OC | 74LVC07 | fast direct |
| BDAP | C18 | drive + read back | 7438 OC | 74LVC07 | fast direct |
| BMEM | C20 | drive | 7438 OC | 74LVC07 | fast direct |
| BINPUT | A18 | drive + read back | 7407 OC | 74LVC07 | fast direct |
| BIOXE | C19 | drive | 74F241 3-state | 74LVC125/244 | fast direct |
| BINACK | B19 | drive | 74F241 3-state | 74LVC125/244 | fast direct |
| BDRY | A19 | read; drive only when the card answers as memory | 74F241 3-state / '244 in | 74LVC125 (enable only in own phase) + '14 in | fast direct |
| OUTIDENT | C22 | originate IDENT chain | 74F241 3-state | 74LVC125 | fast direct |
| OUTGRANT | C23 | originate GRANT chain | 74F00 push-pull | 74LVC125 (always enabled) | fast direct |
| BREQ | C12 | read (arbiter) | 74F244 + pull-up | 74LVC14 + 4.7 k pull-up | fast direct |
| BREF | A12 | drive | 7407 OC | 74LVC07 | control latch |
| BMCL | B20 | drive + read back | 7406 OC | 74LVC07 | control latch / status |
| RUN | B14 | drive | 7407 OC | 74LVC07 | control latch |
| BMINH | B23 | drive (power sequencing) | 7407 OC | 74LVC07 | control latch |
| BERROR | B21 | drive (reserved) | 74F241 | 74LVC125 | control latch |
| PANREQ | A17 | drive + read | 7438 OC / '244 | 74LVC07 + status | control latch / status |
| BINT10–13, 15 | A15, C15, A16, C16, C17 | read | 74F244 + pull-ups | status buffer + 4.7 k pull-ups | status (polled) |
| LOAD, RESTART, CONTINUE, STOP | B12, B13, B15, B16 | read (panel) | 74F244 + pull-ups | status buffer + 4.7 k pull-ups | status |
| BPERR | B18 | read | 74F244 | status buffer | status |
| INIDENT / INGRANT | A22 / A23 | not used in the CPU slot | — | NC (or test point) | — |
| INCONTR → OUTCONTR | A21 → C21 | reserved chain | — | 0 Ω pass-through (as LOKI R25) | — |
| PA0–3, BLANK, BCRQ | — | I/O cards only | — | NC | — |
| POW SENSE | A/B/C 29 | power-fail detect (BINT14 internal) | analogue | optional comparator → status | status |

Totals: 24 BD lines + 26 control lines. **Pull-ups on the card:** 24 × 4.7 k on BD (6 × 4-resistor
arrays) + 10 × 4.7 k on BREQ, BINT10–13/15, LOAD, RESTART, CONTINUE, STOP. Values follow the 3202D
BD networks (4.7 k); the control-input pull-up value is not in the reference — 4.7 k assumed.

## 3. Block diagram

```
 host module          host-side translators        bus-logic domain (3.3 V)          ND bus (5 V TTL)
 (Tang / Olimex)      VCCA = host VCCIO            (LOKI glue, proven)               J1 DIN41612 3x32
 ┌──────────┐  DBUS0-7 ┌───────────┐  DBUS0-7  ┌─ 3× 574 out-latch → 3× 245 ─┐    BD0-23 + 24× 4.7k
 │          │◄───────►│ 74LVC8T245 │◄────────►├─ 3× 574 in-latch  ◄──────────┤◄─► 
 │  FPGA /  │ strobes │ 74LVC1T45/ │ strobes   ├─ ctrl 574 → '07 / '125 ─────┤──► BREF BMCL RUN BMINH BERROR
 │  RP2350  │────────►│ 2T45 / 4T  │──────────►├─ status 245 ◄─ '14 ◄────────┤◄── BINT, panel, BPERR (+pull-ups)
 │          │ fast IO │            │ fast IO   ├─ '07 / '125 / '14 ──────────┤◄─► BAPR BDAP BMEM BINPUT BIOXE
 └──────────┘◄──────►└───────────┘◄─────────►└─────────────────────────────┘    BINACK BDRY OUTIDENT OUTGRANT BREQ
```

## 4. Voltage levels — 3.3 V or 1.8 V host

**Tang Nano 20K:** Sipeed's datasheet/schematic state the header banks run at **VCCIO 3.3 V** and are
**not 5 V tolerant**; the repo's `nd120_tang20k_rig.cst` already uses `LVCMOS33` on all 34 balls.
That is *[to confirm on your board's schematic]* — and other candidate FPGA boards (Primer 25K,
Mega) do have 1.8 V banks. So the card is designed not to care:

- **Bus-logic domain fixed at 3.3 V** — the same 74LVC574/245/07/125/14 glue as LOKI. It must stay
  ≥ 3.0 V: at 1.8 V its push-pull highs (BD, BIOXE, BINACK, OUTIDENT, OUTGRANT) would be below the
  2.0 V TTL V_IH. LVC inputs and open-drain outputs tolerate the 5 V bus; push-pull 3.3 V highs meet
  TTL levels (as on LOKI).
- **Host-side dual-rail translators** between host and glue, A side powered from the host's own
  VCCIO pin (1.65–3.6 V or wider), B side 3.3 V:
  - DBUS0–7 (bidirectional): **74LVC8T245** (direction pin from host, or SN74AXC8T245),
  - strobes and fast lines (unidirectional): **74LVC1T45 / 2T45 / 4T245**-class.
  With a 3.3 V host these are just buffers; with a 1.8 V host they translate. One PCB, any host.
- Optional upgrade: make the three BD transceivers **74LVC8T245 with VCCB = 5 V**, giving real 5 V
  push-pull highs like the 74AS648. Not required (LOKI uses 3.3 V highs).
- Translator propagation adds ≈ 4–8 ns per stage — small against the ND bus's ~100 ns windows.

*Verify LCSC/JLC stock for the translators before committing; they are typically "extended" parts.*

## 5. Host pin budget (LOKI-style 8-bit internal bus)

| Group | Pins |
|---|---|
| DBUS0–7 (+ DBUS direction for the 8T245) | 9 |
| OE_IN_0–2, LE_OUT_0–2, BD_OE | 7 |
| Fast outputs: BAPR, BDAP, BMEM, BINPUT, BIOXE, BINACK, OUTIDENT, OUTGRANT | 8 |
| Fast inputs: BDRY, BINPUT, BAPR read-back, BREQ | 4 |
| BDRY output + its enable | 2 |
| Control latch LE (+ /OE held off by pull-up until init) | 1 |
| Status buffers ×2 (BINT ×5, panel ×5, BPERR, BMCL, POW-fail, spare) /OE | 2 |
| **Total** | **≈ 33** |

- **Tang Nano 20K: 34 usable header balls → fits with ~1 spare.** Moving BAPR read-back and BDRY-out
  enable onto the status/control latches buys 2 more. Tang's USB-UART/JTAG are on the on-board
  BL616, not on the headers.
- **Olimex BB48R: 48 → ~15 spare** (enough to keep the ESP32-S3 link from LOKI if wanted).

## 6. Timing feasibility

- FPGA host: a full IOX cycle is FPGA-clocked (27 MHz osc, PLL to ~100 MHz); latch writes take one
  clock, so ND-native 200–320 ns CPU cycles and ~550 ns DMA cycles are achievable; refresh every
  15 µs costs ~2 % bus time.
- RP2350 host: PIO at 150 MHz, latch writes ~10–30 ns; ND-native timing achievable for the fast
  handshake; IDENT/DMA arbitration in PIO + C.
- 8 µs bus timeout must be implemented by the card (abort + BINT14-equivalent to the core).

## 7. Size, layers and BOM (estimate)

| Item | Qty |
|---|---|
| BD path: 74LVC574 ×6, 74LVC245 ×3 | 9 |
| Control: 74LVC07 ×2, 74LVC125 ×2 (or '244 ×1 + '125 ×1), 74LVC14 ×1, control 574 ×1, status 245 ×2 | 8 |
| Host translators: 74LVC8T245 ×1, 4T/2T/1T45 ×3–4 | 4–5 |
| Pull-ups: 6 × 4-array (BD) + 10 discrete, decoupling ~22 × 100 nF, bulk | ~45 |
| Host module | Tang Nano 20K (hand-fit on 2 × 20-pin sockets) or BB48R |
| J1 DIN41612 3×32 male horizontal (TE 5650473-5, as LOKI) | 1 |

≈ 21 ICs, ~5500 mm² of parts incl. J1 and module → **fits 100 × 100 mm on 4 layers** (inner GND +
3.3 V/5 V), tight. Same JLCPCB process as LOKI; the module is a hand-fit/socketed part.

## 8. Re-use from LOKI rev1

Copy as-is: Backplane sheet (J1 + pinout + supply naming), BD slice sheet (574/245 ×3), power entry
(F1, OR-ing diodes, TVS), placement pattern (slices beside J1 rows 3–10, control beside rows 12–23).
Change: BusControl becomes the mirror (drivers ↔ receivers swapped, '125 tri-state drivers, chain
originators), plus CPU pull-ups, control latch, status buffers, host translators.

## 9. What LOKI-CPU cannot do on its own

- Execute ND software — only with the Tang + ND-120 core (its maturity is the main project risk).
- Front panel UI: lines are received, but a panel (or a USB/serial "virtual panel") is separate.
- Memory: if no ND memory card is fitted, memory lives in the host (Tang SDRAM / BB48R 8 MB PSRAM).

## 10. Open questions

1. Host: **Tang Nano 20K** (real ND-120) or **Olimex** first? (One PCB can't easily carry both
   footprints; pick one, keep the translator-isolated interface so the other can follow.)
2. Board size: stay ≤ 100 × 100 mm (cheapest JLC tier) or allow larger for easier routing?
3. Will ND DRAM memory cards be in the test crate (decides BREF and memory emulation)?
4. Front panel / POW SENSE power-fail detection needed in rev A?
5. Confirm the Tang Nano 20K header VCCIO on your board's schematic (expected 3.3 V).

---

## 11. Control panel as a separate board (serial link to the host)

Idea: the ND front-panel controls — key switch (e.g. LOCK), push-buttons (STOP, LOAD, CONTINUE,
RESTART, MCL), indicators (RUN, …) — live on a **panel board** that talks to the LOKI-CPU host over a
serial link. The panel is emulated; the CPU core sees the same events it would get from the real lines.

### What moves where

| Function | Original ND path | With a panel board |
|---|---|---|
| STOP, LOAD, CONTINUE, RESTART | wired-OR bus lines B16, B12, B15, B13 (CPU crate) | panel buttons → link → core; bus lines kept **pulled up** on LOKI-CPU, not received in rev A |
| MCL (master clear) button | panel → CPU → BMCL | panel → link → core → BMCL driver (already on the card) |
| Key switch (LOCK/ON/STANDBY) | panel-internal (disables buttons) | panel MCU logic; state reported over link |
| RUN lamp | CPU drives RUN (B14) | still driven on the bus **and** reported to the panel |
| PANREQ | panel ↔ CPU semaphore (A17) | handled in the link protocol; bus line kept pulled up (optional driver) |
| Lamps / displays | panel hardware | panel MCU drives LEDs/display from link messages |

The **bus lines stay terminated** (pull-ups on LOKI-CPU), so any diagnostic card that drives them still
sees correct levels; receiving them can be added later via the second status buffer (fit/no-fit).

### Link choice

| Link | Host pins | Notes |
|---|---|---|
| SPI | 4 (SCK, MOSI, MISO, CS) + IRQ | fast, but fragile over a ~0.5–1 m ribbon to the crate front |
| **UART** | **2** (TX, RX) | 1–3 Mbaud is far more than a panel needs; easy framing; tolerant of cable length |
| UART over **RS-485** | 2 | add a transceiver pair for a long / noisy run; same firmware |
| I²C to expanders | 2 | panel without an MCU (PCA9555 etc.); fine at 100–400 kHz, short cable only |

**Decision (2026-11-27): UART (optionally RS-485)** with a small MCU on the panel board (RP2040 / ESP32-S3).
That MCU does debouncing, key-lock logic, LEDs/display, and can also offer a USB or Wi-Fi "virtual
panel". SPI is fine for the Olimex host (pins to spare) but costs the Tang 2 pins it does not have.

### Effect on the Tang pin budget (§5)

| Change | Pins |
|---|---|
| Panel lines no longer received → one status buffer instead of two | −1 |
| Panel link (UART) | +2 |
| Move BAPR read-back and BDRY-out enable onto status/control latch | −2 |
| **New total** | **≈ 32 of 34** (2 spare) |

With SPI instead of UART it would be 34 of 34 — no spare, not recommended on the Tang.

### Panel board sketch

- MCU (RP2040 or ESP32-S3), key switch, 5–8 push-buttons, RUN + status LEDs, optional address/data
  display (LED matrix or OLED).
- Connector to LOKI-CPU: 4–6 pins (TX, RX, GND, +5 V or +3.3 V, optional RESET/IRQ); 3.3 V logic on
  both ends, so no level shifting (the LOKI-CPU host-side translators handle a 1.8 V host).
- Power from the crate via LOKI-CPU, or USB-C on the panel itself.
- Open: which buttons/indicators the real ND-100/120 panel has, so the emulation matches it.


### Panel / console connector — modelled on the CYD "P1" serial port (decision 2026-11-27, revised)

Reference: ESP32 Cheap Yellow Display (ESP32-2432S028R) `P1`, per
https://github.com/witnessmenow/ESP32-Cheap-Yellow-Display/blob/main/PINS.md — a **4-pin 1.25 mm**
(Molex PicoBlade-style / "JST 1.25") connector: **VIN (5 V), TX, RX, GND**; 3.3 V logic; on the CYD
the TX/RX lines are ESP32 GPIO1/GPIO3, shared with its CH340 USB-serial chip.

**RetroCoreLabs UART connector convention (applies to every card: LOKI, LOKI-CPU, panel, CYD):**
every card uses *exactly* the CYD P1 pinout **seen from the card itself** — no crossover on any board,
no crossover cable. See `CONNECTOR-CONVENTIONS.md` for the shared rule set.

| Pin | Name | Net on any RCL card | Direction (from this card) |
|---|---|---|---|
| 1 | VIN | `UART_5V` (5 V via polyfuse; may be source or sink, see below) | power |
| 2 | TX  | `UART_TX` — this card's UART TX (through 1 kΩ) | out (default) |
| 3 | RX  | `UART_RX` — this card's UART RX (through 1 kΩ) | in (default) |
| 4 | GND | GND | — |

Rules:

- **Straight 1:1 cable, TX meets TX.** Two cards with the identical pinout put TX on TX; the link is
  made by one end **swapping TX/RX in software**. Convention: the *host/master* card (LOKI, LOKI-CPU)
  swaps; the *peripheral* (CYD, panel board) keeps its native mapping. On the CYD this matters because
  its GPIO1/GPIO3 are hard-wired to the CH340 — the CYD side should not swap.
- How to swap: Tang FPGA — any pin can be TX or RX (constraint / RTL parameter / runtime register);
  RP2350 — **PIO UART** on any two pins; ESP32-S3 — UART signals routed through the GPIO matrix
  (`uart_set_pin(…, tx=IOx, rx=IOy)` with the two pins exchanged).
- **1 kΩ series resistors on both lines are mandatory on every card.** Before firmware has decided
  which end swaps, both ends may drive the same line; through 2 × 1 kΩ that is \(3.3\,\text{V} / 2\,\text{k}\Omega \approx 1.6\,\text{mA}\)
  — harmless. They also limit contention with the CYD's CH340 when its USB is plugged in.
- **Power (pin 1):** a card that supplies the link feeds `UART_5V` from its 5 V rail through a ~500 mA
  polyfuse **and a series Schottky** (source-only: pin 1 can never back-feed the card). Two supplying
  cards joined 1:1 then simply diode-OR, whichever rail is higher wins. A CYD draws roughly
  100–250 mA at 5 V (backlight dominated) [estimate — measure].
- **Levels:** 3.3 V both sides. On a 1.8 V host the two lines go through the host-side translators
  (74LVC1T45/2T45) like every other host signal.
- **ESD:** low-capacitance TVS array on TX/RX and on `UART_5V` (user-plugged connector at the crate front).
- **Silkscreen:** "1 5V  2 TX  3 RX  4 GND" next to the connector, pin-1 marker.
- **Host pins:** 2 (UART TX/RX) — already counted in the Tang budget (§11: ≈ 32 of 34).
- Optional 5th function (CYD has none on P1): if a panel RESET/IRQ is wanted later, add it on a
  separate connector rather than breaking P1 compatibility.
- JLC: SMD right-angle 1.25 mm 4-pin PicoBlade-compatible header; verify pin-1 orientation against a
  CYD cable before ordering.
