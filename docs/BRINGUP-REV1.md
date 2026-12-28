# LOKI rev1 — power-up and test checklist for the first board

Do the steps in order. Do not go to the ND crate (step 7) before steps 1–6 pass. Nets and pins are
from the rev1 netlist; the `hwtest` console command is in `src/app/hwtest.c`.

**You need:** a multimeter, a bench supply with current limit (5 V), USB cables (ideally a USB
power meter), a magnifier, a few 1 kΩ resistors, and the Logic16 later.

**Stop and power off if** a fuse opens (F1 2 A on the bus 5 V, F2 500 mA on the UART 5 V), the
current limit trips, anything gets warm, or 5V_BUS shows voltage with only USB connected.

## 0. Look first

- Under the magnifier: U4/U5 (TSSOP-48, 0.5 mm pitch) for solder bridges, Q1–Q9 (SOT-523) seated on
  all three pads, nothing missing or turned against the silkscreen.
- Solder the two 2×8 headers onto the LOLIN S3 mini, pins down. No module plugged in yet.

## 1. Resistance, unpowered, no modules

Measured at J1 (DIN 41612, row A/B/C and pin number):

| Between | Expect | Stop if |
|---|---|---|
| 5V_BUS (A2 / C2 / A31) ↔ GND (A1 / C1 / C32) | rises as the capacitors charge, ends well above 1 kΩ | under ~10 Ω |
| 5V_LOCAL (C1 + pad) ↔ GND | the same | under ~10 Ω |
| +3V3 (J2 pin 1, or R26 at its 3V3 end) ↔ GND | rises, above ~1 kΩ | under ~10 Ω |
| +15 V (A25), −15 V (A27), +12 V (A28), 5V_STBY (A30) ↔ GND **and** ↔ 5V_BUS | **open**: these pins go nowhere on LOKI | anything but open |
| GND pins A1, A11, A24, A32 and the B and C rows ↔ each other | ~0 Ω | open |
| D1 diode test, anode (F1 side) → cathode (5V_LOCAL) | 0.2–0.4 V forward, open in reverse | short, or open both ways |

## 2. Bus 5 V from the bench, no modules

- +5.0 V to J1 A2/C2 (5V_BUS), 0 V to A1/C1 (GND). Current limit 100 mA. Check the polarity twice.
- Expect: under ~15 mA; **LED2 "5V ND BUS" on**, LED1 and LED3 off; 5V_LOCAL (C1) ≈ 4.6–4.8 V
  (bus 5 V less D1); S3 mini supply (J5 D8) 0.2–0.4 V below that (D4); +3V3 = 0 V (the Olimex
  makes it). Nothing warm (U14, U4/U5, D1, D3).

## 3. Olimex module alone, on its USB

- Olimex into J2/J3, USB at the end marked "USB-C THIS END". Flash the default firmware: it drives
  no bus pin and has the companion link off.
- Expect: **LED3 "5V USB" and LED1 "3V3" on**, LED2 off; +3V3 ≈ 3.3 V; 5V_LOCAL ≈ 4.5–4.8 V (through
  the Olimex's own USB-to-VSYS diode); **5V_BUS (J1 A2) near 0 V** — D1 keeps the USB off the
  backplane; USB current roughly 30–80 mA.
- Console: `chip`, `build`, `info` (LASTBOOT clean), `dos` with an SD card in the Olimex slot.

## 4. Bus 5 V and Olimex USB together

- All three LEDs on, the console works as before; the bench current rises by the RP2350's draw.

## 5. Add the S3 mini

- **The text printed on rev1 for the S3 mini is WRONG by half a turn.** Ignore "USB-C THIS END" and the
  "ANTENNA" arrow inside the LOLIN S3 MINI frame. Right: **S3 USB-C towards the ND connector (J1),
  antenna towards the board edge at the Olimex's USB end**, chip side up. Check: the module's EN pin is on
  J4 pin A1, the corner nearest that board edge. Backwards, D4 puts about 4.5 V on EN (3.6 V at most), the
  S3's own 5 V reaches RP2350 GPIO2 through R30 (1 k), and neither reset nor link works.
- Power off (both USB cables out), plug the S3 mini into J4/J5. Bench limit 500 mA (Wi-Fi peaks).
- Expect ESP_3V3 ≈ 3.3 V at J10 pin 11 or 12 (pins 9/10 are GND).
- Back-feed: bench supply and Olimex USB off, **only the S3 mini's USB** in: 5V_LOCAL (C1) and
  5V_BUS stay near 0 V (D4, D1).
- Reset: `hwtest bench` then `hwtest esp` (in a build without the companion link), or with the
  Olimex out, briefly short J2 pin 6 (ESP_RESET_n) to GND — the S3 restarts (R30 1 kΩ makes it safe).
- With the companion link built in (`NDM_ENABLE_LINK=ON`, the S3 running `esp32/loki-esp`): `link` must
  show UP with 0 bad frames; `link reset` must raise "S3 sessions seen" by one, and the link comes back.

## 6. Logic on the bench — `hwtest`

**Bench only: never run the drive tests with the card in a running ND.** On the USB console:

```
advanced on        hwtest is an advanced command
hwtest bench       once per boot: allows the tests that drive the board
hwtest all         loop + ctl, PASS/FAIL
```

| Test | Checks | Bench set-up |
|---|---|---|
| `hwtest pins`, `hwtest watch` | reads the 11 bus inputs (BAPR … BERROR) with J1/J8 pins; `watch` prints changes until a key | 1 kΩ to 5 V on a J1 pin = released, short to GND = asserted (a floating line reads anything) |
| `hwtest loop` | BD path without a meter: U7–U9 → U4/U5 → BD lines → U1–U3, 52 patterns; failures per bit with the J1 pin | Olimex on USB; **1 kΩ to 5 V on J1 A20 (BAPR)** keeps the latch clock quiet (the test warns if not) |
| `hwtest ctl` | BAPR, BDRY, BINPUT, BDAP: GPIO → U12 → MOSFET → line → U10/U11 → GPIO, released and asserted | 1 kΩ to 5 V on J1 A18, A19, A20, C18 |
| `hwtest bd 0x123456 [s]` | holds a value on BD0–23, prints the J1 pin and level of each bit | meter at J1 |
| `hwtest assert BREQ [s]` | holds one control line low (BREQ has no read-back) | pull-up, meter or Logic16 (J8 pin 1) |
| `hwtest int 0xF [s]` | BINT10–13 through U16 and Q6–Q9 | pull-ups, J8 pins 2–5 |
| `hwtest daisy grant\|ident [s]` | blocks one daisy chain: OUT stops following IN | bench 5 V on J1 (U14 runs on 5V_BUS) |

Held drives stop after the given seconds (default 5, at most 30) or at any key. Every test leaves
all pins released to the board's resistors: BD drivers off, control lines released, BINT outputs
off, daisy chains passing.

After `hwtest` passes, continue with the firmware stages in the bring-up ladder of
[PIO-BUS-ENGINE.md](PIO-BUS-ENGINE.md).

## 7. First time in the ND crate — passive

1. **ND powered off.** Component side to the right, the C connector into the bottom backplane
   connector, no empty slot between LOKI and the CPU.
2. Default firmware: LOKI drives nothing.
3. Power on. **The ND must boot exactly as it does without LOKI.** LED2 and LED1 on. A device in a
   slot behind LOKI (further from the CPU) must still work: U14 passes IDENT and GRANT on the bus 5 V.
4. USB into the Olimex while in the crate joins the PC and ND grounds; the first time, use a laptop on
   battery.
5. Then capture-only firmware (read, no drive), then driving — one step of the ladder at a time.
