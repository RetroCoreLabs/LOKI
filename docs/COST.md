# What a LOKI rev1 card costs to make

JLCPCB's own quote for **five boards** with the parts fitted, read from its order page on
2026-12-26: the price of the bare boards, every assembly fee and the price of every part.
All sums are US dollars, for five boards unless a column says per board.

> [!NOTE]
> **Five assembled cards: 136.19** (PCB 8.00 + assembly 128.19), which is **27.24 a
> card**, green solder mask, Economic PCBA. The two modules (Olimex RP2350 and LOLIN S3 Mini),
> shipping, customs and tax come on top.

## At a glance

| | 5 boards | Per board |
|---|---:|---:|
| Bare boards, 99.8 x 98.46 mm, 4 layers, 1.6 mm, green | 8.00 | 1.60 |
| Assembly and parts, Economic PCBA | 128.19 | 25.64 |
| **Cards, assembled** | **136.19** | **27.24** |

Build time quoted: PCB 3 days, assembly 3-4 days, no extra charge. All 110 parts of a board are fitted,
the module sockets J2-J5 and the logic analyser header J8 included.

> [!IMPORTANT]
> **Order with a green solder mask.** As with ODIN, another colour moves a 4-layer board to Standard
> PCBA, which costs much more (ODIN: 198.79 against 146.03).

### A finished card

| Per card | USD |
|---|---:|
| Assembled board (above) | 27.24 |
| Olimex RP2350-PICO2-BB48R (plugs into J2/J3) | 13.95 EUR on Olimex's price list (2026-12-20) |
| LOLIN S3 Mini (plugs into J4/J5) | about 5-10, depending on the shop (2026-12-20) |
| **One finished card** | **roughly 50** |

## The bare boards

| PCB | 5 boards |
|---|---:|
| Via covering | 0.00 |
| Special offer (4 layers, green) | 8.00 |
| **PCB price** | **8.00** |

## Assembly: every fee

Economic PCBA, top side, 5 boards.

| Fee | 5 boards | Per board |
|---|---:|---:|
| Setup fee | 8.24 | 1.65 |
| Stencil | 1.55 | 0.31 |
| Panel | 0.00 | 0.00 |
| Large size | 0.00 | 0.00 |
| Components (29 items) | 55.74 | 11.15 |
| Extended components fee | 37.08 | 7.42 |
| SMT assembly | 4.39 | 0.88 |
| Hand-soldering labour fee | 3.61 | 0.72 |
| Manual assembly (through-hole parts) | 16.67 | 3.33 |
| Nitrogen reflow soldering | 0.91 | 0.18 |
| **Economic PCBA price** | **128.19** | **25.64** |

## Parts: every line of the BOM

What JLCPCB charges for each part, most expensive first. *Per board* is how many the board has; *Qty*
is what JLCPCB buys for five boards, including its spares for parts that are easily lost (for example
50 DMG1012T for 45, 7 of F1 for 5). *Unit* is the line's cost divided by that
quantity. Links go to each part's LCSC page.

| Designators | Value | Part | LCSC | Per board | Qty | Type | 5 boards | Per board USD | Unit | Share |
|---|---|---|---|---:|---:|---|---:|---:|---:|---:|
| U1-U3, U7-U9, U16 | 74LVC574A | SN74LVC574ADWR | [C2677739](https://www.lcsc.com/product-detail/C2677739.html) | 7 | 35 | **Extended** | 19.1030 | 3.8206 | 0.5458 | 34 % |
| J1 | DIN 41612 C, 96-pin male R/A | HC-CZ254-3-32-W-12.89-G0-M | [C53054908](https://www.lcsc.com/product-detail/C53054908.html) | 1 | 5 | **Extended** | 8.4880 | 1.6976 | 1.6976 | 15 % |
| U4, U5 | 74LVT16245B | 74LVT16245BDGG,118 | [C458772](https://www.lcsc.com/product-detail/C458772.html) | 2 | 10 | **Extended** | 5.2620 | 1.0524 | 0.5262 | 9 % |
| Q1-Q9 | DMG1012T | DMG1012T-7 | [C20512](https://www.lcsc.com/product-detail/C20512.html) | 9 | 50 | **Extended** | 3.9400 | 0.7880 | 0.0788 | 7 % |
| U10-U12 | 74LVC14A | 74LVC14AD,118 | [C6065](https://www.lcsc.com/product-detail/C6065.html) | 3 | 15 | **Extended** | 2.8455 | 0.5691 | 0.1897 | 5 % |
| U14 | 74AHCT125 | SN74AHCT125DR | [C155176](https://www.lcsc.com/product-detail/C155176.html) | 1 | 5 | **Extended** | 2.2795 | 0.4559 | 0.4559 | 4 % |
| F2 | 500 mA fuse | 1206L050/15YR-A | [C315893](https://www.lcsc.com/product-detail/C315893.html) | 1 | 5 | **Extended** | 2.0180 | 0.4036 | 0.4036 | 4 % |
| U17, U18 | USBLC6-2SC6 | USBLC6-2SC6 | [C7519](https://www.lcsc.com/product-detail/C7519.html) | 2 | 12 | **Extended** | 1.9956 | 0.3991 | 0.1663 | 4 % |
| J2, J3 | Olimex BB48 socket 1x27 | YXY-PM2.54-1X27PIN-DIP-H8.5 | [C56435451](https://www.lcsc.com/product-detail/C56435451.html) | 2 | 10 | **Extended** | 1.9770 | 0.3954 | 0.1977 | 4 % |
| J4, J5 | S3 Mini socket 2x8 | 2.54-2*8P female | [C30734](https://www.lcsc.com/product-detail/C30734.html) | 2 | 10 | **Extended** | 1.5510 | 0.3102 | 0.1551 | 3 % |
| J7 | Qwiic | SM04B-SRSS-TB(LF)(SN) | [C160404](https://www.lcsc.com/product-detail/C160404.html) | 1 | 5 | **Extended** | 1.1360 | 0.2272 | 0.2272 | 2 % |
| F1 | 2 A hold fuse | ASMD1812-200-30V | [C2982282](https://www.lcsc.com/product-detail/C2982282.html) | 1 | 7 | **Extended** | 0.7504 | 0.1501 | 0.1072 | 1 % |
| U19 | 74LVC1G86 | SN74LVC1G86DCKR | [C52350](https://www.lcsc.com/product-detail/C52350.html) | 1 | 9 | **Extended** | 0.6327 | 0.1265 | 0.0703 | 1 % |
| J8 | logic probe header 2x10, shrouded | DS1013-20SSiB1-B-0 | [C109406](https://www.lcsc.com/product-detail/C109406.html) | 1 | 5 | **Extended** | 0.5990 | 0.1198 | 0.1198 | 1 % |
| C3, C4, C6, C26, C27 | 10 µF 25 V | CL21A106KAYNNNE | [C15850](https://www.lcsc.com/product-detail/C15850.html) | 5 | 25 | Basic | 0.5525 | 0.1105 | 0.0221 | 1 % |
| D3 | SMBJ5.0A | SMBJ5.0A | [C113974](https://www.lcsc.com/product-detail/C113974.html) | 1 | 9 | **Extended** | 0.5301 | 0.1060 | 0.0589 | 1 % |
| D1, D4, D5 | SS34 | SS34 | [C8678](https://www.lcsc.com/product-detail/C8678.html) | 3 | 15 | Basic | 0.5160 | 0.1032 | 0.0344 | 1 % |
| C2, C5, C7, C10-C22, C24, C29, C30 | 100 nF | CC0603KRX7R9BB104 | [C14663](https://www.lcsc.com/product-detail/C14663.html) | 19 | 95 | Basic | 0.3990 | 0.0798 | 0.0042 | 1 % |
| C1 | 22 µF 25 V | CL21A226MAQNNNE | [C45783](https://www.lcsc.com/product-detail/C45783.html) | 1 | 5 | Basic | 0.3060 | 0.0612 | 0.0612 | 1 % |
| J6 | UART 5V/TX/RX/GND | ZX-MX1.25-4PWT | [C7430470](https://www.lcsc.com/product-detail/C7430470.html) | 1 | 7 | **Extended** | 0.2968 | 0.0594 | 0.0424 | 1 % |
| LED2, LED3 | yellow | KT-0805Y | [C2296](https://www.lcsc.com/product-detail/C2296.html) | 2 | 10 | Basic | 0.1490 | 0.0298 | 0.0149 | 0 % |
| R1-R9, R21, R22, R35, R36 | 4.7k | 0603WAF4701T5E | [C23162](https://www.lcsc.com/product-detail/C23162.html) | 13 | 65 | Basic | 0.0910 | 0.0182 | 0.0014 | 0 % |
| R11-R20, R23, R24, R46 | 10k | 0603WAF1002T5E | [C25804](https://www.lcsc.com/product-detail/C25804.html) | 13 | 65 | Basic | 0.0910 | 0.0182 | 0.0014 | 0 % |
| LED1 | green | KT-0805G | [C2297](https://www.lcsc.com/product-detail/C2297.html) | 1 | 5 | Basic | 0.0820 | 0.0164 | 0.0164 | 0 % |
| R26-R28, R30, R33, R34, R43, R44 | 1k | 0603WAF1001T5E | [C21190](https://www.lcsc.com/product-detail/C21190.html) | 8 | 40 | Basic | 0.0600 | 0.0120 | 0.0015 | 0 % |
| R38-R42 | 100k | 0603WAF1003T5E | [C25803](https://www.lcsc.com/product-detail/C25803.html) | 5 | 25 | Basic | 0.0375 | 0.0075 | 0.0015 | 0 % |
| C28 | 100 pF | CL10C101JB8NNNC | [C14858](https://www.lcsc.com/product-detail/C14858.html) | 1 | 5 | Basic | 0.0245 | 0.0049 | 0.0049 | 0 % |
| R31, R32 | 470 | 0603WAF4700T5E | [C23179](https://www.lcsc.com/product-detail/C23179.html) | 2 | 10 | Basic | 0.0180 | 0.0036 | 0.0018 | 0 % |
| R25 | 0R | 0603WAF0000T5E | [C21189](https://www.lcsc.com/product-detail/C21189.html) | 1 | 5 | Basic | 0.0070 | 0.0014 | 0.0014 | 0 % |
| **29 lines** | | | | **110** | | | **55.7381** | **11.1476** | | 100 % |

JLCPCB rounds the sum to **55.74** for "Components (29 items)" above.

## Where the money goes

| Part of the price | 5 boards | Share of 136.19 |
|---|---:|---:|
| Parts | 55.74 | 41 % |
| Extended-part fee (20 extended part numbers) | 37.08 | 27 % |
| Through-hole parts fitted by hand: manual assembly 16.67 + hand-soldering labour 3.61 | 20.28 | 15 % |
| Setup, stencil and nitrogen reflow | 10.70 | 8 % |
| Bare boards | 8.00 | 6 % |
| SMT assembly | 4.39 | 3 % |

- **The seven 74LVC574A latches are a third of the parts bill**: 19.10 of 55.74 (0.55 each). With the
  C connector J1 (8.49) and the two 74LVT16245B (5.26) that is 59 % of the parts.
- **Extended parts cost more in fees than in parts**: 16 of the 29 lines are extended, 37.08 in fees.
- **Through-hole parts** (J1, the module sockets J2-J5, J8) are fitted by hand: 20.28 for five boards,
  against 4.39 for placing all the surface-mount parts.
- **Leaving J8 off** (the logic analyser header, only needed on a debug card) saves its part (0.60 for
  five) and some of the hand-soldering; untick it in the BOM step.

> [!WARNING]
> **U4/U5, the 74LVT16245B (C458772), is shared with ODIN** and had only 24 in stock on 2026-12-26.
> Five LOKI and five ODIN boards need 10 each, 20 together. Order both in the same cart soon, or
> pre-order the part in JLCPCB's parts manager.

## The order page

![JLCPCB charge details for LOKI, 5 boards](images/loki-jlcpcb-quote.png)

![JLCPCB BOM step with the price of every part](images/loki-jlcpcb-bom-prices.png)

## Not included

- Shipping, customs and tax.
- The two modules (see "A finished card").
- Prices move. This is JLCPCB's quote on the day, not an invoice: the order page has the last word.

<details markdown="1">
<summary>The estimate made before the quote (2026-12-20)</summary>

Made from JLCPCB's published Economic PCBA fees and a copy of its parts list, before the board was
quoted. It came to 139.10 for assembly and parts; the quote is 128.19.

#### The estimate, line by line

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

#### Parts in the estimate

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

#### How the estimate was made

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

</details>
