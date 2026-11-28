# RetroCoreLabs card connector conventions (decision 2026-11-27)

Applies to every RCL card: LOKI, LOKI-CPU, the control-panel board and anything later.
The goal is that any two cards (or a CYD) can be joined with a stock straight cable.

## 1. UART / console — CYD "P1" pinout, seen from the card itself

Reference: ESP32 Cheap Yellow Display P1
(https://github.com/witnessmenow/ESP32-Cheap-Yellow-Display/blob/main/PINS.md).

| Pin | Name | Meaning on *this* card |
|---|---|---|
| 1 | 5V  | 5 V **out** via ~500 mA polyfuse + series Schottky (source-only, never back-fed) |
| 2 | TX  | this card's UART TX (default), through 1 kΩ |
| 3 | RX  | this card's UART RX (default), through 1 kΩ |
| 4 | GND | ground |

- Connector: 4-pin 1.25 mm Molex PicoBlade or compatible, SMD right-angle (LOKI: Megastar ZX-MX1.25-4PWT,
  LCSC C7430470, on the Molex 53261-0471 footprint; the Molex part, C240847, was out of stock).
- Logic: 3.3 V.
- **Straight 1:1 cable, no crossover anywhere** (not on the board, not in the cable). Two cards with
  this pinout therefore meet TX-to-TX; **one end swaps TX/RX in software**:
  - the *host* card (LOKI, LOKI-CPU) swaps; the *peripheral* (CYD, panel board) keeps its native
    mapping — the CYD's GPIO1/GPIO3 are hard-wired to its CH340, so the CYD must not swap;
  - ESP32-S3: `uart_set_pin(port, tx_io, rx_io, …)` with the two IOs exchanged (GPIO matrix);
  - RP2350: PIO UART on any two pins; Tang FPGA: pin constraint / RTL parameter / register.
- **1 kΩ series resistors on both lines are mandatory on every card.** Until firmware has decided who
  swaps, both ends may drive the same line (also the ESP32 ROM prints on U0TXD at boot); the worst
  case is \(3.3\,\text{V} / 2\,\text{k}\Omega \approx 1.6\,\text{mA}\) — harmless. They also tame
  contention with the CYD's CH340 when its USB is plugged in.
- Pin-1 power: two supplying cards joined 1:1 simply diode-OR; a CYD draws roughly 100–250 mA [estimate].
- ESD: TVS array on TX, RX and 5V (LOKI: USBLC6-2SC6, LCSC C7519).
- Silkscreen next to the connector: `1 5V 2 TX 3 RX 4 GND`, pin-1 mark.

LOKI implementation (Companion sheet): J6, ESP32-S3 IO43 (U0TXD) → R33 1 kΩ → J6.2, IO44 (U0RXD)
← R34 1 kΩ ← J6.3, 5V_LOCAL → F2 (Littelfuse 1206L050/15YR, C315893) → D5 (SS34) → J6.1, U17 TVS.
Default firmware for LOKI talking to a CYD: swap (IO44 = TX, IO43 = RX).

## 2. Qwiic / STEMMA QT (I²C)

| Pin | Signal |
|---|---|
| 1 | GND |
| 2 | 3V3 |
| 3 | SDA |
| 4 | SCL |

- Connector: JST SH 4-pin 1.0 mm, SM04B-SRSS-TB (LCSC C160404). Standard SparkFun/Adafruit pinout —
  no swapping, any Qwiic/STEMMA QT module plugs straight in.
- Pull-ups 4.7 kΩ to the 3V3 that powers the I²C master (LOKI: the ESP32-S3's own 3V3, so the
  bus can never back-power an unpowered ESP).
- LOKI implementation: J7, SDA = ESP32-S3 IO17, SCL = IO18, R35/R36 4.7 kΩ, U18 USBLC6-2SC6.

## 3. Pmod (Digilent 12-pin) — compatibility note

Your FPGA Pmods use the Digilent Pmod Interface Specification: 2×6 pin header, 2.54 mm (100 mil).

| Pin | Top row | Pin | Bottom row |
|---|---|---|---|
| 1 | IO1 | 7  | IO5 |
| 2 | IO2 | 8  | IO6 |
| 3 | IO3 | 9  | IO7 |
| 4 | IO4 | 10 | IO8 |
| 5 | GND | 11 | GND |
| 6 | VCC (3.3 V) | 12 | VCC (3.3 V) |

The signal meaning of IO1–IO8 depends on the Pmod type (SPI type 2/2A, UART type 3/4, I²C type 6,
GPIO type 1). A host connector built to this pinout with GPIO-matrix-capable pins (ESP32-S3) can serve
any type in firmware.

### LOKI rev1: J10 "ESP32 DEBUG" — debug breakout, holes only (DNP, 2026-11-28)

> **Decision 2026-11-28: J10 is a debug breakout, not a Pmod port.** In the crate the C connector is
> at the bottom, and the component side faces right. LOKI's bottom edge therefore points **down**,
> into the bottom support, so a Pmod module plugged into J10 can never be used in the crate. A Pmod
> socket will most likely never be fitted. The holes stay because the 8 spare ESP32-S3 signals + GND/3V3
> are useful for bench debugging (scope probe, Dupont pins). The Pmod pin order is kept only so a Pmod
> *can* be used on the bench. See `LOKI-MECHANICAL.md`.

- **Footprint:** plain 2×6 2.54 mm holes, `Connector_PinHeader_2.54mm:PinHeader_2x06_P2.54mm_Vertical`.
  It sits right of the ESP32-S3 mini, between the ESP and the bus connector: pin 1 at x 150.5, y 142.0,
  and the lowest pad edge is about 6.3 mm from the bottom board edge (outside the 5 mm clear strip). Plated holes only: not assembled,
  excluded from BOM and CPL. Silkscreen reads "ESP32 DEBUG 3V3 ONLY", with a signal name next to every hole.
- **Bench use only:** solder **straight male pins** for a scope probe or Dupont wires.
- **Layout:** odd pins (1, 3 … 11 = IO1 IO2 IO4 IO5 GND 3V3) form the lower row, with square pad 1 at
  the left. Even pins (2, 4 … 12 = IO6 IO9 IO3 IO14 GND 3V3) form the upper row. The table below keeps
  the Pmod numbering (Pmod n = J10 odd pin for 1–6, J10 even pin for 7–12).

| Pmod pin | Signal | Pmod pin | Signal |
|---|---|---|---|
| 1 | ESP IO1 (ADC1) | 7  | ESP IO6 (ADC1) |
| 2 | ESP IO2 (ADC1) | 8  | ESP IO9 (ADC1) |
| 3 | ESP IO4 (ADC1) | 9  | ESP IO3 (strap: do not hold at boot) |
| 4 | ESP IO5 (ADC1) | 10 | ESP IO14 |
| 5 | GND | 11 | GND |
| 6 | ESP_3V3 (S3 mini LDO) | 12 | ESP_3V3 |

- **3.3 V only.** The pins are bare ESP32-S3 GPIOs with no series resistors or ESD parts. Never apply 5 V.
- All 8 signals come from the S3 mini's two pin rows nearest the board edge, so the traces are short.
  Still unused on the S3 mini: IO15, IO16, IO21, IO33–IO38.

## 4. J_LA — logic-analyzer probe header (LOKI J8)

Optional 2×10 2.54 mm header for a Saleae Logic16 on the ND-bus signals the RP2350 cannot see
(BREQ, BINT10–13, OUTIDENT, OUTGRANT, INCONTR, OUTCONTR) plus 7 reference signals.
Pins 1–8 = CH0–7, 9/10 = GND, 11–18 = CH8–15, 19/20 = GND. Full description, Saleae settings,
signal-integrity notes and JLC/hand-solder options: `J_LA-LOGIC-ANALYZER.md`.
