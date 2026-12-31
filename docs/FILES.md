# Board files

Everything to download for LOKI rev 1 in one place: the ND-100 controller card with an Olimex
RP2350-PICO2-BB48R and an ESP32-S3 companion. The board is made and runs with both modules in
it; it has not been in a backplane yet. Why the bus drivers are what they are:
[the bus drive review](BUS-INTERFACE-HW.md).

**[Open the interactive BOM](hardware/loki-rev1-ibom.html)** ·
**[Download the gerbers](../hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/LOKI-gerbers.zip)**

![LOKI rev 1: the card in 3D, with the DIN 41612 backplane connector, the bus latches and the sockets for the two modules](hardware/loki-rev1-3d.png)

[![Interactive BOM of LOKI rev 1: parts list on the left, board front and back on the right](hardware/loki-rev1-ibom.png)](hardware/loki-rev1-ibom.html)

| What | File |
|---|---|
| Interactive BOM: board front and back with every part, track and net. Click a row to light up its parts | [loki-rev1-ibom.html](hardware/loki-rev1-ibom.html) |
| Gerbers and drill files, to upload to JLCPCB | [LOKI-gerbers.zip](../hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/LOKI-gerbers.zip) |
| BOM for JLCPCB assembly | [bom-jlcpcb.csv](../hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/bom-jlcpcb.csv) |
| Placement file for JLCPCB assembly (CPL) | [positions.csv](../hardware/kicad/rev1/vector-rev1/LOKI-manufacturing/positions.csv) |
| KiCad 9 project | [hardware/kicad/rev1](../hardware/kicad/rev1) |

Read with it:

- [Hardware](HARDWARE.md): notes on these files, the checks, the manufacturer's limits and what to
  confirm before ordering; mechanics and routing, orientation in the crate, edge distances, supplies.
- [Cost](COST.md): JLCPCB's quote for five boards (green): PCB 8.00 + PCBA 128.19 = 136.19 USD,
  27.24 USD a board, before the two modules, shipping and tax.
- [The KiCad folders](../hardware/kicad/README.md): how they are laid out.
