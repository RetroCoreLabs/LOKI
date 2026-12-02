# LOKI rev1 — the PIO bus engine

**Status: simulated; compiles into the firmware (option `NDM_BUS_PIO`, default OFF); not run on
hardware.** Written 2026-12-01, IOX/IDENT side and firmware driver added 2026-12-02.

Everything on the ND-100 bus that has to be on time is done by PIO programs. C decides what to do
and queues it. Three kinds of cycle:

| Cycle | What is timed | Simulated worst case | Allowed |
|---|---|---|---|
| DMA (LOKI is bus master) | BMEM~ low (bus allocated) → BDRY~ low | **1.03 µs** | 8 µs |
| | of that, LOKI's own part: grant at our slot → BDAP~ low | 0.53–0.65 µs | – |
| IOX read to one of our registers | BAPR~ low → our BDRY~ low | 2 passes of the bus loop + 0.6 µs | 8 µs |
| IOX write | same | 3 passes + 0.4 µs | 8 µs |
| IDENT for one of our interrupts | same | 3 passes + 0.5 µs (2 if another request waits on that level) | 8 µs |

The 8 µs is the CPU's bus timer (ND-06.016.01; 19.5–32.6 µs on the ND-120). A "pass" is one turn of
the bus loop in `src/bus/nd_busloop.c`. **The DMA cycle does not depend on the loop at all; the IOX
and IDENT answers do** (see "How fast the bus loop must be").

Files:

| File | What |
|---|---|
| `src/bus/nd_bus_engine.pio` | the eight PIO programs |
| `src/bus/nd_bus_pio.c`, `src/bus/nd_bus_pio.h` | the driver: watches the bus, asks the devices, queues words and scripts. No pico-sdk call in it |
| `src/hal/rp2350-card/nd_bus_pio_hw.c`, `nd_bus_pio_hw.h` | the RP2350 half: loads the programs, sets up state machines and pins |
| `test/host/pio_sim.c`, `pio_sim.h` | a cycle-accurate model of the RP2350 PIO |
| `test/host/test_pio_bus.c` | the board and the bus in picoseconds, the real driver on top, and the checks. CTest name `host_pio_bus` |

## Who does what

One PIO block reaches only 32 pins (its `GPIOBASE` is 0 or 16) and holds only 32 instructions, so
the engine uses all three blocks. The blocks signal each other through the IRQ flags of the next or
previous block in the ring PIO0 → PIO1 → PIO2 → PIO0 (`irq next`, `irq prev`: RP2350 only). All
state machines run at the system clock, 150 MHz: one instruction is 6.67 ns.

| Block | `GPIOBASE` | Program | Job | Instructions |
|---|---|---|---|---|
| PIO0 | 0 | `ndb_load` | 24 bits into the output latches U7–U9 over DBUS | 10 |
| PIO0 | 0 | `ndb_dbus` | writes the interrupt latch U16 (interrupt mask, CAPTURE strobe) and reads the input latches U1/U2 into the RX FIFO | 22 |
| PIO1 | 16 | `ndb_grant` | BREQ~, the freeze at BMEM~, take the grant or pass it on | 20 |
| PIO1 | 16 | `ndb_cgate` | lets C's commands through to `ndb_dbus`, but not during our own DMA cycle | 4 |
| PIO1 | 16 | `ndb_ichain` | blocks and opens the IDENT chain, never while a search is on its way | 7 |
| PIO2 | 16 | `ndb_dma_cycle` | BD drivers and strobes of the DMA cycle | 26 |
| PIO2 | 16 | `ndb_berr` | BERROR~ latch for the DMA cycle | 3 |
| PIO2 | 16 | `ndb_exec` | runs a script: the answer to an IOX or IDENT cycle | 1 |

Used: 32, 31 and 30 of 32 instructions.

A **script** is a short list of PIO instructions that C puts into `ndb_exec`'s FIFO; the state
machine executes them one after the other (`out exec`). The scripts wait for the CPU's lines
themselves (BINACK~, BIOXE~ high, BINIDENT~ high), so no C code sits between two edges of an
answer.

### Who may use DBUS when

DBUS (8 wires) is shared by `ndb_load` and `ndb_dbus`. A wrong byte there ends up as a wrong address
on the ND's bus. The rules:

- Inside our own DMA cycle only `ndb_dma_cycle` starts anything on DBUS.
- C's commands reach `ndb_dbus` only through `ndb_cgate`, which holds them back from the moment our
  DMA cycle begins until it is over.
- A command that slipped through just before has raised a BUSY flag by the time `ndb_dma_cycle`
  looks, and the cycle waits for it.
- C loads U7–U9 for an IOX or IDENT answer only inside that CPU cycle, when no grant can come, and
  never while one of its own commands is still running.

## A DMA word, step by step

| Step | Who | What | Time |
|---|---|---|---|
| 1 | C | Queues: address and data (`ndb_load`), the strobe patterns (`ndb_dma_cycle`), then one word to `ndb_grant` = go. May be done in the middle of a CPU cycle to us | – |
| 2 | `ndb_grant` | Waits until no round is running and no grant is passing, blocks the grant chain, waits 8 cycles, checks BMEM~ again, then BREQ~ low | – |
| 3 | `ndb_grant` | BMEM~ falls: the request is frozen in. INGRANT~ arrives: BREQ~ released, chain stays blocked, cycle started | a few cycles |
| 4 | `ndb_dma_cycle` | Marks "our DMA cycle" (C's commands are held from here), arms the BERROR latch, waits for `ndb_dbus` to be idle | 12 cycles |
| 5 | `ndb_dma_cycle`, `ndb_load` | BINPUT~ low for a write. Address into U7–U9, three bytes | 8 cycles |
| 6 | `ndb_dma_cycle` | BD drivers on; address settles | 8 cycles |
| 7 | `ndb_dma_cycle` | BAPR~ low | 16 cycles |
| 8 | `ndb_dma_cycle` | BAPR~ released; waits until its own receiver shows BAPR~ **high on the bus** | driver release 15–60 ns |
| 9 | write: `ndb_load` | Data into U7–U9 (BD goes from address to data with no strobe low) | 8 cycles + set-up |
| 9 | read: `ndb_dma_cycle` | BD drivers off | – |
| 10 | `ndb_dma_cycle` | BDAP~ low | – |
| 11 | memory | BDRY~ low | memory's time |
| 12 | read: `ndb_dbus` | CAPTURE strobe: U1–U3 take BD at most 120 ns after BDRY~ fell, BDAP~ still low. Then U1 and U2 are read over DBUS. The strobe rewrites U16 with the interrupt mask it has | 31 cycles in all |
| 13 | `ndb_dma_cycle` | All strobes released, 8 cycles later BD drivers off, wait for BDRY~ high, one word to C = done | – |
| 14 | `ndb_grant` | When INGRANT~ is gone: chain passes again | – |

## An IOX cycle to us, step by step

The CPU's address is latched by hardware at BAPR~ (U1–U3). C does not have to see BAPR~: it sees
the cycle itself, BIOXE~ low, and the CPU waits there until it is answered.

| Step | Who | What |
|---|---|---|
| 1 | C, pass 1 | Sees BIOXE~ low. One command to `ndb_dbus`: read U1/U2 (the address) |
| 2 | `ndb_dbus` | Reads the two bytes, each with the levels of BAPR~, BIOXE~, BDAP~, BDRY~ at that moment (about 0.2 µs) |
| 3 | C, pass 2 | BIOXE~ was low at both bytes and is low now: the address is this cycle's. Asks the devices (`nd_bus_slave`, as the polled backend does) |
| 4a | read | C reads the device, queues the word for `ndb_load` and the read script: **BINPUT~ low → wait for BINACK~ → word into U7–U9 → BD drivers on → 120 ns → BDRY~ low → wait for BIOXE~ high → BINPUT~ and BDRY~ released → BD drivers off** |
| 4b | write | C has `ndb_dbus` clock U1–U3 again (CAPTURE strobe) and read them: the data word. Pass 3: writes the device and queues the write script: **BDRY~ low → wait for BIOXE~ high → BDRY~ released** |
| 5 | script | Its last instruction raises a flag. C starts nothing new before it has seen that flag |

A cycle for another card: step 3 finds no device for the address, and nothing is driven. While
BIOXE~ stays low C reads the address again every pass: the low it sees may already be the next
cycle, and that one may be ours.

## Interrupts and IDENT, step by step

| Step | Who | What |
|---|---|---|
| 1 | C | A device wants an interrupt. C asks `ndb_ichain` to block the IDENT chain |
| 2 | `ndb_ichain` | Blocks when no search can be on its way: BINIDENT~ high and no BAPR~ for 320 ns. A search follows its BAPR~ by about 100 ns (ND-06.016.01 p129), so one that is coming has been seen |
| 3 | C | Sees the block in place (reads the pin back), one pass later puts the interrupt line on the bus through U16. Block first, line after |
| 4 | CPU | IDENT: level code + BAPR~, then BINIDENT~ down the chain. It stops at our blocked slot |
| 5 | C, pass 1 | Sees BINIDENT~ low with the chain blocked: reads the level code out of U1/U2 |
| 6 | C, pass 2 | Asks the gate (`nd_bus_ident_gate`) and the devices. **Not our level:** opens the chain; the search goes on to the next slot, late but whole. **Ours:** the device gives its ident code and drops its request |
| 7 | C | If no other device waits on that level: writes the new interrupt mask first (line released), one pass |
| 8 | script | **Ident code into U7–U9 → BD drivers on → 120 ns → BDRY~ low → wait for BINIDENT~ high → BDRY~ released → BD drivers off.** No BINPUT~, no BINACK~ |

A search that arrives while the chain is open passes straight through U14; C only watches it go.

## How fast the bus loop must be

Simulated worst case, BAPR~ low → our BDRY~ low (ns), with the driver called every N clock cycles:

| One pass every | IOX read | IOX write | IDENT |
|---|---|---|---|
| 0.05 µs | 897 | 835 | 1004 |
| 0.2 µs | 1164 | 1203 | 1417 |
| 1 µs | 2564 | 2897 | 3104 |
| 2 µs | 4244 | 5897 | 6104 |
| 4 µs | the CPU gives up on every write | | |

These are the worst cases seen, not bounds; the bound is the number of passes in the first table,
with the first pass up to one whole period after the strobe. Three passes and 0.5 µs inside 8 µs
means at most 2.5 µs per pass.

So **a pass of the bus loop has to stay under about 2 µs, and 1 µs leaves margin.** The loop also
ticks every device in each pass; how long a pass really takes on the RP2350 is **not measured**.
`nd_busloop_pass_max_us()` records the longest time between two polls so it can be read on the
board. If a pass is too long, the driver's poll has to get a loop of its own (or run from an
interrupt), with the device ticks elsewhere.

The read data and the ident code are on BD at least 122 ns before BDRY~ (the 3207: about 100 ns),
and BDRY~ is let go at most 107 ns after BIOXE~ or BINIDENT~ goes high. Both are PIO-timed and do
not depend on the loop.

## What the simulation checked

How the test works (the simulator, the board model, where the checks are, the 23 faults put in on
purpose, and what it does not prove): `docs/firmware/07-testing.md` §7.7. The first tests on
hardware, step by step, with the figures to compare: §7.8 of the same file.

Every chip delay is a range (minimum, maximum; see "What the models assume"). A run fixes each
delay: all minimum, all maximum, the middle, or drawn at random. The synchroniser is run with 2 and
3 stages, the IRQ flags seen 1 and 2 cycles after they are set. Everything goes through the real
driver code.

| Test | Runs | What must hold |
|---|---|---|
| DMA words | 2 200 | right address, direction and data; every rule of the next table; two interrupt lines held on the bus stay as they are |
| DMA bursts | 2 × 12 words | the same, back to back and between the CPU's own memory cycles |
| A round for a card behind us | 9 × 467 | at every moment around our request: the grant is taken or passed on, never both, never neither (clean from 40 ns BMEM~-to-grant delay) |
| The CPU's bus timeout in our DMA cycle | 5 cases | cycle ends on the CPU's BDRY~ pulse, error reported, everything released, next word clean; a BERROR~ before our grant does not count, one of 50 ns during our cycle does |
| Everything a slave does | 80 (4 loop speeds × 20) | IOX read and write, a cycle for another card, ours 76 ns after another, interrupt (chain blocked first), IDENT for another level passed on, IDENT for ours answered and the line released, two requests on one level, and all three kinds of cycle while a DMA word waits for its grant |
| A cycle for another card, then our DMA round | 564 | the driver's late look at the latches never disturbs our DMA cycle |
| A latch read put in by hand at every moment around our DMA cycle | 467 | it waits for the cycle, or the cycle for it |
| An interrupt raised around the moment of a search | 423 | exactly one card answers; no search is cut short; the interrupt line never goes low with the chain open |
| A DMA word asked for at every moment of a cycle to us | 966 | the CPU's cycle is answered right, and the DMA word after it |
| The bus loop far too slow (4 µs a pass) | 26 | the CPU gives up; nothing of ours is left on the bus; a write given up on is not done to the device; the next cycle is answered |
| A CPU that never gives BINACK~ | 1 | the hanging answer is taken back within 1.5 µs of the end of the cycle; everything works afterwards |
| A granted DMA cycle that never ends | 1 | given up with an error; everything released; next word clean |

Timing of the DMA cycle over the 2 200 words:

| Rule | Worst case seen | Checked against |
|---|---|---|
| Address on BD before BAPR~ falls | 50 ns | ≥ 40 ns |
| Address on BD after BAPR~ fell | 146 ns | ≥ 50 ns (ND: the CPU holds it about 50 ns) |
| BINPUT~ settled before BAPR~ falls | 72 ns | ≥ 20 ns |
| BAPR~ low on the bus | 83–159 ns | – |
| Write data on BD before BDAP~ falls | 50 ns | ≥ 40 ns |
| Write data held until memory's BDRY~ | always | – |
| Read word taken after BDRY~ fell | at most 119 ns | memory must hold it that long |
| BDAP~ still low after the latches took the read word | 52 ns | ≥ 20 ns |
| A byte on DBUS before and after its latch clock | one cycle each | 2 ns set-up, 2 ns hold |
| BD never driven by two | never | – |
| DBUS never driven by the PIO and a latch, or by two latches | never | – |

The test was checked itself: 23 deliberately broken versions of the programs and of the driver (a
command not held back during our DMA cycle, no quiet time before the chain block, no wait for
BINACK~, the answer queued behind the DMA words, BDRY~ let go early, the BERROR flag ignored, and so
on) all fail it.

Faults the simulation found in the first versions, now fixed:

- The IDENT chain was blocked by C after a look at BINIDENT~. A search that arrived in the few ns
  between the look and the block was cut short for the cards behind us. The block is now made by
  `ndb_ichain`.
- A block that was still waiting when C asked to open the chain landed later, behind C's back, and an
  interrupt line then went low with the chain open. Opening now takes the waiting block back.
- The two input latches were switched with one cycle in between (a 74LVC574A may take 8 ns to let go
  and 1 ns to come on); and a round that began just after BREQ~ went out was treated as not ours.

## What the models assume

- Chip delays: maxima from the datasheets as listed in `docs/hardware/CHIP-SELECTION.md`; 1 ns
  minimum for the logic parts. Assumed, no figure in our table: RP2350 clock-to-pad 1–4 ns,
  74LVC574A output disable ≤ 8 ns, 74LVT16245B output disable ≤ 6 ns.
- Strobe drivers (inverter + MOSFET): line low 5–40 ns after the pin, high 15–60 ns after it.
- Memory: read data on BD 10–60 ns after BDAP~ falls, BDRY~ 80–320 ns after BDAP~ falls, BDRY~ and
  the data released 5–60 ns after BDAP~ rises. ND gives 320 ns from address to BDRY~ and little else.
- Memory takes the address at the BAPR~ leading edge and write data at the BDAP~ leading edge.
- The CPU in an IOX or IDENT cycle: address 40–60 ns before BAPR~ and 25–60 ns after it; BAPR~ low
  60–100 ns (assumed); BIOXE~ 40–80 ns after BAPR~ rises; BINACK~ 50–75 ns after BINPUT~, BD let
  go 20–50 ns after BINPUT~; BIOXE~ or BINIDENT~ high 30–60 ns after BDRY~; BINIDENT~ at our slot
  100–160 ns after BAPR~ falls; at least 76 ns between two cycles.
- The bus control unit starts a DMA round 30–300 ns after BREQ~, never inside a CPU cycle; the
  grant reaches our slot 60 ns after BMEM~ unless a test varies it.
- The PIO model: every instruction as in the RP2350 datasheet; a pin written in a cycle changes at
  the end of that cycle. Not modelled: clock dividers, autopush. The model stops with an error on
  anything it does not model.

## In the firmware

`-DNDM_BUS_PIO=ON` builds the engine in (it needs `NDM_ENABLE_BUSSIM`, and is an alternative to
`NDM_ENABLE_BUSGPIO`; `-DNDM_DMA_VIA_PINS=ON` on top sends the devices' DMA words over the pins).
`nd_bus_pio_hw_init()` loads the programs into PIO0–PIO2 and starts them; the bus loop then calls
`nd_bus_pio_poll()` every pass. The polled backend (`nd_bus_gpio.c`) stays for the slow Tang rig.

Counters (`nd_bus_pio_get_stats()`): IOX and IDENT answered, DMA words, DMA words ended by BERROR~,
DMA cycles that never ended, cycles that were over before their address was read, commands that
never came back, answers taken back.

## Open points

1. **Not run on hardware.** A simulation proves the programs and the driver against these models
   only. The firmware part compiles; no pin has been driven by it. The order of the first tests
   (module alone, Tang rig, board on the bench, a real machine) and what each needs first is in
   `docs/firmware/07-testing.md` §7.8. No console command prints the driver's counters or the
   longest bus-loop pass yet; the first step needs one.
2. **The length of a bus-loop pass is not known.** It must be under about 2 µs (see above). First
   thing to read on the board: `nd_busloop_pass_max_us()`.
3. **BMEM~ to INGRANT~: at least 40–50 ns needed, real value not known.** The chain is blocked about
   40 ns after the last look at BMEM~. If the machine's grant reaches our slot sooner than that after
   BMEM~ falls, a grant for a card behind LOKI can be cut short at the moment LOKI blocks. It cannot
   happen if no DMA card sits behind LOKI in the chain.
4. **BAPR~ to BINIDENT~: `ndb_ichain` is safe up to about 300 ns.** It blocks after 320 ns without
   a BAPR~. If the CPU's search can come later than that after its BAPR~, a search can still be cut
   short. ND says about 100 ns. On a bus with no gap of 320 ns between two BAPR~ the block never
   comes and an interrupt is never raised: a memory cycle is about 550 ns with one BAPR~, so there
   is such a gap in every cycle, but it is not much.
5. **Read data hold.** LOKI takes a DMA read word up to 120 ns after BDRY~ falls, with BDAP~ still
   low. That memory keeps the data on BD while BDAP~ is low is still not confirmed from an ND source.
6. **A search right after another one.** After a search for another level went through our blocked
   slot the chain is open until C has blocked it again (two to three passes). A search for our own
   level inside that time is passed on; our interrupt stays and is found by the next search.
7. **The freeze at BAPR~ is approximated.** ND: a card is flagged only if its interrupt was on the
   bus at the BAPR~ of the search. C does not see BAPR~, so LOKI counts an interrupt as flagged if
   its line is on the bus when the search is seen. It can therefore answer a search that began just
   before its line went low; the chain was blocked before the line, so no other card answers too.
8. **An answer that begins just before the CPU gives up runs to its end.** A script cannot be
   stopped half-way. If C is so slow that the answer starts within about 0.4 µs before the 8 µs run
   out, BD and BDRY~ are driven for up to 0.3 µs after the CPU ended the cycle.
9. **Master clear (BMCL~) is not handled** by this backend, and a slave-side BERROR~ is not counted.
10. **Reads take BD0–15 only.** There is no room in PIO0 for the third latch; an IOX or DMA word is
    16 bits. BD16–23 are driven high (released) in answers.
11. **The system clock must be 150 MHz.** Every delay is counted in cycles. At another clock the
    counts must be redone.
12. **Slower than ND's own controller.** The 3207 has BAPR~ out 30–40 ns after the grant and BDAP~ at
    about 100 ns; LOKI needs 530–650 ns to BDAP~. Most of it is margin (8 cycles each for set-up) and
    the wait for BAPR~ to be seen high again. There is room to shorten it if a machine needs it.
