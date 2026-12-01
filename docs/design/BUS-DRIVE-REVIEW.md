# LOKI rev1 - bus drive review and the changes it needs

Date: 2026-11-30. Applies to `hardware/kicad/rev1` (schematic first; the PCB must be re-placed and
re-routed afterwards - see "Board follow-up").

The ND-100 backplane terminates **both ends** of every control line with 180 Ω to +5 V and 390 Ω to
GND, and every BD line with 220 Ω / 330 Ω (ND "ND-100-BUS termination", 30 June 1988; typed out in
NDInsight `SINTRAN/Devices/BusSignals/ND-100-BUS-TERMINATION.md`). A driver holding one line low
therefore sees a Thevenin source of:

| Line group | Source seen by a driver | Current at 0.5 V | at 0.4 V | at 0 V |
|---|---|---|---|---|
| Control (BAPR, BDRY, BINPUT, BDAP, BREQ, BINT10-13, BERROR ...) | 61.6 Ω to 3.42 V | 47 mA | 49 mA | 56 mA |
| BD0-23 | 66 Ω to 3.0 V | 38 mA | 39 mA | 45 mA |

ND's own level definition (ND-06.016.01, App. F p213/p219): logical "1" (asserted) **0-0.5 V**,
"0" 2.4-5.0 V, normal TTL noise margins assumed, receivers with hysteresis recommended, maximum
load **0.8 mA per slot**.

The rev1 schematic as reviewed could not meet this: 74LVC07A/06A/245A are rated 24 mA at 0.55 V
(VCC = 3 V) and 50 mA absolute per pin.

---

## Changes

| # | Ref | Was | Becomes | Why |
|---|---|---|---|---|
| 1 | Q1-Q5 (new), U12 | U12 74LVC07A driving BAPR, BDRY, BINPUT, BDAP, BREQ | U12 = **74LVC14A** (C6065, same pinout and footprint) driving the gates of 5 × **DMG1012T-7** N-MOSFETs (C20512, drain to the bus line, source to GND), 100 kΩ gate pull-down each (R38-R42, C25803) | 49-56 mA per line; LVC07A cannot |
| 2 | Q6-Q9 (new), U13 | U13 74LVC06A driving BINT10-13 from U16 Q0-Q3 | U16 Q0-Q3 drive 4 × **DMG1012T-7** gates directly; R17-R20 (10 k) are the gate pull-downs; **U13 removed** | as 1 |
| 3 | U4, U5 (U6 removed) | 3 × 74LVC245A (SOIC-20W) driving BD0-23 | 2 × **Nexperia 74LVT16245BDGG,118** (C458772, TSSOP-48): U4 = BD0-15, U5 = BD16-23 (second half disabled, its pins tied to GND) | 38 mA per line; octal parts have one GND pin |
| 4 | U11 gate 5 | spare (input to GND) | **BERROR~** (J1 Cb21) → U11 pin 11 → pin 10 → **GPIO39** (`BERROR_IN`, active high; on GPIO3 until 2026-12-01) | firmware must see bus timeouts during DMA |
| 5 | LED4, R37, J9 | debug LED and 3 debug holes on GPIO3 | **removed**; heartbeat is the Olimex user LED on GPIO25 | GPIO3 was needed for BERROR (now LE_INT) |
| 6 | U14 | 74LVC125A on +3V3 | **SN74AHCT125DR** (C155176) on **5V_BUS**, same pinout; its decoupling capacitor moves to 5V_BUS | R23/R24 and a downstream card's pull-up fed current into +3V3 |
| 7 | R43, R44, C28 (new) | INIDENT/INGRANT with nothing on them | INIDENT: 1 kΩ to 5V_BUS + 100 pF to GND (as the 3207: R5, C27). INGRANT: 1 kΩ to 5V_BUS only | defined level, as ND's 3207 |

Firmware pin map: GPIO3 changes from `NDB_PIN_DBG_LED` to `NDB_PIN_BERROR_IN` (2026-12-01:
`NDB_PIN_BERROR_IN` moved to GPIO39 and `NDB_PIN_LE_INT` to GPIO3, see `BUS-GLUE-LOGIC.md` "Pin swap"). Nothing else in
the firmware's pin use or polarity changes: GPIO low still asserts BAPR/BDRY/BINPUT/BDAP/BREQ (the
74LVC14A inverts, the MOSFET inverts again), and a 1 in the BINT mask still asserts the line.

---

## 1-2. Control lines and BINT: discrete N-MOSFETs

**DMG1012T-7** (Diodes Inc., datasheet DS31783): V(BR)DSS 20 V, ID 0.63 A continuous (25 °C),
IDSS ≤ 100 nA at 20 V, RDS(on) ≤ 0.5 Ω at VGS = 2.5 V (≤ 0.4 Ω at 4.5 V), VGS(th) 0.5-1.0 V,
Ciss 61 pF, Qg 0.74 nC (4.5 V), ESD protected 2 kV, SOT-523, pin 1 G, 2 S, 3 D.

- Gate drive: 74LVC14A VOH ≥ VCC − 0.2 V at 100 µA, i.e. ≥ 3.1 V on a 3.3 V rail: above the
  2.5 V at which RDS(on) is specified.
- Worst-case low level: I = 3.42 V / (61.6 Ω + 0.5 Ω) = 55 mA, VOL ≤ 55 mA × 0.5 Ω = **28 mV**.
  Power 1.5 mW. Each MOSFET has its own source to the ground plane: no shared package GND pin.
- Off states: while the RP2350 boots, R12-R16 (10 k to +3V3) hold the U12 inputs high, so the
  gates are low. With +3V3 absent (card unpowered, or crate on standby) the gate pull-downs hold
  every MOSFET off; a MOSFET cannot back-feed anything and its body diode conducts only below −0.7 V.
- Speed: datasheet typical (4.5 V gate, RG 10 Ω) td(on) 5.1 ns + tr 7.4 ns, td(off) 26.7 ns +
  tf 12.3 ns. Release is therefore about 40 ns typical (no maximum given), against a few ns for
  the 74LVC07A. ND gives no release-time requirement (NOT FOUND in ND-06.016.01, ND-06.015.02,
  ND-06.026); the effect is that the next bus cycle starts that much later.

Rejected: **74F38** (TI SN74F38: VOL ≤ 0.5 V at 64 mA, very good) - TTL inputs (IIL −0.6 mA)
read an open input as high, so the output goes low and the bus line is asserted whenever the
3.3 V side is unpowered or booting; avoiding it needs ~1 k pull-downs on every input, a 5 V logic
domain and 3 packages. ND's own drivers are 7438 / 7407 (3207, ND-120 CPU).

## 3. BD0-23: 74LVT16245

**Nexperia 74LVT16245B** (datasheet Rev. 14, 2024): VCC 2.7-3.6 V, inputs/outputs tolerate 5.5 V
(abs. max. 7 V), IOFF ±100 µA at VCC = 0 V and 0-4.5 V on the pins, power-up 3-state,
VOL ≤ 0.5 V at 32 mA and ≤ 0.55 V at 64 mA (VCC = 3.0 V; typical 0.3 V / 0.4 V), output
abs. max. 128 mA per output (low state), Ptot 500 mW. **IOL recommended: 32 mA continuous, 64 mA
at duty ≤ 50 % and f ≥ 1 kHz.** 8 GND pins for 16 outputs.

- Why not an octal 74LVT245: onsemi's 74LVT245 datasheet gives IGND ±128 mA per ground pin
  (absolute maximum). One GND pin carrying 8 lines × 37.7 mA = 302 mA is over that. TI's
  SN74LVT245B datasheet gives no ground-pin figure at all. The 16-bit part spreads 16 outputs over
  8 GND pins: about 75 mA per pin.
- Low level on a BD line: the line needs 37.9 mA to be held at 0.5 V. Guaranteed: 32 mA at
  0.5 V and 64 mA at 0.55 V, so VOL ≤ 0.55 V is guaranteed and ≤ 0.5 V is not; a straight line
  between the two guaranteed points crosses the bus's load line at **≈ 0.51 V, 37.7 mA**.
  Typical ≈ 0.32 V. ND's own 3207 uses SN74S240 (VOL ≤ 0.55 V at 64 mA, TI SDLS144D) and the ND-120
  CPU 74AS648: the same class of guarantee. Accepted 2026-11-30.
- Package dissipation, all 16 outputs low: 16 × 37.7 mA × 0.51 V ≈ 0.31 W < 0.5 W.
- Firmware rule from the 64 mA duty limit: BD is driven only during LOKI's own cycles; never
  leave `BD_OE_BUS_n` enabled for long (32 mA continuous is the steady-state rating).
- Use the 74LVT16245**B** without H: the bus-hold version (LVTH) adds up to 500 µA overdrive
  current per line, most of ND's 0.8 mA per slot.
- Docs and board agree again: the documents named "74LVT245", the schematic had 74LVC245A.

## 4-5. BERROR~

BERROR~ (Cb21) is active low, wired-OR, terminated like the other control lines (rests at 3.4 V).
LOKI only reads it: J1 Cb21 → 74LVC14A U11 (gate 5, pin 11 → 10) → GPIO39, so `BERROR_IN` is
**active high** like the other `_IN` signals.

What drives it (ND-120 CPU 3202D, chip 3A, sheet 7, and the nd-120 Verilog - see the facts below):
on bus timeout TOUT enables a 74F241; 2Y3 pulls BERROR~ low and 2Y4, fed from the BERROR~ net,
pulls BDRY~ low one gate later. The CPU's own BDRY~ returns through a 50 ns delay line and clears
TOUT, so **BERROR~ is a pulse of about 50 ns that falls before BDRY~** (inferred from the Verilog;
the manuals give no duration). Timeout length in the manuals: 8 µs (ND-06.016.01 p94), 10 µs
(ND-06.015.02 p189), 15 µs (ND-06.015.02 p169, ND-06.026 p155/p165); the ND-120 fires about
19.5-32.6 µs after a stuck cycle starts (refresh watchdog, inferred). Design for 8 µs.

Firmware rules:
- **DMA master:** success = BDRY~ with **no BERROR~ seen during that cycle**. Sample BERROR_IN
  continuously while waiting for BDRY (it falls first and lasts only ~50 ns) and latch it, as the
  3207 does (74LS74 preset by BERROR~ during its own DMA cycle, cleared by software). On BERROR:
  read data are invalid / the write did not happen; abort the transfer, release the bus, report the
  error in the emulated controller's status word; no blind retry.
- The state machine can take it in one instruction with the data and BDRY: `IN PINS, 24` from
  GPIO12 covers GPIO12-31 and wraps to GPIO0-3.
- **IOX slave:** BERROR~ during a cycle addressed to LOKI means LOKI answered too slowly: log it.
  LOKI must answer well inside 8 µs.
- Not known: whether any memory card drives BERROR~ (ND-06.016.01 p215 says "e.g. fatal memory
  error"; no memory-card drawing found).

## 6. OUTIDENT/OUTGRANT: 74AHCT125 on 5V_BUS

The 74LVC125A on +3V3 driving OUTIDENT/OUTGRANT high fed current into +3V3 through R23/R24
(10 k to 5V_BUS) and through the next card's pull-up (the 3207 has 1 k to +5 V on INIDENT:
(5 − 3.3) V / 1 kΩ = 1.7 mA).

**TI SN74AHCT125**: VCC 4.5-5.5 V, VIH 2.0 V / VIL 0.8 V (TTL; the RP2350's 3.3 V /OE drive is
valid), inputs to 5.5 V, IOL/IOH 8 mA (VOL ≤ 0.44 V, VOH ≥ 3.8 V at 8 mA, VCC 4.5 V).

- On **5V_BUS** (ahead of F1), not 5V_LOCAL: 5V_LOCAL sits behind D1's Schottky drop and can fall
  below 4.5 V.
- R1/R2 (4.7 k to GND) hold /OE low, so IDENT and GRANT pass through whenever the backplane +5 V
  is on - also with F1 open, the RP2350 not booted, or the Olimex unplugged. ND warns that an
  empty slot breaks both chains (ND-06.016.01 p75, Fig V.3.1 p137); LOKI only breaks them when the
  crate itself is off.
- Pass-through delay: one AHCT gate (≤ 10 ns class); ND asks for "the smallest possible delay"
  (p126); the 3207 uses one 74S32 gate.

## 7. INIDENT/INGRANT

- INIDENT: 1 kΩ to 5V_BUS + 100 pF to GND, exactly the 3207 (R5, C27; receivers 74LS32/74LS02).
- INGRANT: 1 kΩ to 5V_BUS only. The 3207 has nothing on INGRANT and clocks a 74F112 with it; the
  pull-up only keeps an open input inactive (active low), no capacitor so the edge stays sharp.
- Not terminated on the backplane (1988 sheet). Active low (ND-06.016.01 App. F).

---

## Lines on +5 V standby

BREF, BDRY, BINACK, BMCL, BMEM and BMINH are terminated to **+5 V standby** and sit at 3.4 V while
main +5 V - and therefore LOKI - is off. On LOKI they reach the 74LVC14A inputs U10/U11 (BDRY,
BINACK, BMEM, BMCL) and the BDRY MOSFET. Nexperia rates the 74LVC14A inputs −0.5 to +6.5 V absolute
with no supply condition, but gives no power-off leakage (IOFF) figure; TI removed the Ioff claim
from its SN74LVC14A datasheet. Kept as is (decision 2026-11-30). The guaranteed alternative would
be TI SN74LV14A (Ioff ≤ 5 µA at 0-5.5 V) at the cost of VT+ up to 2.31 V at 3.3 V against ND's
2.4 V minimum high, and tpd ≤ 16 ns.

## Timing notes (ND gives few numbers)

- Setup of BD before the CPU takes it: ND-120 PAL 44401B note "ONLY 15NS SETUP FOR BD BEFORE BIOXE
  ... EIOD FRONT FLANK DELAYED 25NS" → keep BD valid **≥ 40 ns before asserting BDRY~** on an IOX
  read (inferred).
- IOX read order (ND-06.016.01 Fig III.2.5): BIOXE → card BINPUT → CPU BINACK (ND-120: 75 ns
  after BINPUT) → card drives BD and BDRY.
- "Next bus cycle may be initiated as BDRY goes off" (ND-06.016.01 V-4-2). Typical DMA bus
  occupancy 550 ns (ND-06.026 p124).
- Not found: setup/hold specifications, BDRY release time, minimum gap between cycles, per-card
  IDENT/GRANT pass-through delay.

## Board follow-up (not done yet)

- U4-U6 (3 × SOIC-20W) → U4, U5 (2 × TSSOP-48, 0.5 mm pitch): new placement and re-route of the
  BD driver area.
- 9 × SOT-523 MOSFETs near J1, 5 × 100 k, 2 × 1 k, 1 × 100 pF; U13, LED4, R37, J9 removed;
  BERROR route J1 Cb21 → U11 → GPIO39 (GPIO3 until 2026-12-01); U14 and one capacitor move to 5V_BUS.
- The gerbers, placement file and BOM in `hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/`
  describe the board **before** this change until the board is redone.

## Sources

Datasheets (copies used for this review are in the working drafts, not in the repo): Diodes
DMG1012T DS31783; Nexperia 74LVT16245B/74LVTH16245B Rev. 14; onsemi (Fairchild) 74LVT245/74LVTH245
Rev. 1.4.0; TI SN74LVT245B SCES004H; TI SN74AHCT125; TI SN74F38; TI SN74S240 SDLS144D; Nexperia
74LVC14A; TI SN74LVC14A; TI SN74LV14A. ND documents and drawings as cited above
(ND-06.016.01 NORD-100 I/O System 1980; ND-06.015.02 ND-100 Functional Description; ND-06.026
ND-110 Functional Description; ND-120 CPU 3202 rev D; nd-120 Verilog; 3207 readings in
ND-Schematics).
