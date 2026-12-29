# LOKI rev1 — the PIO bus engine

**Status: simulated; compiles into the firmware (option `NDM_BUS_PIO`, default OFF); not run on
hardware.** Written 2026-12-01, IOX/IDENT side and firmware driver added 2026-12-02.

Everything on the ND-100 bus that has to be on time is done by PIO programs. C decides what to do
and queues it. Four kinds of cycle:

| Cycle | What is timed | Simulated worst case | Allowed |
|---|---|---|---|
| DMA (LOKI is bus master) | BMEM~ low (bus allocated) → BDRY~ low | **1.03 µs** | 8 µs |
| | of that, LOKI's own part: grant at our slot → BDAP~ low | 0.53–0.65 µs | – |
| IOX read to one of our registers | BAPR~ low → our BDRY~ low | **1.84 µs** (2 interrupts) | 8 µs |
| IOX write | same | **2.22 µs** (3 interrupts) | 8 µs |
| IDENT for one of our interrupts | same | **2.41 µs** (3 interrupts; 2 if another request waits on that level) | 8 µs |
| Memory read from LOKI's own RAM | same | **1.69 µs** (2 interrupts) + the RAM's own time, below | 8 µs |
| Memory write to it | same | **2.28 µs** (3 interrupts) + the same after a write just before | 8 µs |

The 8 µs is the CPU's bus timer (ND-06.016.01; 19.5–32.6 µs on the ND-120). The IOX and IDENT
figures count 0.5 µs from an interrupt's cause to the end of the C step it starts: **assumed, not
measured**. Disc work adds nothing to them: no cycle waits for it (see "The interrupts"). The pace of the bus loop in
`src/bus/nd_busloop.c` does not matter to any of them (changed 2026-12-29; before, C looked at the
bus once a pass of that loop).

Files:

| File | What |
|---|---|
| `src/bus/nd_bus_engine.pio` | the eight PIO programs |
| `src/bus/nd_bus_pio.c`, `src/bus/nd_bus_pio.h` | the driver: a state machine moved by interrupts. Asks the devices, queues words and scripts. No pico-sdk call in it |
| `src/hal/rp2350-card/nd_bus_pio_hw.c`, `nd_bus_pio_hw.h` | the RP2350 half: loads the programs, sets up state machines and pins, switches the interrupts on |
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
| PIO0 | 0 | `ndb_dbus` | writes the interrupt latch U16 (interrupt mask, CAPTURE strobe) and reads the input latches U1–U3 into the RX FIFO | 22 |
| PIO1 | 16 | `ndb_grant` | BREQ~, the freeze at BMEM~, take the grant or pass it on | 20 |
| PIO1 | 16 | `ndb_cgate` | lets C's commands through to `ndb_dbus`, but not during our own DMA cycle | 4 |
| PIO1 | 16 | `ndb_ichain` | blocks and opens the IDENT chain, only at a BAPR~ falling edge; notes the bus lines (BMEM~, BINPUT~) at that edge for C | 8 |
| PIO2 | 16 | `ndb_dma_cycle` | BD drivers and strobes of the DMA cycle | 26 |
| PIO2 | 16 | `ndb_berr` | BERROR~ latch for the DMA cycle | 3 |
| PIO2 | 16 | `ndb_exec` | runs a script: the answer to an IOX or IDENT cycle | 1 |

Used: 32, 32 and 30 of 32 instructions.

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
| 12 | read: `ndb_dbus` | CAPTURE strobe: U1–U3 take BD at most 120 ns after BDRY~ fell, BDAP~ still low. Then U1–U3 are read over DBUS (C ignores U3). The strobe rewrites U16 with the interrupt mask it has | 31 cycles in all |
| 13 | `ndb_dma_cycle` | All strobes released, 8 cycles later BD drivers off, wait for BDRY~ high, one word to C = done | – |
| 14 | `ndb_grant` | When INGRANT~ is gone: chain passes again | – |

## An IOX cycle to us, step by step

The CPU's address is latched by hardware at BAPR~ (U1–U3). C does not have to see BAPR~: it is
called by the cycle itself, BIOXE~ low, and the CPU waits there until it is answered.

| Step | Who | What | C state after it |
|---|---|---|---|
| 1 | C, interrupt: BIOXE~ fell | One command to `ndb_dbus`: read U1/U2 (the address) | `SL_IOX_ADDR` |
| 2 | `ndb_dbus` | Reads the two bytes, each with the levels of BAPR~, BIOXE~, BDAP~, BDRY~ at that moment (about 0.2 µs), and interrupts | |
| 3 | C, interrupt: address there | BIOXE~ was low at both bytes, is low now and has not fallen again since step 1: the address is this cycle's. Asks which device it is for (`nd_bus_slave`, as the polled backend does) | |
| 4a | read | C reads the device, queues the word for `ndb_load` and the read script: **BINPUT~ low → wait for BINACK~ → word into U7–U9 → BD drivers on → 120 ns → BDRY~ low → wait for BIOXE~ high → BINPUT~ and BDRY~ released → BD drivers off** | `SL_IOX_ANSWER` |
| 4b | write | C has `ndb_dbus` clock U1–U3 again (CAPTURE strobe) and read them: the data word | `SL_IOX_DATA` |
| | C, interrupt: data there | Gives the word to the device and queues the write script: **BDRY~ low → wait for BIOXE~ high → BDRY~ released** | `SL_IOX_ANSWER` |
| 5 | script | Its last instruction raises a flag, and that interrupts. C starts nothing new before it | `SL_IDLE` |

A cycle for another card: step 3 finds no device for the address, nothing is driven, and C is done
with it. The next cycle announces itself: the pad latches every fall of BIOXE~, also while C is busy
with the one before.

## A memory cycle to LOKI's own RAM, step by step

Only when the configuration has a `memory` line (`docs/CONFIGURATION.md`). Diagrams:
`docs/BUS-SCENARIOS.md` §8a.

| Step | Who | What | C state after it |
|---|---|---|---|
| 0 | `ndb_ichain` | At BAPR~ low: notes all bus lines in a register C can read any time. BMEM~ and BINPUT~ may be gone before C looks | |
| 1 | C, interrupt: BDAP~ fell | The note says memory cycle, and it is not our own DMA cycle: one command to read U1–U3 | `SL_MEM_ADDR` |
| 2 | C, interrupt: address there | BDAP~ is still low and has not fallen again: the address is this cycle's. Not in our range: done, nothing driven | |
| 3a | read | The word from the RAM, and the read script: **word into U7–U9 → BD drivers on → 120 ns → BDRY~ low → wait for BDAP~ high → released** | `SL_MEM_ANSWER` |
| 3b | write | U1–U3 clocked again and read: the data word | `SL_MEM_DATA` |
| | C, interrupt: data there | The write script: **BDRY~ low → wait for BDAP~ high → released**. Then the word is stored, in the same interrupt | `SL_MEM_ANSWER` |

**The RAM's own time.** The words are in the module's PSRAM, which shares one memory bus with the flash
and is used by core 0 too (block cache, log, ndfs). Measured on the first rev1 board (console
`memcard test`, 2026-12-29, without a real bus), the longest of 200,000 random words:

| | Nobody else | Core 0's kind of copying at the same time |
|---|---|---|
| read | 1.13 µs | 2.25 µs |
| write | 0.85 µs | 2.18 µs |
| write and right after it a read | 1.95 µs | 4.22 µs |
| read of a word with one bad bit | 1.28 µs | not measured |

So the slowest read, one that comes while the word before is still being stored, takes about
1.7 + 4.2 = 5.9 µs of the 8, with the assumed 0.5 µs an interrupt. On top can come a word that core 0
moves to or from the same RAM for a disc at that moment, one per access; that wait is not measured.
Three things keep it there:

- The RAM is read and written past the XIP cache. Through the cache a read took up to 2.7 µs with
  nobody else on it.
- The RAM has a lock of its own between the cores (`nd_ram_lock`), held for one word. A memory cycle
  never waits for the lock the controllers' work uses.
- A bad bit is looked up in a table (`nd_memcard.c`). The search it replaces took 10 µs.

**Never let a DMA channel copy long blocks to or from PSRAM.** With 1024 words at a time a read waited
12.8 µs. Nothing in the firmware does it; the processor's own copies are what is measured above.

**The price of having RAM.** With it on, every memory cycle on the bus interrupts core 1, also those for
other cards and our own DMA words. How much of core 1 that takes in a real machine is not measured.

**Nobody answers while the flash is written** (`config save`, a firmware update): PSRAM and flash share
the memory bus, and core 1 is stopped. An ND-100 that is running then gets no answer from LOKI's RAM;
`config save` and the debug settings therefore refuse while the RAM is in use (`docs/CONFIGURATION.md`).

## The interrupts

The C state machine (`slave_state` in `nd_bus_pio.c`) takes one step per interrupt, and each
interrupt is the end of a step of a PIO state machine or of the CPU:

| Cause | From | Wakes C in |
|---|---|---|
| BIOXE~, BINIDENT~, BMCL~ fell; BDAP~ too if LOKI has RAM | the pads' edge latches | `SL_IDLE`; BMCL~ in any state |
| `ndb_dbus` delivered: address, data, or "mask is in U16" | PIO0, RX FIFO not empty | `SL_IOX_ADDR`, `SL_IOX_DATA`, `SL_IDENT_ADDR`, `SL_IDENT_MASK`, `SL_MEM_ADDR`, `SL_MEM_DATA`; the data word of our own DMA read |
| `ndb_exec` ran an answer script to its end | PIO2, flag 3 | `SL_IOX_ANSWER`, `SL_IDENT_ANSWER`, `SL_MEM_ANSWER` |
| `ndb_dma_cycle` ended | PIO2, RX FIFO not empty | our own DMA word |

All on core 1, all on priority 0. That is above everything FreeRTOS can hold back
(`configMAX_SYSCALL_INTERRUPT_PRIORITY`), so the handler calls nothing of FreeRTOS.

**A device has two sides** (NDDeviceCore, `nd_bus_hal.h`):

- **Bus side, in the interrupt:** register reads and writes, IDENT, the DMA words and master clear. It
  never waits. A write that starts a command only notes it.
- **Disc side, in the disc task on core 0:** `nd_devices_tick_step()` and the completions. It carries the commands
  out, and only this side asks for SD card accesses, DMA and characters.

The interrupt can come at any point of the disc side's work, and runs at the same time as it. What both
change is guarded by one lock between the cores (`src/bus/nd_dev_lock.c`): the disc side holds it for a
few stores, never for a piece of work, and stands back while the bus side wants it.

**One DMA engine for all controllers.** A controller queues one request at a time, with its own buffer.
The interrupt that ends a word starts the next one (`dma_word`), so a transfer goes on while the disc side
is busy. The end of the request is told to the controller by the disc side. Words for LOKI's own memory
do not go over the bus (`nd_dma_local`, NDDeviceCore).

**The SD card** is a third task's, also on core 0; it and the disc task wake each other with task
notifications. The bus side wakes the disc task with an interrupt (`src/bus/nd_busloop.c`: an alarm of
TIMER1 that never runs, forced by core 1). Core 1 calls nothing of FreeRTOS for it: a task notification
from there took up to 53 µs on the board (2026-12-29).

**The bus task still calls `nd_bus_pio_poll()` every pass**, for what no interrupt tells: a command, a
script or a DMA cycle that did *not* end in time, a new wish for the interrupt lines, the bus having
gone quiet. It never begins or answers a cycle, so a missing interrupt shows up in the tests as an
unanswered cycle.

## Interrupts and IDENT, step by step

| Step | Who | What |
|---|---|---|
| 1 | C | A device wants an interrupt. C tells `ndb_ichain` it wants the IDENT chain blocked (one word: "want blocked") |
| 2 | `ndb_ichain` | Applies the wish at the next BAPR~ falling edge and holds it until the one after. The chain never changes in between, so never while a search passes, however long the bus takes between BAPR~ and the search. A wish that comes after an edge waits for the next edge. Refresh cycles carry no BAPR~ and change nothing |
| 3 | C | In the same step, without reading the pin back, puts the interrupt line on the bus through U16. The wish is in `ndb_ichain` before the line is out, so any search the line causes finds the block at its own BAPR~ edge |
| 4 | CPU | IDENT: level code + BAPR~, then BINIDENT~ down the chain. It stops at our blocked slot |
| 5 | C, interrupt: BINIDENT~ fell | The chain is blocked, so the search stopped at us: reads the level code out of U1/U2 |
| 6 | C, interrupt: level code there | Asks the gate (`nd_bus_ident_gate`) and the devices. **Not our level:** opens the chain; the search goes on to the next slot, late but whole. **Ours:** the device gives its ident code and drops its request |
| 7 | C | If no other device waits on that level: writes the new interrupt mask first (line released); its end interrupts |
| 8 | script | **Ident code into U7–U9 → BD drivers on → 120 ns → BDRY~ low → wait for BINIDENT~ high → BDRY~ released → BD drivers off.** No BINPUT~, no BINACK~ |

A search that arrives while the chain is open passes straight through U14; C only watches it go.

Opening follows the same rule as blocking: C says "want open" and the chain opens at the next
BAPR~ edge. The one exception is step 6, a search that stopped at our blocked slot and is not
ours: C opens the chain at once (`chain_open_now`: the state machine stopped, its wish dropped, the
pin set open), and the search goes on to the next slot, late but whole.

Why the edge: this is how ND's own cards do it. The interrupt status is frozen at BAPR~ and a card
is flagged only if it had an interrupt on the searched level with the status set at BAPR~
(ND-06.016.01 p IV-2-9); STOPIDENT, which holds BOUTIDENT~ high, is the AND of "interrupt on the
level" and "interrupt status at BAPR~" (p IV-2-10). The 3207 bus interface does it with a 74LS273
(13A) clocked on the leading (falling) edge of BAPR~, which latches its interrupt status for IDENT
(the 3207 readings in NDInsight, `SINTRAN/Devices/BusSignals/3207-BUS-INTERFACE.md`). The earlier
rule (block after 320 ns with BINIDENT~ high and no BAPR~) blocked in the gap between BAPR~ and the
search whenever the search came more than 320 ns after BAPR~, and on a bus with no such quiet gap
it never blocked at all.

## How fast the interrupt must be

Simulated worst case, BAPR~ low → our BDRY~ low (ns), with 0.5 µs (75 clock cycles) per interrupt:

| IOX read | IOX write | IDENT |
|---|---|---|
| 1841 | 2224 | 2411 |

The same four times, with a pass of the bus loop every 0.05, 0.2, 1 and 2 µs. An answer takes two or
three interrupts and at most 0.9 µs besides, so three interrupts inside 8 µs means at most 2.3 µs
each. With 4 µs each the CPU gives up on every cycle (`test_cpu_gives_up`).

What can make it slower: code on core 1 that switches interrupts off (the driver's own calls and the
debug log do, for a few instructions each; FreeRTOS cannot hold this priority back), and the lock when the
disc side on core 0 has it (at most 1.8 µs measured on the board, without a real bus, 2026-12-29).

The read data and the ident code are on BD at least 122 ns before BDRY~ (the 3207: about 100 ns),
and BDRY~ is let go at most 107 ns after BIOXE~ or BINIDENT~ goes high. Both are PIO-timed and do
not depend on the loop.

## What the simulation checked

How the test works (the simulator, the board model, where the checks are, the 23 faults put in on
purpose, and what it does not prove): `docs/TESTING.md (was 07-testing.md)` §7.7. The first tests on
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
| An interrupt raised around the moment of a search | 423 | exactly one card answers; no search is cut short; the interrupt line never goes low before C has asked for the block |
| A slow bus: the search 0.8 µs and 1.2 µs after BAPR~ rises, our interrupt raised before BAPR~, inside the pulse, in the gap and during the search | 726 | the chain changes only just after a BAPR~ edge and is never blocked while BINIDENT~ is low (the step-6 re-open aside); no search cut short; a block asked for before an edge is in place after it, one asked for after it waits for the next edge; so we answer when the block was asked for before the search's BAPR~, the card behind us when not, and our request is answered by the next search |
| A DMA word asked for at every moment of a cycle to us | 966 | the CPU's cycle is answered right, and the DMA word after it |
| The interrupt far too slow (3 to 4.7 µs each) | 26 | the CPU gives up; nothing of ours is left on the bus; a write given up on is not done to the device; the next cycle is answered |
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
command not held back during our DMA cycle, the chain applied without waiting for a BAPR~ edge, no wait for
BINACK~, the answer queued behind the DMA words, BDRY~ let go early, the BERROR flag ignored, and so
on) all fail it.

Faults the simulation found in the first versions, now fixed:

- The IDENT chain was blocked by C after a look at BINIDENT~. A search that arrived in the few ns
  between the look and the block was cut short for the cards behind us. The block is now made by
  `ndb_ichain`.
- A block that was still waiting when C asked to open the chain landed later, behind C's back, and an
  interrupt line then went low with the chain open. Opening now takes the waiting block back.
- The chain was blocked after 320 ns with BINIDENT~ high and no BAPR~. With the search 0.8 µs or
  1.2 µs after BAPR~ (the slow-bus test) the block landed in the gap between BAPR~ and the search,
  away from any BAPR~ edge (720 of 726 runs broke a rule). The chain now changes only at a BAPR~
  edge, as on ND's cards.
- The two input latches were switched with one cycle in between (a 74LVC574A may take 8 ns to let go
  and 1 ns to come on); and a round that began just after BREQ~ went out was treated as not ours.

**LOKI's own RAM** (`test_memory`, 180 runs: interrupts of 0.13 to 2 µs, three loop speeds): the CPU and
another card's DMA read and write it, mixed with IOX cycles, cycles for other memory and our own DMA
words. The right word at the right address, no answer to anybody else's cycle, no two drivers on BD. BMEM~
and BINPUT~ go away early in many runs. Five broken versions were tried and all failed the test: direction or
BMEM~ read late from the pin, no check that it is the same cycle, the top address byte ignored, no
note at BAPR~. BAPR~ low → BDRY~ low, without the RAM's own time:

| Interrupt | read | write |
|---|---|---|
| 0.13 µs | 0.96 µs | 1.18 µs |
| 0.5 µs | 1.69 µs | 2.28 µs |
| 1 µs | 2.42 µs | 3.78 µs |
| 2 µs | 4.42 µs | 6.78 µs |

`host_pio_devices` does it with the real memory card core: a floppy command block and its sector in
LOKI's own RAM, read back by the CPU over the bus.

## What the models assume

- Chip delays: maxima from the datasheets as listed in `docs/HARDWARE.md (was CHIP-SELECTION.md)`; 1 ns
  minimum for the logic parts. Assumed, no figure in our table: RP2350 clock-to-pad 1–4 ns,
  74LVC574A output disable ≤ 8 ns, 74LVT16245B output disable ≤ 6 ns.
- Strobe drivers (inverter + MOSFET): line low 5–40 ns after the pin, high 15–60 ns after it.
- Memory: read data on BD 10–60 ns after BDAP~ falls, BDRY~ 80–320 ns after BDAP~ falls, BDRY~ and
  the data released 5–60 ns after BDAP~ rises. ND gives 320 ns from address to BDRY~ and little else.
- Memory takes the address at the BAPR~ leading edge and write data at the BDAP~ leading edge.
- The CPU in an IOX or IDENT cycle: address 40–60 ns before BAPR~ and 25–60 ns after it; BAPR~ low
  60–100 ns (assumed); BIOXE~ 40–80 ns after BAPR~ rises; BINACK~ 50–75 ns after BINPUT~, BD let
  go 20–50 ns after BINPUT~; BIOXE~ or BINIDENT~ high 30–60 ns after BDRY~; BINIDENT~ at our slot
  100–160 ns after BAPR~ falls (the slow-bus test: 0.8 µs and 1.2 µs after BAPR~ rises); at least
  76 ns between two cycles.
- The bus control unit starts a DMA round 30–300 ns after BREQ~, never inside a CPU cycle; the
  grant reaches our slot 60 ns after BMEM~ unless a test varies it.
- The PIO model: every instruction as in the RP2350 datasheet; a pin written in a cycle changes at
  the end of that cycle. Not modelled: clock dividers. The model stops with an error on
  anything it does not model.

## In the firmware

`-DNDM_BUS_PIO=ON` builds the engine in (it needs `NDM_ENABLE_BUSSIM`, and is an alternative to
`NDM_ENABLE_BUSGPIO`; `-DNDM_DMA_VIA_PINS=ON` on top sends the devices' DMA words over the pins).
`nd_bus_pio_hw_init()` loads the programs into PIO0–PIO2 and starts them; the bus task on core 1
then calls `nd_bus_pio_hw_start()`, which switches the interrupts on, and `nd_bus_pio_poll()` every pass. The polled backend (`nd_bus_gpio.c`) stays for the slow Tang rig.

Counters (`nd_bus_pio_get_stats()`): IOX, IDENT and memory cycles answered, DMA words, DMA words ended by BERROR~,
DMA cycles that never ended, cycles that were over before their address was read, commands that
never came back, answers taken back, master clears, DMA words dropped by a master clear.

## Master clear (BMCL~)

BMCL~ (C connector b20, active low, received on GPIO35 `BMCL_IN`, 1 = asserted) is ND's master
clear. The CPU raises it at power-up, from the panel's MCL and from software (IOC bit 5 on the
ND-120), so it can come at any moment, also in the middle of a disk transfer. Every card goes back
to its power-on state. ND's 3207 does it with a one-shot (74LS123) that clears its logic; nothing
on the card restarts.

LOKI does the same in firmware and does **not** restart the RP2350: the USB console stays up, so
the status can be read while the ND is cleared, and the ESP32 link stays up, so its clients can be
told. Implemented 2026-12-15, in both back ends.

**How it is seen.** The PIO back end is interrupted when BMCL~ falls. It then, and both back ends at
the top of every bus-loop pass, looks at BMCL~ twice: the level
at the pin, and the pad's rising-edge latch (IO_BANK0 raw interrupt register, the same mechanism
as the BERROR~ latch of the polled back end; the bit is read and cleared).
Behind the 74LVC14 a falling BMCL~ is a rising edge at the pin. So a pulse that comes and goes
between two passes is still seen, and one long assertion is cleared once, not once per pass. An
edge seen while BMCL~ is held means it went away and came back: a new master clear.

**What is cleared, in this order** (PIO back end: 1 and 2 in the interrupt, 3 and 4 in the next pass of
the bus task):

1. **The bus side** (`nd_bus_pio.c` / `nd_bus_gpio.c`). Everything of ours off the bus: strobes
   released, BD drivers off, BREQ~ released, mask 0 written to U16 (all BINT lines released), both
   daisy chains open (pass through). PIO back end: the whole engine reset (below). Polled back end:
   slave, arbiter, both chain gates and the DMA master back to their start. The DMA word in flight
   is **dropped**: not completed, not queued again (an ordinary engine reset would queue it again).
2. **The devices** (`nd_devices_master_clear()`; PIO back end: `master_clear` in the interrupt). Every
   device's own `reset()` (NDDeviceCore's "master clear, power-on state"), which also drops its
   interrupt. It may come at any point of a command: the registers go back at once, and the command that
   was running is marked as called off.
3. **What the called-off command had queued** ends by itself. Its DMA request moves no more words
   (`nd_dma_submit_guarded()`), and a sector access core 0 is doing cannot be called back, so it runs to
   its end into the controller's own buffer; its end starts nothing more. A new command to that controller
   waits for it inside the controller, which shows busy: one SD access, a few ms. The other controllers and
   every register access go on. The character queues are emptied by the disc task
   (`nd_devices_after_clear()`).
4. **Core 0 is told.** The bus loop counts the clear (`nd_mcl_post()`); the core-0 service task prints
   `[BUS] master clear (BMCL) #n` on the console and calls every registered listener
   (`nd_mcl_listen()`). The ESP32 link registers one when it exists and sends
   `MSG_BUS_MASTER_CLEAR {count}` unasked, so a client can drop or re-sync its session (a terminal
   over TCP, an attached-media view). The message is reserved in `docs/STORAGE-AND-MEDIA.md` §4.7;
   the link itself is not written yet.

**While BMCL~ is held** nothing of ours is driven and nothing starts: the back end only finishes its
own mask write; the bus loop does not tick the devices and holds every interrupt line released. A
DMA word asked for meanwhile goes out after the release.

**A bug found on the way (fixed).** The engine reset restarted the state machines one by one. Cut in
the middle of a DMA cycle, a "go" flag for the next block (PIO0 flag 0, ndb_load) could be left set;
the restarted ndb_load took it at once, and the next DMA word put its DATA on the bus as the
address. The same reset is used for a command that never came back, a stuck DMA cycle and an answer
taken back, so those paths had it too. Now `reset_all()` in the ll stops every state machine,
clears every IRQ flag of the three blocks, restarts them and starts them again
(`src/hal/rp2350-card/nd_bus_pio_hw.c`).

**Tests** (`docs/TESTING.md` §7.3): `host_master_clear` (the queue helpers against the real
NDDeviceCore queues, and the event), `host_bus_gpio` (polled back end: a pulse between polls in the
middle of our DMA write with an interrupt line low; BMCL~ held), `host_pio_bus`
`test_master_clear` (the PIO engine: in our DMA read, a 60 ns pulse at one pass per 2 µs, held
BMCL~; afterwards read, write, IDENT and a DMA word), `host_pio_devices` test 5 (the real devices:
a clear while the floppy's sector read is on "core 0", then the same command again, and a clear in
the middle of its DMA words).

**Not covered:** a hung core 1 does not see BMCL~ (a watchdog is planned, not in the code); the
console has no command that prints the master-clear count yet (`src/app/commands.c` has other
uncommitted work in it); not run on hardware.

## Open points

1. **Not run on hardware.** A simulation proves the programs and the driver against these models
   only. The firmware part compiles; no pin has been driven by it. The order of the first tests
   (module alone, Tang rig, board on the bench, a real machine) and what each needs first is in
   `docs/TESTING.md (was 07-testing.md)` §7.8. The console command `buspass` prints the
   passes; none prints the driver's counters yet, and the first step needs one.
2. **The time an interrupt takes on the board is not measured**: from BIOXE~ falling to the end of the
   C step. It must stay under 2.3 µs; the simulation assumes 0.5 µs.
   The device's own part of a register access is measured on the first rev1 board, 2026-12-29 (console
   `buspass`, line LONGEST REGISTER ACCESS): at most 2.0 µs for the floppy and 2.8 µs for the SMD, in the
   build without real bus pins. **That alone is more than the 0.5 µs assumed**, so an access to such a
   register takes longer than the figures above; how much of it is the first run from flash is not
   measured.
3. **BMEM~ to INGRANT~: at least 40–50 ns needed, real value not known.** The chain is blocked about
   40 ns after the last look at BMEM~. If the machine's grant reaches our slot sooner than that after
   BMEM~ falls, a grant for a card behind LOKI can be cut short at the moment LOKI blocks. It cannot
   happen if no DMA card sits behind LOKI in the chain.
4. **BAPR~ to BINIDENT~: no limit from `ndb_ichain`, but the search must not come sooner than
   about 60 ns after BAPR~ falls.** The chain changes only at a BAPR~ falling edge, so a slow bus is
   fine (simulated with the search 0.8 µs and 1.2 µs after BAPR~ rises). The block is in place
   about 27 ns plus the input synchroniser and the 74AHCT125 after the edge; ND says the search
   comes about 100 ns after BAPR~. An interrupt is raised only after a BAPR~ edge: a bus with no
   BAPR~ at all (only refresh) never takes the block, which is also true of ND's own cards.
5. **Read data hold.** LOKI takes a DMA read word up to 120 ns after BDRY~ falls, with BDAP~ still
   low. ND-06.016.01 Fig. V.4.1 (p140) draws the memory's data on BD until just after BDAP~ goes
   high, and BDRY~ going high after BDAP~; the text (p140, p141) says the bus cycle ends, and the
   next one may begin, at the trailing edge of BDRY~ - the leading edge only ends the grant. So the
   data is drawn as held while BDAP~ is low, but ND gives no time in ns for how long a memory keeps
   it. The bus model in `test/host/test_pio_bus.c` follows that rule: no CPU cycle and no new DMA
   round starts while a round's BDRY~ is still low.
6. **A search right after another one.** After a search for another level went through our blocked
   slot the chain is open until C has asked for the block again (up to two passes of the bus task) and the next
   BAPR~ edge has come. A search for our own level whose BAPR~ comes before C's wish is passed on;
   our interrupt stays and is found by the next search.
7. **The freeze at BAPR~ is exact for the chain, approximated for the level.** The chain block is
   frozen at BAPR~ by `ndb_ichain`, so a search stops at LOKI only if C wanted the block before
   that search's BAPR~. Which LEVEL is ours is decided by C when it sees the search: if the block
   was wanted for one level and a device raises another level after the BAPR~, LOKI can answer a
   search for that other level. Only one card answers (the chain is blocked); the card behind us
   that is passed over keeps its request for the next search. Not covered by a test.
8. **An answer that begins just before the CPU gives up runs to its end.** A script cannot be
   stopped half-way. If C is so slow that the answer starts within about 0.4 µs before the 8 µs run
   out, BD and BDRY~ are driven for up to 0.3 µs after the CPU ended the cycle.
9. **A slave-side BERROR~ is not counted** by this backend. (Master clear is handled since
   2026-12-15: see "Master clear (BMCL~)" above.)
10. **BD16–23** are read (the top of a memory address) but the driver uses them for nothing else; an
    IOX or DMA word is 16 bits. In answers they are driven high (released), except in a read of
    LOKI's own RAM: there they carry the error code.
11. **The system clock must be 150 MHz.** Every delay is counted in cycles. At another clock the
    counts must be redone.
12. **Slower than ND's own controller.** The 3207 has BAPR~ out 30–40 ns after the grant and BDAP~ at
    about 100 ns; LOKI needs 530–650 ns to BDAP~. Most of it is margin (8 cycles each for set-up) and
    the wait for BAPR~ to be seen high again. There is room to shorten it if a machine needs it.

## PIO bus front-end + the ownership arbiter (anti-collision interlock)

*(Was `docs/design/PIO-BUS-ARBITER.md`.)*

**Status: PLAN + a validated C golden model (updated 2026-07-28).** The C arbiter
(`src/bus/nd_bus_arbiter.c`) and its host test exist and pass (233 checks); the
PIO realisation is a design, not code.

**ARCHITECTURE DECISION — read §2a first.** The arbiter and every FSM (slave,
master, and the `nd_devices` routing) stay **in C**; **PIO is only the tiny
edge-triggered pin capture/drive front-end**. This supersedes the earlier
"arbiter as a PIO `SM_ARB`" idea of §3 (kept as the interlock-reasoning reference,
with the §3.1 pioasm sketch and §5a conformance-vector seam still useful for any
PIO SM that drives the bus). No `.pio` file is written; no Verilog/nd-120 is
touched. This is the PIO half of Phase E — the *optimisation* that replaces the
bit-bang hot path (`nd_bus_gpio.c`) once sequencing is proven.
Prereqs read: `PIO-BUS-ENGINE.md (was PHASE-E-PIO-BACKEND.md)`, `BUS-PROTOCOL.md (was ND-100-BUS-PROTOCOL.md)`,
`TANG-RIG.md (was TANG-LATCH-EMULATION.md)`, `nd_bus_pins.h`.

---

### 1. The problem the arbiter solves

The card drives the shared ND bus in two roles that must never overlap:

- **SLAVE** — answering a CPU-initiated cycle: IOX-read data, an IDENT code, or
  the BDRY/BDAP/BINPUT handshake of an IOX write.
- **MASTER** — running our own DMA cycle after a bus grant: drive the address,
  then drive the write word (or read the next phase).

`nd_bus_slave.c` and `nd_bus_master.c` each know their own protocol and **nothing
about the other**. Without a referee, both can independently decide to enable the
BD transceiver (`/BD_OE_BUS`, the 74LVT245) — a DMA write stomping an incoming
IOX, or an IOX answer corrupting a DMA burst. On a real ND-100 backplane that is
bus contention, rated *Critical*.

**The requirement (Ronny):** make it *impossible* to drive the ND bus without
holding the right to — the correct handshake context for an IOX answer, or a
granted DMA phase — and impossible for DMA and an incoming IOX to collide.

---

### 2. The arbiter — one referee, gated drives (BUILT + VALIDATED)

`nd_bus_arbiter` is a tiny ownership FSM that sits ABOVE the slave and master and
is the **only** place the drive enables are computed. States: `IDLE`, `SLAVE`,
`MASTER`. Every step it (1) advances ownership from the two clients' "active"
flags, then (2) gates `/BD_OE_BUS` and the control-line drivers to the current
owner's own request — nothing is driven in `IDLE`.

The safety property, true by construction:

```
 bd_oe_enable = (owner==SLAVE && slave_drive_bd)      // read / ident
             || (owner==MASTER && master_drive_bd)    // address / data-out
             // ...and NOTHING otherwise
```

There is no code path that enables a drive without an owner, so a slave response
and a master cycle can never reach the transceiver together.

**Policy (documented, tested):**
- On an IDLE tie (a slave cycle *and* a DMA request in the same step) the **SLAVE
  wins** — answering the CPU is never deferred behind our own DMA; the request
  waits one cycle.
- Once **MASTER**, a late IOX addressed at us cannot be answered (we hold the
  bus). That is **flagged** (`anomaly_missed_iox`), never driven into a collision.
  Real grant timing (§4) keeps that window tiny; the flag makes any occurrence
  visible instead of silent.

**Validation — `test/host/test_bus_arbiter.c`, 128 checks, green.** An invariant
checker runs after *every* step (arbiter invariant + "slave and master never both
reach BD"), across: IOX read, IOX write (accept, BD never enabled), IDENT, DMA
write (with grant latency), DMA read (drives address, NOT read-data), interrupt
(orthogonal — never takes the bus), grant-vs-slave (DMA waits behind an IOX), and
two adversarial cases — a rogue master screaming for the bus throughout an IOX,
and a late IOX arriving mid-DMA. Both collision cases confirm the out-of-turn
driver is refused every step.

Interrupts (`BINT10..13`) are their own open-drain wires; they never touch BD, so
the arbiter passes them straight through — asserting an interrupt takes no
ownership.

---

### 2a. ARCHITECTURE (REVISED 2026-07-28) — policy in C, PIO is the pin front-end

**Decision (Ronny):** keep the **arbiter and every FSM in C**, and make PIO only the
**thin, edge-triggered capture/drive front-end**. This supersedes the "put the
arbiter in a PIO SM" plan of §3 (kept below as the interlock-reasoning reference).

**Why this is the stronger split:**
- The whole policy layer is **already written and host-tested in C** — `nd_bus_arbiter`
  (233 checks + adversarial collisions), `nd_bus_slave`, `nd_bus_master`, and the
  **device registry `nd_devices`** (`test_dispatch.c`, `test_bus_integration.c`).
  Re-implementing any of it inside a 32-instruction PIO budget throws that away.
- **PIO can't hold it anyway** (one PIO block = 32 instructions shared, and IRQ
  flags are per-block so tightly-coupled SMs must share a block). The only way to
  respect that is: **PIO does timing, C does policy.**
- The **8 µs bus cycle** gives C ample time to run the FSMs between the fast edges.

**Two corrections, 2026-12-01:**
- **DMA is the exception.** Between the grant and the address there is no time for C, so the
  whole granted cycle runs in PIO; C only queues the word and reads the result. The programs are
  in `src/bus/nd_bus_engine.pio`, design and simulation results in `PIO-BUS-ENGINE.md`. The IOX and
  IDENT answers are played by PIO too, from short scripts that C queues; C decides, PIO times.
- **IRQ flags are not limited to one block on the RP2350.** A state machine can set and wait for
  the flags of the previous or the next PIO block (`irq prev` / `irq next`). The DMA engine uses
  this to spread over three blocks; one block has neither the pins (32, `GPIOBASE` 0 or 16) nor
  the instructions (32) for it.

#### The layer stack (all policy in C, all host-tested)

| Layer | Module | Job |
|---|---|---|
| pin front-end | **PIO** (tiny SMs) | capture the cycle off the pins on the bus edges; drive data/strobes on command. No addresses, no thumbwheels, no decisions. |
| handshake | `nd_bus_slave` | IOX-read / IOX-write / IDENT protocol FSM |
| DMA engine | `nd_bus_master` / `nd_dma_engine` | request/grant/address/data master cycle |
| **anti-collision** | `nd_bus_arbiter` | SLAVE vs MASTER ownership of the shared BD (co-exist IOX/IDENT with DMA) |
| **routing** | **`nd_devices`** | dispatch decoded IOX/IDENT to the enabled controller that **claims the address** (base derived from its **thumbwheel**); **multiple instances active at once** (terminals already register 4 at consecutive bases); aggregate `interrupt_bits`; first-answerer IDENT match |
| device logic | NDDeviceCore cores | floppy / SMD / terminal / LP / tape |

So the "route IOX to the right controller by thumbwheel/base, many active" requirement
is **not the arbiter** — it is `nd_devices_dispatch()`, and it already works. Nothing
about it lands in the PIO program.

#### PIO SM roles (tiny, same block, IRQ-coordinated by a C-fed FIFO)

| SM | Does | Notes |
|---|---|---|
| **capture** | `wait` BAPR → read the 3 latched chunks → push `{op, 24-bit addr}` to the RX FIFO → IRQ C | reads **RAW** (see inversion rule) |
| **data-phase** | `wait` BDAP/BDRY → capture write-data / present read-data | sequential `wait`s model the phases |
| **`SM_LATCH`** (drive) | pop a command from C's TX FIFO → drive DBUS + pulse the addressed `LE` / `/BD_OE_BUS` | **the single owner of *all* latches**: BD chunks, the ident-code latch, and the **interrupt/config latch** (`LE_INT`) are all just commands. A 3→8 `latch-select` decode (3 pins + strobe → one-of-eight LE) keeps the pin count down. |

Interrupt set/clear, the ident-code drive, and every output write flow through
`SM_LATCH` as FIFO commands; C decides *what*, PIO does the *timing*.

#### DBUS is time-multiplexed — what each latch carries

The 8 DBUS wires (GPIO12–19) are **not just data** — they are a shared payload bus,
and **which latch-enable is pulsed selects what the 8 bits mean.** The `latch-select`
(3 bits → a 74x138 3→8 decoder, or the Tang decodes internally) routes the byte to the
addressed register:

| `latch-select` | Strobe | DBUS[7:0] carries | Dir |
|---|---|---|---|
| 0 | `LE_OUT_0` / `/OE_IN_0` | **BD[7:0]** (data chunk, low byte) | out / in |
| 1 | `LE_OUT_1` / `/OE_IN_1` | **BD[15:8]** | out / in |
| 2 | `LE_OUT_2` / `/OE_IN_2` | **BD[23:16]** | out / in |
| 3 | `LE_INT` (config latch) | **the interrupt mask + slow config bits** (below) | out |
| 4–7 | reserved | future (e.g. a status-read latch) | — |

So a "data" write is `latch-select 0/1/2` (three of them build the 24-bit BD word);
an **interrupt / config** write is `latch-select 3` with a completely different byte
meaning. The DBUS wires are identical — only the pulsed strobe differs.

**The interrupt / config-latch byte (`latch-select 3`, `LE_INT`):**

| bit | signal | meaning (1 = assert / active) |
|---|---|---|
| 0 | `BINT10` | assert level-10 interrupt |
| 1 | `BINT11` | assert level-11 interrupt |
| 2 | `BINT12` | assert level-12 interrupt |
| 3 | `BINT13` | assert level-13 interrupt |
| 4 | `OE_DAISY_GRANT` | break the grant daisy (if the daisy is latched, not direct) |
| 5 | `OE_DAISY_IDENT` | break the IDENT daisy |
| 6–7 | reserved | future slow config (never per-cycle handshake bits) |

**Polarity:** the byte is written as the **logical intent** (1 = assert). The drive
stage applies the same active-low mapping BD uses (`~` for BINT/daisy, which are
active-low wired-OR lines) — so, like BD, **C works in logical values and the invert
happens at the pin/latch, in one place** (see the inversion rule below).

**What may NOT ride this latch:** only *slow, rarely-changing* outputs. The live
handshake drives (`BAPR/BDRY/BINPUT/BDAP/BREQ _OUT`) and the latch-control lines
(`/OE_IN`, `LE_OUT`, `/BD_OE_BUS`) stay **dedicated pins** — they toggle *during* a
cycle, and DBUS is busy with data then.

**Command word (C → `SM_LATCH` TX FIFO):**

```
 bits [11]    R/W        0 = write (drive DBUS, pulse the selected LE)
                         1 = read  (enable the selected /OE, capture DBUS -> RX FIFO)
 bits [10:8]  latch-select   0..7 (decoded to one LE/OE)
 bits [7:0]   DBUS payload   write data (ignored on read)
```

So "assert interrupt level 12" is one FIFO word: `{R/W=0, sel=3, data=mask|0x04}` →
`SM_LATCH` drives the mask on DBUS and pulses `LE_INT`, arbitrated to a bus-idle
window by the arbiter (`OWN_CFG`). One uniform path for BD chunks, ident codes,
interrupts, and any future latched config.

#### Interrupts, IDENT, DMA — where each lives

- **DMA co-exist:** `nd_bus_arbiter` (SLAVE ⟂ MASTER). Never both driving BD.
- **IDENT (incoming poll):** `nd_bus_slave` runs the handshake under SLAVE ownership;
  `nd_devices` routes the poll to the device whose **level + thumbwheel** match and
  drives its identity code (via `SM_LATCH`).
- **Interrupt setting:** device cores raise `interrupt_bits`; `nd_devices` aggregates;
  C writes the 4-bit mask to the interrupt/config latch (`LE_INT`) — the pin-saving
  option (see the old pin-budget analysis, removed; in git history as `docs/design/TANG-RIG-PIN-BUDGET.STALE.md`). Direct BINT pins remain the alternative.

#### Safety without a hardware interlock

With the arbiter in C, the guarantee is a C invariant, not a PIO `wait irq`. Keep it
sound by: **C only ever issues a drive command when `nd_bus_arbiter` says it owns the
bus** (that arbiter is the host-tested one). Optional 1–2-instruction PIO guard: the
drive SM refuses `/BD_OE_BUS` while an incoming BAPR-from-CPU strobe is active. Start
with the C invariant; add the guard only if the rig shows a real need.

#### Inversion rule (verified against nd_bus_gpio.c / nd_bus_slave.c)

- The **8-bit DBUS reads in one op** (`gpio_get_all()>>12 & 0xFF`), natural order
  (DBUS0=GPIO12→bit0 … DBUS7=GPIO19→bit7).
- The **574/245 DBUS buffers are non-inverting**, so the raw byte is the active-low
  **wire level**; the logical `~` inversion is done **in C** (`nd_bus_slave`).
- **Rule: PIO reads/writes RAW; C owns the `~`.** Moving the invert into PIO/pads is
  possible (per-pin `GPIOx_CTRL.INOVER`/`OUTOVER`, free in the IO block, or PIO
  `MOV ~`) **but** (a) it would double-invert unless the `~` is removed from the shared
  portable core (which also feeds the nd-120 gate), and (b) **DBUS (non-inverting) and
  the trigger sniffs (74LVC14 inverting) have opposite polarity**, so any hardware
  invert must be **per-pin**, not a blanket word invert. **[TODO(hw)]** confirm the
  sniff-buffer part — `74LVC17` (non-inverting Schmitt) is very likely what's intended,
  not `74LVC14`.

#### PIO ↔ C seam

RX FIFO(s): captured `{op, addr, data}` → C. TX FIFO: C's drive/latch commands →
`SM_LATCH`. C runs slave/master/arbiter/`nd_devices` between FIFO events. This is the
same "non-blocking SPSC seam" discipline the core-0/core-1 split already uses.

---

### 3. Mapping the arbiter into PIO (the interlock)

> **SUPERSEDED for arbiter placement by §2a** (arbiter stays in C; PIO is the pin
> front-end). Kept below because the `wait irq` interlock reasoning and the
> conformance-vector idea still apply to any PIO SM that drives the bus.

Today the arbiter is C, called each iteration by the core-1 loop. The **preferred
end state (Ronny)** is for the interlock to live in PIO with inter-SM signalling,
so the guarantee is *hardware*, not a C invariant that a firmware bug could break.

RP2350 PIO gives us the primitives: each PIO block has **4 state machines** and
**8 shared IRQ flags**; an SM can `irq set`/`irq clear` a flag and another SM can
`wait 1 irq <n>` — stalling until it is set. That `wait` is the interlock: a drive
SM physically cannot advance to its `set pins`/`/BD_OE_BUS` instruction until the
arbiter SM has granted its flag.

Proposed allocation (extends the SM plan in `PIO-BUS-ENGINE.md (was PHASE-E-PIO-BACKEND.md)`):

| SM | Role | Interlock |
|----|------|-----------|
| `SM_SIGNAL` | watch trigger bits (GPIO20–23), raise IRQ4 (addr/BAPR) / IRQ5 (data) | source of the events the arbiter consumes |
| `SM_ADDR` / `SM_DATA` | capture the 24-bit address / 16-bit data into RX FIFOs | read-only; no bus drive |
| **`SM_ARB`** | **the ownership FSM** — owns `/BD_OE_BUS` (GPIO32) and the two grant flags | sets `IRQ_OWN_SLAVE` / `IRQ_OWN_MASTER`; clears both in IDLE |
| `SM_DRIVE` | load the 3 output latches + pulse `/BD_OE_BUS` | `wait 1 irq OWN_*` **before** enabling the 245 |
| `SM_DMA` | run the master address/data micro-sequence | `wait 1 irq OWN_MASTER`; asserts BREQ only when armed |
| `SM_IDENT` | drive the ident code, then BDRY, on OUTIDENT (no BINPUT, no BINACK) | `wait 1 irq OWN_SLAVE` |

**Two grant flags, mutually exclusive by construction.** `SM_ARB` is the only SM
that touches GPIO32 and the only SM that sets `OWN_SLAVE`/`OWN_MASTER`, and it
never sets both. So:

- a DMA drive that tries to fire during a slave cycle stalls on `wait OWN_MASTER`
  (never set while `OWN_SLAVE` is) — the transceiver stays off;
- a slave answer during a DMA burst stalls the same way.

The C `nd_bus_arbiter` is the **executable specification** of `SM_ARB`: the PIO
program must produce the same ownership decisions for the same event stream. The
host test becomes the conformance vector set for the PIO port (feed the same
scenarios, diff the `OWN_*`/`/BD_OE_BUS` timeline — see §5a).

#### 3.1 `SM_ARB` as pioasm — a control-flow sketch (UNVALIDATED design)

> **Status: design, not built.** No `.pio` is compiled and this is NOT wired into
> firmware. It is the pioasm mirror of `nd_bus_arbiter.c`'s three-state FSM, written
> so it can be reviewed against the C golden model *before* anyone commits PIO
> instructions. Input **sourcing** (how each SM reads the other clients' intents)
> is the genuinely open part — see the `[ASSUMPTION]` notes and §6.3.

The C FSM (`nd_bus_arbiter_step`) is level-based on two ownership inputs —
`slave_active` and `master_want_bus`/`master_active` — with SLAVE winning an IDLE
tie. Mapped to PIO, `SM_ARB` reads those two levels and publishes exactly one of
two mutually-exclusive grant flags. The realisation of the *drive gating*
(`bd_oe_enable = owner && that-owner's-drive_bd`) stays in the drive SMs: they
`wait` on the grant flag, then apply their own `drive_bd` intent — so the C
product `owner && drive_bd` becomes `flag-set AND drive-SM-runs`, the same AND,
now enforced physically.

```
; SM_ARB — ownership referee. Mirrors nd_bus_arbiter.c states IDLE/SLAVE/MASTER.
; Grant flags (PIO IRQ, block-shared): IRQ_OWN_SLAVE=6, IRQ_OWN_MASTER=7.
; [ASSUMPTION] the two ownership levels are presented on two GPIs this SM can test:
;   IN pin 0 = slave_active   (raised by SM_SIGNAL when a claimed cycle is live)
;   IN pin 1 = master_want_bus (raised by SM_DMA while it has a word to move)
; master_active is folded into master_want_bus for the hold rule (see NOTE below).
.program sm_arb
idle:
    irq clear IRQ_OWN_SLAVE          ; NONE owns -> neither flag set (C: IDLE arm)
    irq clear IRQ_OWN_MASTER
    mov  osr, pins                   ; sample {master_want_bus, slave_active}
    jmp  pin, to_slave               ; JMP-PIN = slave_active -> SLAVE wins the tie
    ; slave_active low: test master_want_bus (bit 1 of the sampled word)
    out  x, 1                        ; discard slave bit (already tested via JMP-PIN)
    out  x, 1                        ; x = master_want_bus
    jmp  !x, idle                    ; nobody wants it -> stay IDLE
    ; fallthrough -> MASTER
master:
    irq set  IRQ_OWN_MASTER          ; grant MASTER (C: STATE_MASTER)
m_hold:
    jmp  pin, m_preempt_note         ; slave_active during our cycle = anomaly (§4)
    mov  osr, pins
    out  x, 2                        ; x bit1 = master_want_bus
    jmp  !x, drop_master             ; !master_active && !want -> release (C hold rule)
    jmp  m_hold
drop_master:
    irq clear IRQ_OWN_MASTER
    jmp  idle
to_slave:
    irq set  IRQ_OWN_SLAVE           ; grant SLAVE (C: STATE_SLAVE)
s_hold:
    jmp  pin, s_hold                 ; slave_active still high -> hold
    irq clear IRQ_OWN_SLAVE          ; cycle done -> release
    jmp  idle
m_preempt_note:
    ; The interlock still protects the bus (OWN_SLAVE never set here, so no slave
    ; drive can fire); this label is only where firmware would count
    ; anomaly_missed_iox. Falls back into the hold loop.
    jmp  m_hold
```

> **NOTE — `master_active` vs `master_want_bus`.** The C code holds MASTER until
> `!master_active && !master_want_bus`, deliberately spanning the re-request gap
> between granted words (§4). The sketch folds both into the single
> `master_want_bus` GPI on the assumption that `SM_DMA` keeps that line high across
> its own burst (asserting it from grant through the last word's release). If the
> DMA sequencer instead drops it between words, `SM_ARB` needs a *second* input
> (`master_active`) and the `jmp !x` becomes a two-condition test — an OR that PIO
> cannot do in one instruction, forcing either an extra GPI-combining gate upstream
> or a small state variable. **This is the load-bearing open question for the port
> and must be resolved on the rig, not guessed.**

The drive-side interlock is trivial and is where the guarantee becomes physical:

```
; SM_DMA — may drive the bus ONLY after MASTER is granted.
.program sm_dma
    wait 1 irq IRQ_OWN_MASTER        ; stall until SM_ARB grants us (hardware lock)
    ; ... now safe: drive address on BD, pulse /BD_OE_BUS, run the master micro-seq

; SM_IDENT / SM_DRIVE — may drive a slave answer ONLY after SLAVE is granted.
.program sm_drive
    wait 1 irq IRQ_OWN_SLAVE         ; stall until SM_ARB grants us
    ; ... now safe: load the 3 output latches, pulse /BD_OE_BUS for the read/ident
```

Because `SM_ARB` never sets both flags (it is in exactly one of IDLE/SLAVE/MASTER
and each arm sets at most one), a `wait 1 irq OWN_MASTER` in `SM_DMA` and a
`wait 1 irq OWN_SLAVE` in `SM_DRIVE` can never both fall through in the same
window — the identical exclusion the C `invariant_ok()` asserts, now impossible to
violate from a C bug because no C runs on the drive path.

---

### 4. Grant / daisy timing (why the anomaly window is tiny)

Becoming master is not instantaneous: we assert `BREQ`, the grant propagates down
the `INGRANT` daisy chain, and the `BMEM` leading edge freezes the request
(one word per allocation — see `BUS-PROTOCOL.md (was ND-100-BUS-PROTOCOL.md)` §6.7 and `nd_bus_master.c`).
The arbiter enters `MASTER` "armed" the moment the engine wants the bus, but
`master_drive_bd` (hence `/BD_OE_BUS`) only asserts once `nd_bus_master` reaches
its address/data phases — i.e. after the grant. During the request latency the
arbiter owns the bus logically (locking out the slave) but drives nothing.

**On the real pins (`nd_bus_gpio.c`, 2026-12-01) "wants the bus" starts later:**
`master_want_bus` is true from the moment a grant is ours (the grant chain gate
says so), not from the request. A controller can wait a long time for a grant, and
during that wait the CPU still runs IOX and IDENT cycles to us that must be
answered. When the grant is ours no CPU cycle is running, so the slave is idle and
the master gets the bus on the next poll; the master is shown the grant only after
the arbiter has said `master_go`. See `BUS-INTERFACE-HW.md (was BUS-GLUE-LOGIC.md)` "DMA cycle on the real
pins".

`nd_bus_master` already models req→grant→data with a timeout and a min-gap; the
arbiter does **not** re-implement grant — it supervises cross-exclusion and the
physical enable. Keeping that split is deliberate: two small proven FSMs beat one
big one. **[OPEN]** the exact BREQ-hold / early-re-request policy for back-to-back
DMA words is `nd_bus_master`'s config (`early_rereq`, `min_gap_ticks`); confirm on
the rig that a burst does not momentarily drop `MASTER` and admit a slave cycle
(the arbiter holds `MASTER` until the engine is idle *and* no longer wants the bus
precisely to prevent this — but the tick alignment needs hardware).

---

### 5. Migration path (each step independently testable)

1. **DONE — C golden model.** `nd_bus_arbiter` + 128-check host test. No wiring yet
   (it is not called from the loop): behaviour is frozen and proven first.
2. **Composition validated (2026-07-26) — `test/host/test_bus_arbiter_integration.c`,
   45 checks, green.** It derives the arbiter inputs from the *real* `nd_bus_slave`
   and `nd_bus_master` state (`arb_from_slave` / `arb_from_master` — the exact glue
   the core-1 loop will reuse) and checks the invariant across a real IOX read with
   a DMA pending (master held off the whole cycle, then handed over), a real granted
   DMA write word, and a slave cycle intruding mid-DMA (refused + flagged). What
   remains is the firmware edit itself: gate `nd_bus_gpio`'s `/BD_OE_BUS` + control
   drives through `owner`/`bd_oe_enable` and run `nd_bus_master` only when
   `master_go`, in `nd_busloop.c`. **Firmware-only, no nd-120.**

   **WIRED (2026-07-26).** `nd_bus_gpio_poll` now derives the slave intents and
   steps `nd_bus_arbiter`; the BD transceiver + control lines are driven only when
   the arbiter grants ownership (`bd_oe_enable` / `ctrl_drive_enable`). Behaviour-
   preserving today because the **master side is dormant** — there is no real-pins
   DMA master yet (`master_*` fed as false; the virtual `nd_bus_master_hal` path has
   its own memory and never touches these pins). Compiles for ARM with
   `NDM_ENABLE_BUSGPIO=ON`; `host_bus_gpio` still green (19 checks). When the
   real-pins DMA-master backend lands it feeds its intents into the same arbiter and
   the interlock becomes load-bearing with no change above this seam.
3. **simPico (Tier 1).** Co-simulate the wired C against the emulated latch layer
   + CPU RTL in Verilator (`TANG-RIG.md (was TANG-LATCH-EMULATION.md)`) — proves the arbiter against
   real IOX/DMA traffic from the actual CPU. nd-120, deferred.
4. **PIO port (the optimisation).** Implement `SM_ARB` + the `wait irq` interlocks;
   validate the PIO ownership timeline against the C model's conformance vectors,
   then on the Tang rig. Deferred until 2–3 are solid.

---

### 5a. Conformance vectors — how the PIO port is proven against the C model

The port is only trustworthy if its ownership timeline is *identical* to the C
golden model's for the same event stream. The mechanism (concrete, host-side, no
hardware):

1. **Export from the C test.** Extend `test/host/test_bus_arbiter.c` (or a sibling)
   with a mode that, for each scenario, dumps one line per step:
   `step, slave_active, master_want_bus, master_active, bapr_fall_at_us ->
   owner, bd_oe_enable, ctrl_drive_enable, master_go, anomaly_missed_iox`.
   That table IS the specification — it is produced by the exact code that already
   passes 128 checks, so it needs no separate blessing.
2. **The PIO port replays it.** Drive `SM_ARB`'s two input GPIs from the recorded
   `slave_active`/`master_want_bus` columns (a simple stimulus SM or the CPU
   feeding the pins in a bring-up harness), sample `OWN_SLAVE`/`OWN_MASTER` and the
   `/BD_OE_BUS` line each step, and diff the observed `owner`/`bd_oe` against the
   recorded columns. Any divergence is a port bug, pinned to a step.
3. **Where it runs.** First in simPico/Verilator (Tier 1, `TANG-RIG.md (was TANG-LATCH-EMULATION.md)`)
   against the emulated latch layer, then on the Tang rig (Tier 2). The vector file
   is the same in both — it is the contract, not the harness.

Note the input **compression**: the C model consumes several intent bits, but the
*ownership* decision depends only on `slave_active` and the master's want/active
levels; the per-owner `drive_bd`/`drive_ctrl` bits are applied by the drive SMs,
not `SM_ARB`. So the vector set for `SM_ARB` proper is the 2–3 ownership columns;
the drive-gating (`bd_oe = owner && drive_bd`) is proven separately by observing
that `/BD_OE_BUS` never asserts without the matching grant flag — the physical
restatement of `invariant_ok()`.

**DONE (2026-07-26).** `test/host/test_bus_arbiter.c` now carries a frozen
conformance-vector table (`VEC[]`, 15 scripted steps covering a full slave cycle,
a full master cycle incl. the read-data phase and the late-IOX anomaly, the IDLE
tie, the one-idle-gap hand-off, and an orthogonal interrupt). Two uses:
- **CTest run** replays the script and checks every output field against the
  golden, so any change to the ownership timeline fails here first (233 checks).
- **`host_bus_arbiter --emit-vectors`** prints the CSV contract to stdout
  (`step,tag,inputs... -> owner,bd_oe,ctrl,master_go,anomaly,int_drive`) — the
  artifact the PIO port replays and diffs against. Regenerate it (redirect to a
  file) only after an *intended* behaviour change.

---

### 6. Open questions (do not guess)

1. **Control-line ownership granularity.** The arbiter currently grants "all
   control drive" to the owner. Confirm no ND cycle legitimately needs the slave
   to drive one control line while the master drives another (they shouldn't
   overlap by role, but verify against `BUS-PROTOCOL.md (was ND-100-BUS-PROTOCOL.md)`).
2. **`anomaly_missed_iox` handling.** Flagged today. Does the CPU retry an IOX that
   went unanswered during our DMA, or must we ensure DMA never holds the bus across
   an IOX to our own address range? Needs the I/O-system manual + rig observation.
3. **PIO instruction budget.** `SM_ARB` + the drive/DMA/ident SMs must fit one PIO
   block's 32 instructions (shared). If tight, split across both PIO blocks and
   signal via the inter-block IRQs — confirm the RP2350 allows the needed IRQ
   routing.
4. **Grant-hold across a DMA burst** — see §4 `[OPEN]`.

See also: `PIO-BUS-ENGINE.md (was PHASE-E-PIO-BACKEND.md)` (SM allocation, safety pull-downs),
`nd_bus_arbiter.h` (the interface these questions constrain).

## Phase E — the real-pins bus backend (gpio → PIO)

*(Was `docs/design/PHASE-E-PIO-BACKEND.md`.)*

**Status: SCAFFOLD, UNVALIDATED ON HARDWARE (2026-07-19).** No ND-bus pin is
wired yet. This document + the code it references are the *starting point* for
hardware bring-up, written from the old controller design and
[ND-100-BUS-C-CONNECTOR.md](https://github.com/RetroCoreLabs/NDInsight/blob/main/SINTRAN/Devices/BusSignals/ND-100-BUS-C-CONNECTOR.md) (in NDInsight). Every timing/edge/field decision that needs real
silicon is marked **TODO(hw)** — do not treat any of it as proven.

The artifacts (paths relative to the repo root):
- [`src/hal/rp2350-card/nd_bus_pins.h`](../src/hal/rp2350-card/nd_bus_pins.h) — the definitive pin map as constants.
- [`src/bus/nd_bus_gpio.c`](../src/bus/nd_bus_gpio.c) / `.h` — the bit-banged backend behind the seam.
- [`CMakeLists.txt`](../CMakeLists.txt) — option `NDM_ENABLE_BUSGPIO` (default **OFF**).

### Why this exists / where it fits

Phase A–D built and validated everything *above* the `nd_bus_transport` seam
(`sample()`/`drive()`) with **no pins**, using the virtual harness. Phase E swaps
the virtual backend for one that talks to the physical bus. **Nothing above the
seam changes** — the device cores, dispatch, terminals, storage all stay put.

The pivot (2026-07-19) established the division of labour: **PIO owns the
time-critical signalling** (50 ns address latch, 100 ns IDENT drive — windows no
CPU loop can meet), and the bus-loop task only ever works at the ~8 µs bus-cycle
scale. Phase E is where that PIO front-end gets built.

### Two-step implementation: bit-bang first, PIO second

The doc frames PIO as the **optimisation** ("Why PIO Can Replace Hardware
Latches"), not the starting point. So Phase E is staged:

1. **Bit-bang backend (`nd_bus_gpio.c`, done as scaffold).** Plain `gpio_get`/
   `gpio_put` implementing the doc's Read/Write Sequences. Too slow for full bus
   speed, but the Tang-20K rig is **clocked slow on purpose** (it proves
   *sequencing*, not timing — see the skill's rig notes). This is the vehicle to
   prove the protocol logic end-to-end before optimising.
2. **PIO backend (later).** Replace the bit-bang hot path with the PIO state
   machines below. Same seam; the device layer never notices.

### Bring-up ladder (each rung is a firmware stage + a rig test)

| Rung | Proves | Backend path | Rig |
|------|--------|--------------|-----|
| 1. sniff | capture: read BD + triggers, drive NOTHING | `nd_bus_gpio_init` + `gpio_sample` address capture | Tang exerciser drives an address, we read it back over UART |
| 2. IOX read | we answer a CPU read | `gpio_drive` BUS_IOX_READ (implemented) | exerciser IOX-reads our register, checks data |
| 3. IOX write | we decode a CPU write | `gpio_sample` /BIOXE data-phase capture (**TODO hw**) | exerciser IOX-writes, we echo via UART |
| 4. IDENT | daisy capture + ident drive | `gpio_drive` BUS_IDENT (**TODO hw**) | exerciser IDENTs a level we hold pending |
| 5. DMA | bus-master cycles | `gpio_drive` BUS_DMA / SM3 (**TODO hw**) | exerciser grants, we read/write RAM |

`nd-bus-test` (model on `fpga/tang-nano-20k/sd-fat-test/`) is the exerciser +
UART menu that drives these — the same twin that runs on Verilator and silicon.

> **NOTE (2026-07-25) — the Tang's role is being reconsidered.** This ladder frames
> the Tang as an *exerciser* (Tang pokes the Pico). A stronger approach is under
> proposal: the Tang runs the **real ND-100 CPU RTL** plus an **emulated latch
> layer** standing in for the board's 74LVC574/245/125/07 glue, so the Pico drives
> its own (modelled) hardware against the actual CPU — and the same latch model can
> be co-simulated in Verilator with the real `nd_bus_gpio.c` (a "simPico" DPI
> driver), giving a no-hardware Tier-1 test. See
> `docs/TANG-RIG.md (was TANG-LATCH-EMULATION.md)`. If adopted, this ladder's rig rows change
> from "exerciser drives us" to "Tang = CPU RTL + latch shim." Not editing the rows
> until that plan is approved.

### PIO state-machine plan (the optimisation, from the old controller design)

Locked-in allocation (doc §"Suggested PIO state machine allocation" / §"PIO
Capture: Three State Machines"):

| SM | Role |
|----|------|
| SM_SIGNAL | watch the 4 trigger bits (GPIO20–23), raise IRQ4 (addr, /BAPR) / IRQ5 (data, /BIOXE·/BDAP·/BDRY) |
| SM_ADDR | on IRQ4, read the 24-bit address (3 chunks via /OE_IN_0..2) → RX FIFO → DMA |
| SM_DATA | on IRQ5, read 16-bit data → RX FIFO |
| SM_DMA | bus-master DMA cycle generator (BREQ→INGRANT→addr→data) |
| SM_IDENT | IDENT response (with the pending-levels mask, below) |
| SM_INT | drive /BINT 10–13 with proper timing (or plain GPIO — the bit-bang does GPIO) |

**The load-bearing invariant:** GPIO12–23 is ONE contiguous 12-bit block so a
single `IN PINS, 12` reads DBUS(8) + triggers(4) atomically (~7 ns). Never split
it across the GPIO31→32 bank boundary. (See `nd_bus_pins.h`.)

**IDENT SM — one SM + a 4-bit pending mask** (locked-in, doc §"IDENT State
Machine"): firmware updates a 4-bit "levels I have pending" mask only when its
interrupt state changes (rare). On /BAPR for an IDENT: mask==0 → do nothing
(hardware 74LVC125 forwards INIDENT in ~3–5 ns); mask hit → break the chain
(`/OE_DAISY_IDENT`, GPIO47), drive ident code + /BDRY. The mask IS the
BAPR-frozen interrupt status the bus spec (`STOPIDENT`) requires — the obvious
race is the specified behaviour, by construction.

### Open questions to resolve ON HARDWARE (do not guess)

1. **BD drive chunking abstraction.** The doc's `dma_read`/`dma_write` present a
   full 24-bit value in one op, but the hardware is 8-bit latched (3 chunks via
   LE_OUT_0/1/2 + `/BD_OE_BUS`). Whether a single `BD_DRIVE_CMD` PIO command
   hides the chunking, or the C side does 3 loads, is **not stated** — pin down
   before writing the PIO drive SM. (The bit-bang backend does the 3 chunks in
   C, so this only blocks the PIO step.)
2. **LE_OUT edge polarity** on the 74LVC574 output latches (rising vs the doc's
   "HIGH-LOW" phrasing). `bd_drive24()` currently pulses LOW→HIGH→LOW.
3. **IDENT level field** — which BD bits carry the level (assumed BD0–5 / low 6
   bits in `gpio_sample`).
4. **/BDRY handshake vs fixed delay** — `gpio_drive` currently holds /BDRY for a
   `busy_wait_us(2)` placeholder; real release should track the CPU handshake
   (/BINACK or /BDRY trailing edge).
5. **IOX write data-phase capture** — reading write data reliably needs the
   phase-2 wait after /BAPR (for /BIOXE); the scaffold returns `wdata=0` for
   writes until this is validated.

### Safety (E9 / A2 silicon — already in the skill)

- Fail-safe pull-**downs** (`OE_DAISY_*_n`, `LE_OUT_0..2`, `LE_INT`) must be **4.7 kΩ, not
  10 kΩ**, or A2's E9 latch-up leaves the daisy chain or the latches in the wrong state
  at reset; rev1 has them all at 4.7 kΩ. The BD drivers are held off by a pull-**up** (R3 on
  `BD_OE_BUS_n`), which E9 does not affect. `nd_bus_gpio_init()` sets safe states in firmware, but firmware runs
  *after* reset — the resistors are the reset-time guarantee.
- `nd_bus_gpio_init()` powers up with all drivers OFF (`/BD_OE_BUS` HIGH), all
  interrupts released, daisy pass-through ENABLED, latches inactive.

### What is done vs not

- **Done (compiles, `NDM_ENABLE_BUSGPIO` OFF by default):** pin map header;
  GPIO init to safe states; 3-chunk bit-bang BD read; 3-chunk BD load + drive
  enable/release; BINT drive; daisy/OE control; the seam `sample()`/`drive()`
  framework with the IOX-read answer path.
- **TODO(hw):** IOX-write data-phase capture, IDENT capture+drive, DMA master,
  the /BDRY handshake, and the whole PIO optimisation. All gated on the rig.

## Original controller design: PIO architecture

*Carried over from the original controller design document (`docs/design/CONTROLLER-DESIGN.md`) as it stood; not re-checked line by line in the merge. Where it disagrees with the rev1 schematic or `src/hal/rp2350-card/nd_bus_pins.h`, those win.*

### PIO Architecture

The bus protocol timing is too tight for software-only handling. PIO state machines handle the time-critical signal monitoring and response.

#### Suggested PIO state machine allocation

| SM | Role | Watches |
|----|------|---------|
| SM0 | Address phase capture | /BAPR falling edge -> latch BD 0-23 |
| SM1 | IOX cycle handler | /BIOXE active + address match -> respond |
| SM2 | IDENT cycle handler | /BAPR + level on BD -> check own interrupts |
| SM3 | DMA cycle generator | Drives BD/BAPR/BMEM/BDAP/BDRY for DMA cycles |
| SM4 | DMA grant capture | /INGRANT + own /BREQ active -> capture |
| SM5 | Interrupt assertion | Strobes the /BINT 10..13 mask into the 4th 74LVC574 via LE_INT (latched — DESIGN UPDATE banner) |
| SM6-11 | Reserved | Future / per-device emulation logic |

#### Data flow

```
  Bus -> Level shifters -> RP2350 GPIO -> PIO -> FIFO -> DMA -> RAM -> CPU task
                                                                          |
                                                                          v
  CPU task -> RAM -> DMA -> PIO -> RP2350 GPIO -> Level shifters -> Bus
```

This keeps bus handling deterministic while device emulation runs in CPU tasks.

---
