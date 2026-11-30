# J_LA — optional logic-analyzer probe header (LOKI rev1)

Schematic reference **J8** (value "J_LA Logic16 probe (shrouded 2x10)"), Backplane sheet. Board: next
to J1, pin 1 at (181.2, 63.0) mm, between the bus data latches (U4–U6) and J1. Top silkscreen "J_LA"
above the box; pin legend on the bottom silkscreen.

**Connector: shrouded, keyed 2×10 IDC box header** (DIN 41651 style). The plastic shroud with its
centre key slot only accepts a keyed 20-pin IDC ribbon plug the right way round, so a cable or adapter
cannot be fitted reversed or offset by a row. Pin 1 is marked by the triangle on the shroud and on the
silkscreen. The key slot faces the latches (away from J1).

## Purpose

Debug view of the ND-bus (5 V, active-low, open-collector) signals that **the RP2350 never sees**,
plus a few reference signals so a Saleae capture can be lined up with an RP2350 PIO trace.

Everything else on the card is captured by the firmware itself: LOKI firmware gets a *trace mode*
(one spare PIO state machine sampling the GPIOs into a RAM ring buffer via DMA, with trigger, dumped
over USB as sigrok/VCD — based on e.g. gusmanb *LogicAnalyzer* / *sigrok-pico*). A PIO block reads a
32-GPIO window (GPIO 0–31 or 16–47 on the RP2350B); the firmware pin map must keep the traced pins in
one window.

## Pinout (2×10, 2.54 mm, odd/even — standard IDC ribbon numbering)

| Pin | Ch | Signal (bus side) | Pin | Ch | Signal (bus side) |
|---|---|---|---|---|---|
| 1 | CH0 | BREQ (J1 C12) | 2 | CH1 | BINT10 (J1 A15) |
| 3 | CH2 | BINT11 (J1 C15) | 4 | CH3 | BINT12 (J1 A16) |
| 5 | CH4 | BINT13 (J1 C16) | 6 | CH5 | OUTIDENT (J1 C22) |
| 7 | CH6 | OUTGRANT (J1 C23) | 8 | CH7 | INCONTR (J1 A21) |
| 9 | — | **GND** | 10 | — | **GND** |
| 11 | CH8 | OUTCONTR (J1 C21) | 12 | CH9 | BDAP (J1 C18) |
| 13 | CH10 | BDRY (J1 A19) | 14 | CH11 | BINPUT (J1 A18) |
| 15 | CH12 | BIOXE (J1 C19) | 16 | CH13 | BMEM (J1 C20) |
| 17 | CH14 | BMCL (J1 B20) | 18 | CH15 | BAPR (J1 A20) |
| 19 | — | **GND** | 20 | — | **GND** |

Pins 1–8 = CH0–7, 11–18 = CH8–15, so the Logic16 leads go on in order; one GND pair per 8 channels.
With a 20-way ribbon, cable wire *n* = pin *n* (wire 1 = red stripe = pin 1).

**Connecting the Logic16:** recommended is a keyed 20-pin IDC ribbon to a small breakout (2×10 box
header in, 0.1" single-row pins out labelled CH0–15/GND) so the Logic16 lead harness plugs in by
channel. The Logic16's individual 0.1" lead sockets also fit inside the shroud directly, but then the
keying no longer protects you; check pin 1.

- **CH0–CH8 are invisible to the RP2350:** BREQ and BINT10–13 are only driven by LOKI (MOSFETs Q5-Q9, since 2026-11-30), so
  the wired-OR bus level from other cards is never read back. OUTIDENT/OUTGRANT are LOKI's daisy-chain
  outputs (U14). INCONTR→OUTCONTR is a pass-through (R25).
- **CH9–CH15 are also seen by the RP2350** (as `*_IN` after the receivers). Use them to line up the
  two captures in time.
- All are **bus level, active-low**: low = asserted.
- Not included: BD0–BD23. LOKI firmware logs the data when it latches it. For raw traffic between
  other cards, use a backplane extender card (future).

## Saleae Logic16 setup

- Threshold: the **1.8–3.6 V setting** (high ≥ 1.4 V, low ≤ 0.7 V). Do **not** use the 5 V setting:
  it needs ≥ 3.6 V for a high, which a terminated open-collector bus may never reach. (ND's 1988
  "ND-100-BUS termination" sheet confirms it: idle lines rest at 3.4 V (control) and 3.0 V (BD).)
- Inputs tolerate 0–5 V continuously (−0.9…6 V absolute), so the 5 V bus is safe.
- Sample rate: 12.5 MS/s with all 16 channels (80 ns resolution). Fewer channels sample faster
  (up to 100 MS/s with 2 channels).
- Ground: use both GND pins of each group.

## Signal integrity — does the header add noise?

No meaningful effect, unpopulated or with the Logic16 attached:

- **Stub length:** the header sits beside J1. The longest straight-line path from a J1 pin to the
  header is about 50 mm (OUTGRANT); most are 30–40 mm. Propagation delay on FR-4 is about 7 ps/mm, so
  the worst stub is \(50 \times 7 \approx 350\) ps one way. A stub only causes visible reflections when
  that delay is more than about 1/6 of the edge time, i.e. for edges faster than
  \(6 \times 0.35 \approx 2.1\) ns. ND-bus edges are much slower: rising edges come from the
  termination pull-ups (tens of ns), and falling edges are slowed by the heavily loaded backplane.
- **Capacitive load:** about 0.1 pF/mm of trace plus about 1 pF for the header pin, so ≲ 6 pF per
  line. The bus has tens to hundreds of pF of backplane and card load, so this is a small fraction.
  The Logic16 (and any ribbon) adds its own load only while connected: a few pF input capacitance plus
  roughly 1 pF/cm of ribbon. Keep the ribbon short (≤ 15–20 cm) for the same reason.
- **Crosstalk / pickup:** the stubs will be routed over the solid In1 GND plane, with a GND pair every
  8 channels. Unpopulated pads are electrically insignificant.
- Routing rule for the layout: keep J_LA stubs short and direct, branch them off near the J1 pins, and
  route them over the GND plane, not parallel to the latch-enable strobes.

These are estimates (typical FR-4 figures, ND-bus edge rates not yet measured on real hardware). A
quick scope check of BDRY/BDAP edges with and without the Logic16 attached on the first board
confirms them.

## Assembly option — JLCPCB or hand-solder

The part is in the schematic with full ordering data, so either way works:

- Part: CONNFLY **DS1013-20SSiB1-B-0**, 2×10 2.54 mm shrouded straight box header, **LCSC C109406**
  (through-hole). KiCad footprint `Connector_IDC:IDC-Header_2x10_P2.54mm_Vertical` (body 8.9 × 33.1 mm).
  Confirm on the LCSC page that the photo shows the shrouded box header before ordering.
- **Let JLCPCB fit it:** leave J8 selected in the BOM/CPL upload. It is a through-hole part, so it
  needs **Standard PCBA** (not Economic) and adds JLC's THT/hand-solder fee. Only worth it if the
  order is Standard PCBA anyway.
- **Solder it yourself (suggested for a single debug board):** in JLC's BOM step, untick/"do not
  place" J8. The pads and silkscreen are on every board; solder a header (straight or right-angle)
  onto just the board you debug. Alternatively set J8 to DNP in KiCad before exporting the BOM.
- Mechanical: the box header is about 9 mm tall above the board, and the ribbon plug adds more.
  Check it against the neighbouring card slot in the crate. With the cable plugged in, the debug card
  may need an empty slot next to it, or a right-angle box header on that one board.
