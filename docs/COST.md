# What a LOKI rev1 card costs to make

An estimate made on 2026-12-20 for **five boards** from JLCPCB (its smallest order), with JLCPCB
fitting the parts. All sums are US dollars unless a line says otherwise. The board has not been
ordered, so none of this is a quote or an invoice.

| What | 5 boards | Per board |
|---|---|---|
| Bare boards, 99.8 x 98.46 mm, 4 layers | from 2.00 | from 0.40 |
| Assembly and parts, every part fitted by JLCPCB | 139.10 | 27.82 |
| **Boards, assembled** | **about 141** | **about 28** |

Not in that sum, per card:

| What | Cost |
|---|---|
| J2 and J3, the two 1x27 sockets for the Olimex module (C56435451) | Not in the price list used here; they are counted as fitted but not priced |
| Olimex RP2350-PICO2-BB48R module | 13.95 EUR on Olimex's price list (found through a web search on 2026-12-20; check olimex.com) |
| LOLIN S3 Mini companion module | About 5 to 10, depending on the shop (prices seen on 2026-12-20) |

So one finished card, board and both modules, comes to roughly **50 dollars** in a batch of five,
before shipping and tax.

Where the money goes: 16 different extended parts at 3.07 each (49.12), 202 hand-soldered
through-hole joints per board (the DIN 41612 connector, the module sockets and J8), and the parts
themselves, of which the seven 74LVC574A latches are the largest line.

## The sum for five boards

Board: 99.8 x 98.46 mm, 4 layers, 1.6 mm thick.
Order: 5 boards, Economic PCBA, every part in the BOM with an LCSC number fitted.

| Item | USD for 5 boards |
|---|---|
| Setup | 8.18 |
| Stencil | 1.53 |
| Surface-mount joints, 502 per board | 4.02 |
| Through-hole joints by hand, 202 per board, and the labour fee | 20.14 |
| Extended parts, 16 different | 49.12 |
| Parts, 11.22 per board | 56.11 |
| **Assembly and parts, without the bare boards** | **139.10** |
| The same per board | 27.82 |

## Parts

| Part | LCSC | Per board | Unit USD | Kind |
|---|---|---|---|---|
| 74LVC574A | C2677739 | 7 | 0.5164 | extended |
| DIN41612 C 96p male R/A | C53054908 | 1 | 1.6916 | extended |
| 74LVT16245B | C458772 | 2 | 0.5328 | extended |
| DMG1012T | C20512 | 9 | 0.1015 | extended |
| 74LVC14A | C6065 | 3 | 0.2154 | extended |
| 500mA | C315893 | 1 | 0.4510 | extended |
| 74AHCT125 | C155176 | 1 | 0.4000 | extended |
| USBLC6-2SC6 | C7519 | 2 | 0.1781 | extended |
| 10uF 25V | C15850 | 5 | 0.0692 | basic |
| S3 mini socket 2x8 (rows A+B) | C30734 | 2 | 0.1551 | extended |
| 100nF | C14663 | 19 | 0.0141 | basic |
| 22uF 25V | C45783 | 1 | 0.2384 | basic |
| Qwiic (GND/3V3/SDA/SCL) | C160404 | 1 | 0.2264 | extended |
| J_LA Logic16 probe (shrouded 2x10) | C109406 | 1 | 0.1194 | extended |
| 2A hold | C2982282 | 1 | 0.1069 | extended |
| SS34 | C8678 | 3 | 0.0351 | basic |
| 10k | C25804 | 13 | 0.0052 | basic |
| 74LVC1G86 | C52350 | 1 | 0.0653 | extended |
| SMBJ5.0A | C113974 | 1 | 0.0591 | extended |
| UART 5V/TX/RX/GND | C7430470 | 1 | 0.0422 | extended |
| 4.7k | C23162 | 13 | 0.0028 | basic |
| yellow | C2296 | 2 | 0.0147 | basic |
| green | C2297 | 1 | 0.0164 | basic |
| 1k | C21190 | 8 | 0.0020 | basic |
| 100k | C25803 | 5 | 0.0031 | basic |
| 100pF | C14858 | 1 | 0.0087 | basic |
| 470 | C23179 | 2 | 0.0023 | basic |
| 0R | C21189 | 1 | 0.0022 | basic |
| BB48R EXT1 socket 1x27 | C56435451 | 2 | not in the price list | unknown |

Not in the price list, so not in the sum: BB48R EXT1 socket 1x27 (C56435451, 2 per board).

## How the figures were made

- **Fees** are JLCPCB's published Economic PCBA fees, from its help article
  [PCB Assembly Cost: What Does the Price Include?](https://jlcpcb.com/help/article/pcb-assembly-price)
  as last updated 2026-10-22: setup 8.18, stencil 1.53, 0.0016 per surface-mount joint, 0.0164 per
  hand-soldered through-hole joint plus 3.58 labour per order, 3.07 for each different extended
  part.
- **Joints** are counted from the board file: the pads of the parts in the BOM.
- **Part prices** and the basic / preferred / extended flags are from
  [jlcsearch.tscircuit.com](https://jlcsearch.tscircuit.com), a third party's copy of JLCPCB's parts
  list, read on 2026-12-20, at the price step for five boards' worth of each part.
- **Bare boards** are not in JLCPCB's published tables. JLCPCB advertises "from $2.00" for five
  boards of 1 to 4 layers up to 100 x 100 mm
  ([jlcpcb.com/ads/pcb-prototype](https://jlcpcb.com/ads/pcb-prototype)); anything else is priced
  only in its quote form.
- The sum was made with `hardware/kicad/tools/jlcpcb_cost_estimate.py` in the TDV2USB repository (https://github.com/RetroCoreLabs/TDV2USB).

## What is not in it

- Shipping, customs and tax.
- The extra parts JLCPCB adds for small components that can be lost in placement.
- Any change JLCPCB makes when it reviews the order, such as moving it to Standard PCBA.
- Prices move. This is an estimate to plan with, not a quote: the order page has the last word.
