# LOKI rev1 — the chips, why each was chosen, and the options

Every active part on the LOKI rev1 schematic (`hardware/kicad/rev1`, state of 2026-11-30): what it
does, why this part, the numbers that decided it, and what else could do the job. Passive parts,
connectors and LEDs are not covered.

- The bus drive changes of 2026-11-30 are argued in detail, with sources, in
  [`../design/BUS-DRIVE-REVIEW.md`](../design/BUS-DRIVE-REVIEW.md). This document summarises them.
- **"Datasheet"** after a number means it was read from the maker's datasheet during the review
  (every chip in sections 1–11 was checked on 2026-11-30; the datasheet and revision are named
  above each table);
  everything else is stated as general knowledge of the part family and should be checked before it
  is relied on.
- **In KiCad:** every chip symbol (and the module sockets J2–J5) carries the same figures in hidden fields:
  `Ratings` (the key datasheet limits, with the datasheet revision), `Chip_Doc` (the section here) and a
  corrected `Datasheet` link; J2–J5 also have `Chip_Datasheet` for the RP2350 / ESP32-S3. Open a symbol's
  properties (E) to see them.
- **Stock** is JLCPCB's parts list on the date given, for 5 boards. It moves; the order page decides.
- **Drop-in** = same footprint and pinout, only the part number changes. **Redesign** = schematic and
  board change.

The ND-100 bus facts everything below is measured against:

| What | Value | Source |
|---|---|---|
| Logic levels | "1" (asserted) 0–0.5 V, "0" 2.4–5.0 V, TTL margins, hysteresis recommended, ≤ 0.8 mA input load per slot | ND-06.016.01 App. F p213 |
| Control line, as seen by a driver | 61.6 Ω to 3.42 V → 49 mA at 0.4 V, 56 mA at 0 V | ND bus termination sheet, 1988 |
| BD line, as seen by a driver | 66 Ω to 3.0 V → 38 mA at 0.5 V | same |
| Lines on +5 V standby | BREF, BDRY, BINACK, BMCL, BMEM, BMINH sit at 3.4 V while main +5 V (and LOKI) is off | same |

---

## Summary

| Ref | Function | Part (maker) | LCSC | Package | Supply |
|---|---|---|---|---|---|
| J2, J3 + module | MCU: RP2350B module, plugged into two 1×27 sockets | Olimex RP2350-PICO2-BB48R | (module bought separately) | module | 5 V in, own 3.3 V |
| J4, J5 + module | Wi-Fi companion, plugged into two 2×8 sockets | WEMOS/LOLIN S3 mini (ESP32-S3) | (module bought separately) | module | 5 V in, own 3.3 V |
| U1–U3 | BD0–23 input latches | TI SN74LVC574ADWR | C2677739 | SOIC-20W | +3V3 |
| U7–U9 | BD0–23 output latches | TI SN74LVC574ADWR | C2677739 | SOIC-20W | +3V3 |
| U16 | BINT10–13 interrupt-mask latch | TI SN74LVC574ADWR | C2677739 | SOIC-20W | +3V3 |
| U4, U5 | BD0–23 bus drivers | Nexperia 74LVT16245BDGG,118 | C458772 | TSSOP-48 | +3V3 |
| U10, U11 | Bus receivers (Schmitt inverters) | Nexperia 74LVC14AD,118 | C6065 | SOIC-14 | +3V3 |
| U12 | Gate driver for Q1–Q5 | Nexperia 74LVC14AD,118 | C6065 | SOIC-14 | +3V3 |
| Q1–Q9 | Open-drain drivers: BAPR, BDRY, BINPUT, BDAP, BREQ, BINT10–13 | Diodes DMG1012T-7 | C20512 | SOT-523 | – |
| U19 | Latch clock gate: BAPR_IN XOR CAP_STROBE | Nexperia 74LVC1G86GW,125 | C12513 | SOT-353 | +3V3 |
| U14 | IDENT/GRANT daisy-chain pass-through | TI SN74AHCT125DR | C155176 | SOIC-14 | 5V_BUS |
| U17 | ESD protection, J6 UART | ST USBLC6-2SC6 | C7519 | SOT-23-6 | – |
| U18 | ESD protection, J7 Qwiic | ST USBLC6-2SC6 | C7519 | SOT-23-6 | – |
| D1 | Bus 5 V → 5V_LOCAL, blocks back-feed into the backplane | MDD SS34 | C8678 | SMA | – |
| D4 | 5V_LOCAL → S3 mini VBUS, blocks back-feed from the S3's USB | MDD SS34 | C8678 | SMA | – |
| D5 | 5V_LOCAL → J6 pin 1 (UART 5 V out), blocks back-feed from the cable | MDD SS34 | C8678 | SMA | – |
| D3 | Surge/ESD clamp on 5V_LOCAL | MDD SMBJ5.0A | C113974 | SMB | – |

---

## 1. MCU module — Olimex RP2350-PICO2-BB48R (on J2/J3)

**Does:** runs the ND bus protocol (PIO state machines), the device emulation and the storage.

**Why this one**
- **RP2350B: 48 GPIO.** LOKI uses 42 of them, and the module itself takes 6 (PSRAM CS, SD card ×4,
  user LED). The RP2350A (Pico 2) has 30 GPIO — not enough.
- **PIO** gives cycle-exact bus timing in hardware, which is what the asynchronous ND handshake needs.
- On the module already: 16 MB flash, **8 MB PSRAM**, microSD slot, USB-C, buttons, industrial
  temperature grade.
- **Socketed:** JLCPCB does not have to place an RP2350 and its support parts, and the module can be
  replaced. Two 1×27 2.54 mm sockets (J2/J3, YIXINYING YXY-PM2.54-1X27PIN-DIP-H8.5Y, C56435451).

Datasheet numbers (Raspberry Pi RP2350 datasheet, release 9, §14.9 tables 1680–1684 and appendix C)
and what they mean on LOKI. The module (flash, PSRAM, 3.3 V regulator) is Olimex's; LOKI only sees the
RP2350's pins and the module's 3.3 V output.

| Rating | Value | On LOKI |
|---|---|---|
| IOVDD | 3.63 V abs. max. | the module's own 3.3 V regulator; LOKI's +3V3 logic runs from the same rail, so the RP2350 and the latches/receivers power up together |
| Pin voltage, fault-tolerant (FT) pins, GPIO0–39 | 5.5 V abs. max. **only while IOVDD is 3.3 V**; 3.63 V with IOVDD = 0 ("very little current flows") | no GPIO sees 5 V: every bus line reaches the RP2350 through U10/U11 or the 74LVC574A latches, all on 3.3 V. Matters only for the S3 link when one module is powered and the other is not (R31/R32 470 Ω, R30 1 k in series) |
| Pin voltage, standard pins (GPIO40–47, the ADC pins) | −0.5 to IOVDD + 0.5 V | LOKI uses them only as outputs into 3.3 V logic: OE_INT_n (U16), BAPR/BDRY/BINPUT/BDAP/BREQ_OUT (U12), the two U14 /OE inputs |
| VIH / VIL at IOVDD 3.3 V | ≥ 2.0 V / ≤ 0.8 V; hysteresis ≥ 0.2 V with the Schmitt trigger on | inputs come from push-pull LVC outputs (≥ VCC − 0.2 V / ≤ 0.2 V at light load): wide margin |
| Input leakage | ≤ 1 µA | |
| Output | VOH ≥ 2.62 V, VOL ≤ 0.5 V at the selected drive (2/4/8/12 mA; default 4 mA) | loads are CMOS inputs plus the 10 k pull-ups on the OE/strobe lines (0.33 mA) |
| Total GPIO current | 100 mA sourced and 100 mA sunk, all pins together | far under; the heartbeat LED is the module's own (GPIO25) |
| Internal pull-up / pull-down | 32–86 kΩ / 36–113 kΩ | too weak to hold power-up states on their own: LOKI uses 10 k external pull-ups on every enable |
| ESD | HBM 2 kV (FT pins 4 kV), CDM 500 V | handling only; no GPIO goes to a connector directly |
| Ambient temperature | −40 to 85 °C | |
| Erratum RP2350-E9 (A2 stepping) | "increased leakage current on Bank 0 GPIO when pad input is enabled"; fixed from A3 | a pin held only by the internal pull-down can float up. LOKI's inputs are driven push-pull; DBUS (GPIO12–19) floats between transfers, so firmware must not rely on internal pull-downs there. Check the stepping printed on the module's chip |

**Options**

| Option | For | Against |
|---|---|---|
| Bare RP2350B (QFN-80) on the board, assembled by JLCPCB | Lowest height and cost per board; no sockets | Flash, PSRAM, crystal, 1.1 V regulator, USB and SD to design and route; the project already has `RP2350_80QFN_minimal` footprints |
| Pimoroni PGA2350 (RP2350B + flash + PSRAM on a small PGA module) | Much smaller than the BB48R | Different footprint and pin map; check its PSRAM/flash sizes and availability |
| Raspberry Pi Pico 2 / Pico 2 W | Cheap, everywhere | RP2350A, 30 GPIO — does not fit the 42-pin map |
| FPGA (e.g. the Tang Nano used for the rig) | Bus logic in gates, could absorb all the latches | Different toolchain; the firmware model is built around the RP2350 |

---

## 2. Companion module — WEMOS/LOLIN S3 mini (on J4/J5)

**Does:** Wi-Fi/Bluetooth link and the host-side services; talks to the RP2350 over SPI (plus INT,
reset on GPIO2), has the J6 UART and J7 Qwiic connectors.

**Why this one**
- **ESP32-S3**, the same chip and module as the HDLC gateway project, so firmware and tools carry over.
- Small (34 × 25 mm), USB-C on board, its own 3.3 V regulator, cheap and widely sold.
- **Socketed** on two 2×8 2.54 mm sockets (J4/J5, BOOMELE 2.54-2*8P, C30734): JLCPCB fits the sockets,
  the module is plugged in.

Datasheet numbers (Espressif ESP32-S3 Series Datasheet v2.2, §5.1–5.4) and what they mean on LOKI.
LOKI connects to the S3 mini's pins, so these are the chip's limits; the LOLIN board adds its regulator
and USB.

| Rating | Value | On LOKI |
|---|---|---|
| Supply pins | −0.3 to 3.6 V abs. max., 3.0–3.6 V recommended; supply should deliver ≥ 500 mA | the S3 mini's own regulator from its VBUS (5V_LOCAL through D4, or its USB) |
| Input voltage | VIH ≥ 0.75 × VDD (2.48 V) up to **VDD + 0.3 V (3.6 V)**; VIL ≤ 0.25 × VDD (0.83 V) | **not 5 V tolerant**: nothing from the ND bus reaches the S3. Its inputs come from the RP2350 (3.3 V) and from J6/J7 through U17/U18 and R33/R34 |
| Input current | ≤ 50 nA | |
| Output | VOH ≥ 0.8 × VDD, VOL ≤ 0.1 × VDD (light load); typ. 40 mA source at 2.64 V, 28 mA sink at 0.495 V (drive setting 3) | MISO and INT_FROM_ESP go to the RP2350 through R31/R32 (470 Ω): with the RP2350 unpowered, at most 3.3 V / 470 Ω ≈ 7 mA into its pin |
| Cumulative I/O current | 1 500 mA (abs. max.) | far under |
| Internal pull-up / pull-down | typ. 45 kΩ | EN is driven by RP2350 GPIO2 through R30 (1 k); the S3 mini has its own EN pull-up and capacitor |
| Strapping | GPIO0 and GPIO46 select boot mode at reset (GPIO0 high = normal SPI boot) | keep GPIO0 free of anything that pulls it low at reset |

**Options**

| Option | For | Against |
|---|---|---|
| ESP32-S3-WROOM-1 / MINI-1 module soldered by JLCPCB | No sockets, lower profile, one less hand-assembled part | USB, boot/reset circuit and antenna keep-out to design; JLCPCB stock of the module to check |
| Seeed XIAO ESP32-S3 | Smaller | Fewer pins; castellated, different footprint |
| ESP32-C3 / C6 mini boards | Cheaper; C6 has Wi-Fi 6 | Fewer GPIO, slower; different firmware target from the HDLC gateway |
| No companion | Fewer parts, no 5 V back-feed questions | Loses network/host access |

---

## 3. Latches — 74LVC574A (U1–U3 in, U7–U9 out, U16 interrupt mask)

**Does:**
- **U1–U3:** capture BD0–23 on the rising edge of BAPR_IN (from U10A) and put one byte at a time on
  the shared 8-bit DBUS (GPIO12–19), selected by OE_IN_0..2_n.
- **U7–U9:** are loaded byte by byte from DBUS (LE_OUT_0..2) and hold the 24-bit word that U4/U5
  drive onto BD.
- **U16:** holds the 4-bit BINT10–13 mask (LE_INT); its /OE (OE_INT_n, 10 k pull-up) keeps the outputs
  Hi-Z at power-up, and R17–R20 hold the MOSFET gates low.

**Why this part**
- The whole design moves 24-bit bus words over 8 GPIO lines; edge-triggered octal registers with
  3-state outputs are the textbook way and keep the pin count at 42.
- LVC at 3.3 V: inputs accept 5 V (the BD lines are 5 V TTL levels), outputs at 3.3 V straight into
  the RP2350.
- Flow-through pinout (D on one side, Q on the other) routes cleanly.
- **TI SN74LVC574ADWR** instead of Nexperia 74LVC574AD (C6097) because Nexperia stock was short
  (2026-11-28: 20 of the 35 needed; TI 5 410).

Datasheet numbers (TI SCAS301R) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| Input voltage | −0.5 to 6.5 V abs. max., 0–5.5 V recommended, at any VCC | BD lines rest at 3.0 V and are driven to TTL highs: inside |
| Input leakage II | ±5 µA (VI = 5.5 V or GND, VCC 3.6 V) | U1–U3 load each BD line with ≤ 5 µA, ND allows 0.8 mA per slot |
| Power-off leakage Ioff | ±10 µA (VCC = 0, VI or VO = 5.5 V); "Ioff supports partial power-down" | U1–U3 tolerate bus voltage with LOKI off |
| Output | 24 mA at VOL ≤ 0.55 V / VOH ≥ 2.2 V (VCC 3 V) | Loads are only RP2350 inputs, LVT16245 inputs and the U16 → MOSFET gates with 10 k pull-downs (0.33 mA) |
| Current through VCC or GND | ±100 mA continuous | far above the loads above |
| Timing at 3.3 V | setup 2 ns, hold 2 ns, CLK→Q ≤ 7 ns, OE→Q ≤ 7.5 ns, fmax 150 MHz | The CPU holds the address about 50 ns after BAPR (ND-06.016.01 III-2-8), well over the 2 ns hold plus U10A's delay in the clock path |
| Supply | 1.65–3.6 V operating | +3V3 |

**Options**

| Option | Kind | For / against |
|---|---|---|
| Nexperia 74LVC574AD,118 (C6097), onsemi/Diodes 74LVC574A | Drop-in | Same part from another maker; pick by stock |
| 74LVC374A | Redesign (pinout) | Same function, older non-flow-through pinout |
| 74LVC16374 (16-bit, TSSOP-48) | Redesign | 7 chips → about 4; finer pitch |
| 74LVC573A (transparent latch) | Redesign | Works only if the latch-enable timing is held exactly; edge-triggered is more forgiving |
| 74LVC646 (registered transceiver) | Redesign | Input and output registers and the bus driver in one chip (6–9 chips → 3); drive strength must then meet the bus (see §4) |
| CPLD/FPGA | Redesign | All latches and drivers' logic in one part; bus drive still needs external parts |

---

## 4. BD bus drivers — Nexperia 74LVT16245B (U4 BD0–15, U5 BD16–23)

**Does:** drives BD0–23 from the output latches, direction fixed A→B, enabled by BD_OE_BUS_n
(10 k pull-up = off at power-up).

**Why this part** (datasheet, Nexperia Rev. 14)
- **Strength:** VOL ≤ 0.5 V at 32 mA, ≤ 0.55 V at 64 mA (VCC 3.0 V). A BD line needs 38 mA at
  0.5 V; worst case ≈ 0.51 V, typical ≈ 0.32 V. ND's own 3207 uses 74S240, guaranteed 0.55 V at 64 mA.
- **Ground current:** 8 GND pins for 16 outputs (≈ 75 mA per pin with all lines low). An octal part
  has one GND pin; onsemi's 74LVT245 sheet limits that to ±128 mA, and 8 × 38 mA = 302 mA.
- **5 V safe and off when it should be:** pins tolerate 5.5 V (7 V abs. max.), IOFF ±100 µA at
  VCC = 0, power-up 3-state.
- No bus hold (the B version, not LVTH), so the receive side does not eat into the 0.8 mA per slot.
- **Limit to respect:** 32 mA continuous, 64 mA only at ≤ 50 % duty — BD is driven only during
  LOKI's own cycles.
- Stock 2026-11-30: 2 074 (C458772).

Datasheet numbers (Nexperia 74LVT16245B Rev. 14) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| Supply | 2.7–3.6 V operating | +3V3 |
| Input / output voltage | −0.5 to 7 V abs. max. (outputs in Hi-Z or off) | BD lines rest at 3.0 V, other cards drive them to TTL highs up to 5 V |
| VIH / VIL | ≥ 2.0 V / ≤ 0.8 V | A side is fed by the 74LVC574A latches (3.3 V) |
| Output low | VOL ≤ 0.5 V at 32 mA (typ. 0.3 V), ≤ 0.55 V at 64 mA (typ. 0.4 V), VCC 3.0 V | a BD line needs 38 mA at 0.5 V: worst case ≈ 0.51 V, typical ≈ 0.32 V, inside ND's 0–0.5 V |
| Output current, recommended | IOL 32 mA continuous; 64 mA at ≤ 50 % duty and ≥ 1 kHz; IOH −32 mA (VOH ≥ 2.0 V) | 38 mA only while LOKI drives its own cycle: well under 50 % duty |
| Output current, abs. max. | 128 mA low, −64 mA high per pin | 38 mA per line |
| Ground pins | 8 GND, 4 VCC for 16 outputs | U4 with all 16 lines low: 16 × 38 mA = 608 mA, ≈ 76 mA per GND pin |
| Power | Ptot 500 mW (TSSOP-48) | U4 with all 16 lines low: 16 × 38 mA × 0.51 V ≈ 0.31 W, only for the length of a cycle |
| Power-off leakage | IOFF ±100 µA (VCC = 0, pins 0–4.5 V) | with LOKI off, at most 0.1 mA per BD line against ND's 0.8 mA per slot |
| Power-up | outputs 3-state while VCC ramps | plus /OE pulled up (10 k): no glitch onto BD at power-up |
| Bus hold | none on the 74LVT16245B (the LVTH version has it: 75 µA hold, 500 µA overdrive) | the receive side does not load BD |
| Propagation delay | A→B 1.0–3.3 ns, /OE→B (enable) ≤ 4.5 ns at 3.0–3.6 V | negligible next to the ~40 ns BD set-up ND's CPU needs |

**Options**

| Option | Kind | For / against |
|---|---|---|
| Nexperia 74LVTH16245B (C549074) | Drop-in | Bus hold adds up to 500 µA per line; works, uses most of the 0.8 mA load budget |
| TI SN74LVTH16245A (C44028) | Drop-in | Same family, bus hold, small stock |
| 3 × 74LVT245 (SOIC-20) | Redesign | One GND pin per 8 lines: over onsemi's 128 mA rating (TI gives no figure) |
| 74LVC245A / 74LVC16245 | – | 24 mA at 0.55 V: too weak (this was rev1's original part) |
| 74ABT16245 on 5 V | Redesign | Same 64 mA class; needs a 5 V domain and its /OE must be held off while 3.3 V is still rising |
| 74F244 / 74S240 on 5 V (ND's own choice) | Redesign | 64 mA; 5 V domain, TTL input currents from 3.3 V logic |

---

## 5. Bus receivers — Nexperia 74LVC14A (U10, U11)

**Does:** Schmitt-trigger inverters from the bus (BAPR, BIOXE, BDAP, BDRY, BMEM, BINACK, BMCL,
BINPUT, INGRANT, INIDENT, BERROR) to the RP2350. Inverting, so every `_IN` GPIO is **active high**.
U10A's output also clocks the input latches.

**Why this part**
- **Hysteresis**, which ND recommends for bus inputs (ND-06.016.01 App. F).
- Inputs rated −0.5 to +6.5 V with no supply condition (datasheet, Nexperia), so 5 V bus levels and
  the 3.4 V standby-terminated lines while LOKI is off do not exceed the rating.
- Input leakage ±5 µA (datasheet): nothing against the 0.8 mA per slot.
- Fast (a few ns), so the input latches see BAPR promptly.

Datasheet numbers (Nexperia 74LVC14A Rev. 11, February 2024) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| Supply | 1.65–3.6 V | +3V3 |
| Input voltage | −0.5 to 6.5 V abs. max., 0–5.5 V recommended, no VCC condition | 5 V bus highs and the 3.4 V standby-terminated lines with LOKI off: inside |
| Thresholds at VCC 3.0–3.6 V | VT+ 1.2–2.0 V, VT− 0.8–1.5 V, hysteresis 0.3–1.2 V | ND "0" ≥ 2.4 V is above the highest VT+ (2.0 V); ND "1" ≤ 0.5 V is below the lowest VT− (0.8 V). At least 0.3 V of noise is rejected |
| Input leakage | ±5 µA | against ND's 0.8 mA per slot |
| Power-off leakage | **not specified** | the known gap above |
| Output | VOH ≥ VCC − 0.2 V at 100 µA, ≥ 2.2 V at −24 mA; VOL ≤ 0.2 V at 100 µA, ≤ 0.55 V at 24 mA (VCC 3.0 V) | loads are RP2350 inputs and the latch clock: CMOS |
| Propagation delay | 1.0–6.4 ns (typ. 3.2 ns) at 3.0–3.6 V | BAPR → latch clock within 6.4 ns; the CPU holds the address ~50 ns after BAPR |
| Abs. max. currents | ±50 mA per output, 100 mA through VCC or GND, Ptot 500 mW (SO14) | far under |

**Known gap:** neither Nexperia nor TI (which removed the claim) specifies a power-off leakage (IOFF)
for the 74LVC14A. Accepted 2026-11-30.

**Options**

| Option | Kind | For / against |
|---|---|---|
| TI SN74LVC14ADR (C133541) | Drop-in | Second source, 53 520 in stock |
| TI SN74LV14A (C475503) | Drop-in | IOFF ≤ 5 µA specified; but VT+ up to 2.31 V at 3.3 V against ND's 2.4 V minimum high, and tpd ≤ 16 ns |
| 74LVC1G14 / 2G14 singles | Redesign | Place each receiver at its pin; more parts |
| 74LVC244 / 74LVC245 as receivers | Redesign | No hysteresis, non-inverting |
| TXS0108E / TXB0108 auto-direction translators | – | Not for this bus: their one-shot edge accelerators and weak drive fight the 61 Ω terminations |

---

## 6. Gate driver — Nexperia 74LVC14A (U12)

**Does:** inverts GPIO41–45 (BAPR_OUT … BREQ_OUT) and drives the gates of Q1–Q5.

**Why this part**
- The inversion keeps the firmware polarity of the old 74LVC07 design: GPIO LOW = line asserted;
  during boot the 10 k pull-ups (R12–R16) hold the inputs high, so the gates are low.
- Push-pull 3.3 V output (≥ 3.1 V at light load) is above the 2.5 V at which the MOSFET's
  on-resistance is specified.
- Same pinout and footprint as the 74LVC07A it replaced, and the same part as U10/U11: one BOM line.

Datasheet numbers (Nexperia 74LVC14A Rev. 11; Diodes DMG1012T DS31783) and what they mean here:

| Rating | Value | On LOKI |
|---|---|---|
| Output high | ≥ VCC − 0.2 V at 100 µA (≥ 3.1 V at 3.3 V) | gate load: R38–R42 100 k (33 µA) plus the gate charge; VGS ≥ 3.1 V against the 2.5 V at which RDS(on) ≤ 0.5 Ω is specified, and well under the MOSFET's ±6 V VGS limit |
| Output low | ≤ 0.2 V at 100 µA | below the MOSFET's lowest VGS(th) of 0.5 V: off |
| Input thresholds | VT+ ≤ 2.0 V, VT− ≥ 0.8 V | driven by RP2350 GPIO41–45 (VOH ≥ 2.62 V, VOL ≤ 0.5 V) |
| Propagation delay | ≤ 6.4 ns | plus ~5 + 7 ns MOSFET turn-on |
| Gate charging | DMG1012T Qg 0.74 nC | at the rated 24 mA: 0.74 nC / 24 mA ≈ 31 ns at most; less in practice |

**Options:** 74LVC04A (inverter without hysteresis, also drop-in); drive the gates straight from the
RP2350 (one chip less, but inverted firmware polarity and the boot state then rests on the gate
pull-downs alone).

---

## 7. Open-drain bus drivers — Diodes DMG1012T (Q1–Q9)

**Does:** pulls BAPR, BDRY, BINPUT, BDAP, BREQ (Q1–Q5, gates from U12) and BINT10–13 (Q6–Q9, gates
from U16) low; releases them to the backplane terminations otherwise. BMEM has no driver: only the
CPU's bus control unit drives it, LOKI reads it.

**Why this part** (datasheet DS31783)
- RDS(on) ≤ 0.5 Ω at VGS 2.5 V → **VOL ≤ 28 mV** at the worst-case 55 mA. The requirement is 0.5 V.
- VDSS 20 V, ID 0.63 A continuous, IDSS ≤ 100 nA: nothing flows when off, also with LOKI unpowered.
- Small gate (Ciss 61 pF, Qg 0.74 nC), so a logic gate drives it directly. Typical switching at
  4.5 V/10 Ω: on 5 + 7 ns, off 27 + 12 ns. Release (~40 ns) is slower than the old buffer; ND gives
  no limit.
- No shared ground pin: each MOSFET has its own source to the plane.
- Stock 2026-11-30: 14 350 (C20512).

Datasheet numbers (Diodes DMG1012T, DS31783 Rev. 8-2) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| VDSS | 20 V | drain sees at most the 5 V termination rail |
| VGSS | ±6 V | gate driven 0–3.3 V |
| ID continuous | 0.63 A at 25 °C, 0.45 A at 85 °C; IDM 3 A pulsed | worst case 56 mA (control line pulled to 0 V) |
| PD / RθJA | 0.28 W / 452 °C/W | 55 mA × 55 mA × 0.5 Ω ≈ 1.5 mW → under 1 °C rise |
| VGS(th) | 0.5–1.0 V | gate pull-downs (R38–R42 100 k, R17–R20 10 k) hold it at 0 V: off |
| RDS(on) | ≤ 0.4 Ω at VGS 4.5 V, ≤ 0.5 Ω at 2.5 V, ≤ 0.7 Ω at 1.8 V | at VGS ≥ 3.1 V: VOL ≤ 55 mA × 0.5 Ω ≈ 28 mV, against ND's 0.5 V |
| IDSS (off) | ≤ 100 nA at 20 V | no load on the line when released, also with LOKI unpowered |
| IGSS | ±1 µA | |
| Capacitance | Ciss 61 pF, Coss 9.7 pF, Crss 5.4 pF | Coss adds ~10 pF per bus line |
| Gate charge | Qg 0.74 nC | |
| Switching (4.5 V, 10 Ω test) | td(on) 5.1 ns, tr 7.4 ns, td(off) 26.7 ns, tf 12.3 ns | release ≈ 40 ns, then the line rises through the terminations |
| ESD (gate) | 2 kV HBM | the gates are on-board only |
| Pinout (SOT-523) | 1 G, 2 S, 3 D | matches the footprint used |

**Options**

| Option | Kind | For / against |
|---|---|---|
| DMG1012UW (SOT-323, same die) | Redesign (footprint) | Bigger pads, easier by hand |
| Other SOT-523 logic-level N-MOSFETs (FS1012ET, HXY1012CI, KUU DMG1012T-7) | Drop-in | Second sources; check their RDS(on) at 2.5 V |
| BSS138 / 2N7002 | Drop-in at SOT-23 | Several ohms on-resistance at 3.3 V gate: VOL of a few hundred mV; check the specific datasheet |
| AO3400A-class (tens of mΩ) | Redesign | Very low VOL but Qg several nC: slow edges from a logic gate |
| Dual MOSFET (DMN2004DMK, SOT-26) | Redesign | Half the parts; small stock (133) |
| 74F38 / 7438 open collector on 5 V | Redesign | 64 mA at 0.5 V, but TTL inputs float high = bus asserted whenever the 3.3 V side is off or booting; 5 V domain; 3 chips |
| 74LVC07A / 74LVC06A (rev1 original) | – | 24 mA at 0.55 V: too weak |
| ULN2003LV / TPL7407L low-side arrays | – | Slow (relay drivers) and their clamp diodes go to a supply pin |

---

## 8. Daisy-chain pass-through — TI SN74AHCT125 (U14)

**Does:** passes INIDENT → OUTIDENT and INGRANT → OUTGRANT; the RP2350 breaks the chain (/OE high)
to answer an IDENT or take a DMA grant itself. R1/R2 (4.7 k to GND) hold /OE low = pass.

**Why this part** (datasheet)
- On **5V_BUS**: outputs swing to 5 V, so R23/R24 and a downstream card's 1 k pull-up (the 3207 has
  one) no longer feed current into LOKI's 3.3 V rail.
- TTL inputs (VIH 2.0 V), so the RP2350's 3.3 V /OE signals work.
- Powered from the backplane: the chains pass even with F1 open, the RP2350 not booted or the Olimex
  unplugged. ND: an empty slot breaks both chains.
- VCC 4.5–5.5 V, so it cannot run from 5V_LOCAL (behind D1's drop); IOL/IOH 8 mA, VOL ≤ 0.44 V.
- Same pinout and footprint as the 74LVC125A it replaced. Stock 2026-11-30: 5 259.

Datasheet numbers (TI SN74AHCT125) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| Supply | 4.5–5.5 V operating, 7 V abs. max. | 5V_BUS (backplane +5 V before F1/D1) |
| Input voltage | −0.5 to 7 V abs. max., 0–5.5 V recommended; II ±1 µA, also specified at VCC = 0 | INIDENT/INGRANT from the bus (R43/R44 1 k to 5V_BUS), /OE from the RP2350 at 3.3 V |
| VIH / VIL | ≥ 2.0 V / ≤ 0.8 V (TTL) | the RP2350's 3.3 V /OE drive is a valid high |
| Extra supply current, input at 3.4 V | ΔICC ≤ 1.5 mA per input | a 3.3 V /OE high costs about 1.5 mA from 5V_BUS: negligible |
| Output | VOH ≥ 3.8 V at −8 mA, VOL ≤ 0.44 V at 8 mA (VCC 4.5 V); ±25 mA abs. max. | sinking R23/R24 (10 k, 0.5 mA) plus a downstream 1 k pull-up (5 mA) = 5.5 mA: VOL ≤ 0.44 V, inside ND's 0.5 V |
| Output voltage | −0.5 to VCC + 0.5 V abs. max.; no Ioff | outputs never see more than 5V_BUS; the chip is powered whenever the backplane is |
| Hi-Z leakage | IOZ ±2.5 µA | |
| Supply current | ICC ≤ 20 µA static | |
| Propagation delay | A→Y ≤ 8.5 ns (50 pF), /OE enable ≤ 8 ns, disable ≤ 10 ns | added to the chain once per LOKI card; ND gives no limit, the 3207 uses one S/F gate (~5 ns) |

**Options**

| Option | Kind | For / against |
|---|---|---|
| 74LVC125A on 3.3 V (rev1 original) | – | Up to 1.7 mA back-feed into 3.3 V from a downstream pull-up |
| 74HCT125 on 5 V | Drop-in | Slower, 4 mA |
| SN74LV4T125 (1.6–5.5 V, translating inputs) | Redesign (TSSOP at JLCPCB) | Its outputs in Hi-Z are rated only to 4.6 V: R23/R24 to 5 V exceed that |
| 74AHCT1G125 singles | Redesign | One per chain, placed at J1 |
| Bus switch / relay that conducts unpowered | Redesign | Would keep the chain closed even with the crate's LOKI dead; not needed since U14 runs on backplane power |

---

## 9. ESD protection — ST USBLC6-2SC6 (U17 on J6 UART, U18 on J7 Qwiic)

**Does:** clamps the two signal lines of each cable connector to its supply and ground.

**Why this part:** a two-line TVS array with a rail clamp in SOT-23-6, a JLCPCB stock part, the usual
choice for lines that leave the board on a cable.

Datasheet numbers (ST DS4260 Rev 7) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| ESD | IEC 61000-4-2 level 4: 8 kV contact, 15 kV air | cable plugged in by hand |
| Stand-off VRM / leakage IRM | 5.25 V / ≤ 150 nA | U17's VBUS pin is on UART_5V (5V_LOCAL behind D5, about 4.3–4.6 V); U18's on ESP_3V3: both under 5.25 V |
| Breakdown VBUS–GND | ≥ 6 V at 1 mA | |
| Clamping VCL, I/O to GND | ≤ 12 V at 1 A, ≤ 17 V at 5 A (8/20 µs) | the ESP32-S3 pins are also behind R33/R34 (1 k) on the UART |
| Capacitance I/O–GND | 2.5 typ / 3.5 pF max | negligible at UART and I²C speeds |
| Forward voltage | ≤ 1.1 V at 10 mA | an I/O line is clamped to about VBUS + 1.1 V |

Note: the I/O lines clamp to the VBUS pin, so a signal can never rise above that rail: on U17 the UART
lines are 3.3 V signals against a ~4.5 V rail, on U18 the Qwiic lines against 3.3 V. Both are as intended.

**Options:** TI TPD2E2U06, Nexperia PESD-series dual diodes, Littelfuse SP0502; or series resistors
only (R33/R34 are already in the UART lines).

---

## 10. Power diodes — MDD SS34 (D1, D4, D5) and SMBJ5.0A (D3)

**Does:**
- **D1:** 5V_BUS → F1 → D1 → 5V_LOCAL. When the Olimex is powered from its own USB, nothing flows back
  into the backplane.
- **D4:** 5V_LOCAL → the S3 mini's VBUS (J5 D8). The S3's own USB cannot feed LOKI.
- **D5:** 5V_LOCAL → F2 → D5 → J6 pin 1 (5 V for a UART device). A powered cable cannot feed LOKI.
- **D3:** TVS clamp on 5V_LOCAL against surges and ESD from the backplane.

**Why these parts:** SS34 is a 3 A / 40 V Schottky in SMA, far above the currents here, a JLCPCB
basic-library part. SMBJ5.0A is the standard 5 V-standoff TVS in SMB.

SS34 datasheet numbers (MDD SS32 thru SS3200, Rev 2024A5) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| Reverse voltage VRRM / VDC | 40 V | the highest reverse voltage here is ~5 V |
| Average forward current | 3.0 A | D1 carries the whole card (the 5 V path is sized for 1 A, F1 holds 2 A) |
| Forward voltage | ≤ 0.55 V at 3.0 A (SS32–SS34) | at the card's ≤ 1 A, roughly 0.35–0.45 V from the typical curve: this is why 5V_LOCAL is below 4.5 V at times and U14 runs from 5V_BUS |
| Reverse leakage IR | ≤ 0.5 mA at 40 V, 25 °C; ≤ 5 mA at 125 °C | at the ~5 V seen here far less (typical curve); the back-feed it allows is negligible |
| Surge IFSM | 80 A (8.3 ms half sine) | inrush into C1 and the module capacitors |
| Thermal | RθJA 70 °C/W (5 × 5 mm pads), TJ ≤ 125 °C | D1 at 1 A ≈ 0.4 W → about 28 °C rise |

SMBJ5.0A datasheet numbers (MDD SMBJ5.0(C)A thru SMBJ440(C)A, Rev 2025A7) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| Stand-off VRWM | 5.0 V | 5V_LOCAL is the bus 5 V minus D1, about 4.3–4.6 V: under the stand-off |
| Leakage IR at VRWM | ≤ 800 µA at 5.0 V | at 4.3–4.6 V much less; even 0.8 mA is 4 mW and nothing to the 5 V budget |
| Breakdown VBR | 6.40–7.00 V at 10 mA | starts conducting only above ~6.4 V: a slow over-voltage on the bus is clamped there (F1 then trips) |
| Clamping VC | ≤ 9.2 V at IPP 65.3 A (10/1000 µs) | during a full-rated surge the modules' 5 V inputs see up to ~9 V for microseconds; that is the limit of what a TVS can do |
| Peak pulse power | 600 W (10/1000 µs) | backplane transients and ESD on J1 |
| Steady-state power | 5.0 W at TA 50 °C | |
| Surge IFSM | 100 A (8.3 ms half sine), forward direction | a reversed supply is shorted through D3 until F1 trips |
| Thermal | RθJA 100 °C/W, RθJL 20 °C/W, TJ −65 to 150 °C | |

Note: D3 is on 5V_LOCAL, so U14 on 5V_BUS (ahead of F1 and D1) is not behind it; U14's own limits (7 V abs. max.) apply there.

**Options**

| Option | For / against |
|---|---|
| SS14 / SS24 (1–2 A) | Smaller rating, same footprint class; D1 carries the whole card |
| Ideal-diode / power-mux ICs (e.g. TI LM66100, TPS2116) | No 0.3–0.4 V drop, so 5V_LOCAL stays near 5 V; more parts and a chip to source |
| SMAJ5.0A | Smaller TVS (400 W class) for D3 |

---

## 11. Latch clock gate — Nexperia 74LVC1G86 (U19)

**Does:** makes the clock of the input latches U1–U3: `LATCH_CLK` = `BAPR_IN` XOR `CAP_STROBE`.
With `CAP_STROBE` low (R46 pull-down) it is plain `BAPR_IN`, so the address is captured in hardware
on the BAPR falling edge. Firmware pulses `CAP_STROBE` (U16 bit 5) in the data phase to re-clock the
same latches with the data word. Background and firmware rules:
[`../design/BUS-GLUE-LOGIC.md`](../design/BUS-GLUE-LOGIC.md).

**Why this part**
- U1–U3 were clocked by BAPR only, so the data word could never be read. One gate fixes that without
  a second set of latches and without a GPIO.
- XOR, not OR, as a margin: a pulse on one XOR input always gives one rising edge at the output,
  whether BAPR is asserted or released. BAPR is never active in the data phase, so an OR would also
  work; the XOR costs nothing more and does not depend on that.
- A single gate in a 5-pin package, fast enough to sit in the one time-critical path on the board.

Datasheet numbers (TI SN74LVC1G86, SCES222R; the Nexperia part fitted has the same function and the
standard single-gate pinout, its own sheet could not be downloaded) and what they mean on LOKI:

| Rating | Value | On LOKI |
|---|---|---|
| Supply | 1.65–5.5 V | +3V3 |
| Input voltage | −0.5 to 6.5 V abs. max., 5.5 V tolerant | both inputs are 3.3 V signals (U10 output, U16 output) |
| Power-off leakage Ioff | ±10 µA | – |
| Output | ±24 mA drive, ±50 mA abs. max. | three latch clock inputs |
| Supply current | ≤ 10 µA | – |
| Propagation delay at 3.3 V | 1.3–5 ns at 50 pF (0.6–4 ns at 15 pF) | Address path: U10 ≤ 6.4 ns + U19 ≤ 5 ns + 2 ns latch hold = 13.4 ns after BAPR falls; the CPU holds the address about 25 ns |
| Pinout (5-pin) | 1 A, 2 B, 3 GND, 4 Y, 5 VCC | A and B are interchangeable for an XOR |

Stock 2026-11-30: 3 313 as reported on JLCPCB's part page (C12513, extended part); confirm on the
order page.

**Options**

| Option | Kind | For / against |
|---|---|---|
| TI SN74LVC1G86DCKR | Drop-in (same SC-70-5 footprint) | Second source |
| TI SN74LVC1G86DBVR (C402161, SOT-23-5) | Redesign (footprint) | Bigger, easier by hand; no stock figure shown |
| 74LVC1G32 (OR) | Drop-in | Also works, because BAPR is always released before the data phase; no margin if it ever were not |
| 3 × 74LVC16374 + 74LVC138 + clock mux | Redesign | Address and data in separate registers, data captured on the strobe edge in hardware; about four more packages. See the "not built" section of BUS-GLUE-LOGIC.md |

---

## Not chips, but chosen for the same reasons

- **F1** 2 A PTC (JDT ASMD1812-200-30V) on the bus 5 V, **F2** 500 mA PTC on the J6 5 V output.
- **J1** HCTL HC-CZ254-3-32-W-12.89-G0-M DIN 41612 type C; **J2–J5** module sockets; **J6–J8** — see
  [`README.md`](README.md) and the connector notes in `hardware/kicad/rev1/vector-rev1/`.
