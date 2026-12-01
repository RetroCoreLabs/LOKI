# LOKI rev1 — the PIO DMA engine

**Status: simulated, not run on hardware, not in the firmware yet.** Written 2026-12-01.

A DMA word on the ND-100 bus must go from bus allocation to BDRY~ inside the CPU's bus timer:
8 µs (ND-06.016.01; 19.5–32.6 µs on the ND-120). The polled backend (`src/bus/nd_bus_gpio.c`) needs
more than 12 µs before it even asserts BDAP~. This engine runs the granted cycle in PIO, with no C
code between the grant and the end of the cycle:

| | Simulated worst case | Allowed |
|---|---|---|
| BMEM~ low (bus allocated) → BDRY~ low | **0.94 µs** | 8 µs |
| of that, LOKI's own part: grant at our slot → BDAP~ low | 0.43–0.56 µs | – |

The rest is the bus control unit's grant delay (60 ns in the model) and memory's answer time (80–320 ns
in the model).

Files:

- `src/bus/nd_bus_dma.pio` — the five PIO programs.
- `test/host/pio_sim.c`, `test/host/pio_sim.h` — a cycle-accurate model of the RP2350 PIO.
- `test/host/test_pio_dma.c` — the board and the bus in picoseconds, and the checks. CTest name
  `host_pio_dma`.

## Who does what

C decides what to move (address, data, direction) and queues it. PIO does the timing. That is the
split of `PIO-BUS-ARBITER.md` §2a, with one difference: there, C runs between the bus edges. For DMA
there is no time for that between the grant and the address, so the whole granted cycle is PIO.

One PIO block reaches only 32 pins (its `GPIOBASE` is 0 or 16) and holds only 32 instructions, so the
engine uses all three blocks:

| Block | `GPIOBASE` | Program | Job | Instructions |
|---|---|---|---|---|
| PIO0 | 0 | `ndb_dma_out` | address, then write data, into the output latches U7–U9 over DBUS | 15 |
| PIO0 | 0 | `ndb_dma_in` | read: capture strobe (U16 → U19 → U1–U3), then U1 and U2 into the RX FIFO | 16 |
| PIO1 | 16 | `ndb_grant` | BREQ~, the freeze at BMEM~, take the grant or pass it on | 20 |
| PIO2 | 16 | `ndb_dma_cycle` | BD drivers (BD_OE_BUS) and the strobes BAPR~, BINPUT~, BDAP~ | 20 |
| PIO2 | 16 | `ndb_berr` | BERROR~ latch for the cycle | 3 |

The blocks signal each other through the IRQ flags of the next block in the ring PIO0 → PIO1 → PIO2
→ PIO0 (`irq next`, new in the RP2350). All state machines run at the system clock, 150 MHz: one
instruction is 6.67 ns.

## One word, step by step

| Step | Who | What | Time |
|---|---|---|---|
| 1 | C | Queues: address and data (`ndb_dma_out`), the two U16 bytes for a read (`ndb_dma_in`), the strobe patterns (`ndb_dma_cycle`), then one word to `ndb_grant` = go | – |
| 2 | `ndb_grant` | Waits until no round is running and no grant is passing, blocks the grant chain, waits 8 cycles, checks BMEM~ again, then BREQ~ low | – |
| 3 | `ndb_grant` | BMEM~ falls: the request is frozen in. INGRANT~ arrives: BREQ~ released, chain stays blocked, cycle started | a few cycles |
| 4 | `ndb_dma_cycle`, `ndb_dma_out` | BINPUT~ low for a write. Address into U7–U9, three bytes | 8 cycles |
| 5 | `ndb_dma_cycle` | BD drivers on; address settles | 8 cycles |
| 6 | `ndb_dma_cycle` | BAPR~ low | 16 cycles |
| 7 | both | BAPR~ released; both wait until their own receiver shows BAPR~ **high on the bus** | driver release 15–60 ns |
| 8 | write: `ndb_dma_out` | Data into U7–U9 (BD goes from address to data with no strobe low) | 8 cycles + set-up |
| 8 | read: `ndb_dma_cycle` | BD drivers off | – |
| 9 | `ndb_dma_cycle` | BDAP~ low | – |
| 10 | memory | BDRY~ low | memory's time |
| 11 | read: `ndb_dma_in` | Capture strobe: U1–U3 take BD at most 65 ns after BDRY~ fell, BDAP~ still low. Then U1 and U2 are read over DBUS | 4 cycles to the strobe |
| 12 | `ndb_dma_cycle` | 9 cycles after BDRY~: all strobes released, 8 cycles later BD drivers off, wait for BDRY~ high, one word to C = done | – |
| 13 | `ndb_grant` | When INGRANT~ is gone: chain passes again | – |

## What the simulation checked

2 200 words (all delays at minimum, at maximum, in the middle, and 1 600 with every delay drawn at
random; synchroniser of 2 and 3 stages; IRQ flags seen 1 and 2 cycles after they are set; 12 words in
a row with and without CPU memory cycles in between). Every word had the right address, direction and
data, and none of the rules below was broken:

| Rule | Worst case seen | Checked against |
|---|---|---|
| Address on BD before BAPR~ falls | 54 ns | ≥ 40 ns |
| Address on BD after BAPR~ fell | 132 ns | ≥ 50 ns (ND: the CPU holds it about 50 ns) |
| BINPUT~ settled before BAPR~ falls | 72 ns | ≥ 20 ns |
| BAPR~ low on the bus | 83–159 ns | – |
| Write data on BD before BDAP~ falls | 55 ns | ≥ 40 ns |
| Write data held until memory's BDRY~ | always | – |
| Read word taken after BDRY~ fell | at most 65 ns | memory must hold it that long |
| BDAP~ still low after the latches took the read word | 44 ns | ≥ 20 ns |
| A byte on DBUS before and after its latch clock | one cycle each | 2 ns set-up, 2 ns hold |
| BD never driven by LOKI and memory together | never | – |
| DBUS never driven by the PIO and a latch, or by two latches | never | – |
| BDRY~ never driven by the master | never | – |

Other cases:

- **The CPU's bus timeout** (memory dead, BERROR~ and BDRY~ for 50 ns after 8 µs): the cycle ends on
  that BDRY~, the BERROR latch is set, everything is released, and the next word is clean.
- **BERROR~ from somebody else's cycle before our grant** is not latched; a 50 ns BERROR~ during our
  cycle is.
- **A round for a card behind LOKI**, started at 467 moments from 250 ns before to 450 ns after our
  request: in every one LOKI either takes the grant (its request was frozen in; it is nearer the CPU)
  or the grant reaches the card behind untouched. Never both, never neither — **provided the grant
  reaches our slot 50 ns or more after BMEM~ falls** (see open points).

The test was checked itself: 12 deliberately broken versions of the programs (no address set-up, BD
left on in a read, chain not blocked in time, latches switched without dead time, and so on) all
fail it.

Two mistakes in the first version of the programs were found this way and are fixed: the two input latches were
switched with one cycle in between (a 74LVC574A may take 8 ns to let go and 1 ns to come on, so both
could be on DBUS for a moment); and a round that began just after BREQ~ went out was treated as not
ours, so a grant meant for LOKI would have been passed on to nobody.

## What the models assume

- Chip delays: maxima from the datasheets as listed in `docs/hardware/CHIP-SELECTION.md`; 1 ns
  minimum for the logic parts. Assumed, no figure in our table: RP2350 clock-to-pad 1–4 ns,
  74LVC574A output disable ≤ 8 ns, 74LVT16245B output disable ≤ 6 ns.
- Strobe drivers (inverter + MOSFET): line low 5–40 ns after the pin, high 15–60 ns after it.
- Memory: read data on BD 10–60 ns after BDAP~ falls, BDRY~ 80–320 ns after BDAP~ falls, BDRY~ and
  the data released 5–60 ns after BDAP~ rises. ND gives 320 ns from address to BDRY~ and little else.
- Memory takes the address at the BAPR~ leading edge and write data at the BDAP~ leading edge.
- The PIO model: every instruction as in the RP2350 datasheet; a pin written in a cycle changes at
  the end of that cycle. Not modelled: clock dividers, autopush/autopull, FIFO joining. The model
  stops with an error on anything it does not model.

## Open points

1. **Not run on hardware.** A simulation proves the programs against these models only.
2. **The IOX/IDENT side must move to PIO first.** The engine owns DBUS, the latch strobes, BD_OE_BUS
   and the strobe pins as PIO pins; a pin has one function at a time, so `nd_bus_gpio.c` cannot go on
   driving the same pins from C. Until the slave side has PIO front-end programs of its own, the two
   cannot run together. PIO0 has one free instruction, so those programs have to share code with
   `ndb_dma_out` / `ndb_dma_in` (a general "load U7–U9" and "read U1–U3").
3. **No firmware driver yet.** It has to: give the pins to the three blocks, load the programs, set
   each state machine's pin groups (they are in the header comments of `nd_bus_dma.pio` and, as code,
   in `pio_setup()` of the test), queue the words, read the result, restart `ndb_berr` before each
   word, and reset the state machines if a granted cycle never ends (no CPU on the bus: nothing
   sends BDRY~).
4. **BMEM~ to INGRANT~: at least 50 ns needed, real value not known.** The chain is blocked about
   40 ns after the last look at BMEM~. If the machine's grant reaches our slot sooner than that after
   BMEM~ falls, a grant for a card behind LOKI can be cut short at the moment LOKI blocks. It cannot
   happen if no DMA card sits behind LOKI in the chain. ND gives no figure for this delay; measure
   it, or read it from the bus control unit's logic. A hardware latch on the chain enable would
   bring the 40 ns down to a few.
5. **Read data hold.** LOKI takes the word up to 65 ns after BDRY~ falls, with BDAP~ still low. That
   memory keeps the data on BD while BDAP~ is low is still not confirmed from an ND source.
6. **Reads take BD0–15 only.** There is no room in PIO0 for the third latch; a DMA word is 16 bits.
7. **The system clock must be 150 MHz.** Every delay is counted in cycles. At another clock the
   counts must be redone.
8. **Slower than ND's own controller.** The 3207 has BAPR~ out 30–40 ns after the grant and BDAP~ at
   about 100 ns; LOKI needs 430–560 ns to BDAP~. Most of it is margin (8 cycles each for set-up) and
   the wait for BAPR~ to be seen high again. There is room to shorten it if a machine needs it.
