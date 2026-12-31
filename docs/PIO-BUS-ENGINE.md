# LOKI rev1 — the PIO bus engine

**Status: simulated; compiles into the firmware (option `NDM_BUS_PIO`, default OFF); not run on
hardware.**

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
`src/bus/nd_busloop.c` does not matter to any of them.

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
`memcard test`, without a real bus), the longest of 200,000 random words:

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
from there took up to 53 µs on the board.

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
(the 3207 readings in NDInsight, `SINTRAN/Devices/BusSignals/3207-BUS-INTERFACE.md`). A block
made by time instead (after so many ns with BINIDENT~ high and no BAPR~) can land in the gap between
BAPR~ and a late search, and on a bus with no such quiet gap it never comes at all.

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
disc side on core 0 has it (at most 1.8 µs measured on the board, without a real bus).

The read data and the ident code are on BD at least 122 ns before BDRY~ (the 3207: about 100 ns),
and BDRY~ is let go at most 107 ns after BIOXE~ or BINIDENT~ goes high. Both are PIO-timed and do
not depend on the loop.

## What the simulation checked

How the test works (the simulator, the board model, where the checks are, the 23 faults put in on
purpose, and what it does not prove): `docs/TESTING.md` §7.7. The first tests on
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

- Chip delays: maxima from the datasheets as listed in `docs/HARDWARE.md`; 1 ns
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
told. Both back ends do it.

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
   (`nd_mcl_listen()`). The ESP32 link sends `BUS_MASTER_CLEAR` with the count unasked
   (`docs/COMPANION-LINK.md`), so a client can drop or re-sync its session.

**While BMCL~ is held** nothing of ours is driven and nothing starts: the back end only finishes its
own mask write; the bus loop does not tick the devices and holds every interrupt line released. A
DMA word asked for meanwhile goes out after the release.

**Why the engine reset stops everything first.** `reset_all()` stops every state machine, clears every
IRQ flag of the three blocks, restarts them and starts them again
(`src/hal/rp2350-card/nd_bus_pio_hw.c`). Restarted one by one in the middle of a DMA cycle, a "go" flag
for the next block (PIO0 flag 0, `ndb_load`) could be left set, and the next DMA word would put its data
on the bus as the address. The same reset is used for a command that never came back, a stuck DMA cycle
and an answer taken back.

**Tests** (`docs/TESTING.md` §7.3): `host_master_clear` (the queue helpers against the real
NDDeviceCore queues, and the event), `host_bus_gpio` (polled back end: a pulse between polls in the
middle of our DMA write with an interrupt line low; BMCL~ held), `host_pio_bus`
`test_master_clear` (the PIO engine: in our DMA read, a 60 ns pulse at one pass per 2 µs, held
BMCL~; afterwards read, write, IDENT and a DMA word), `host_pio_devices` test 5 (the real devices:
a clear while the floppy's sector read is on "core 0", then the same command again, and a clear in
the middle of its DMA words).

**Not covered:** a hung core 1 does not see BMCL~; the console has no command that prints the
master-clear count; not run on hardware.

## Limits, and what is not measured

1. **Not run on hardware.** A simulation proves the programs and the driver against these models
   only. The firmware part compiles; no pin has been driven by it. The order of the first tests
   (module alone, Tang rig, board on the bench, a real machine) and what each needs first is in
   `docs/TESTING.md` §7.8. The console command `buspass` prints the
   passes; none prints the driver's counters.
2. **The time an interrupt takes on the board is not measured**: from BIOXE~ falling to the end of the
   C step. It must stay under 2.3 µs; the simulation assumes 0.5 µs.
   The device's own part of a register access is measured on the first rev1 board (console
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
9. **A slave-side BERROR~ is not counted** by this backend.
10. **BD16–23** are read (the top of a memory address) but the driver uses them for nothing else; an
    IOX or DMA word is 16 bits. In answers they are driven high (released), except in a read of
    LOKI's own RAM: there they carry the error code.
11. **The system clock must be 150 MHz.** Every delay is counted in cycles. At another clock the
    counts must be redone.
12. **Slower than ND's own controller.** The 3207 has BAPR~ out 30–40 ns after the grant and BDAP~ at
    about 100 ns; LOKI needs 530–650 ns to BDAP~. Most of it is margin (8 cycles each for set-up) and
    the wait for BAPR~ to be seen high again. There is room to shorten it if a machine needs it.

## The ownership arbiter (polled back end)

The card drives the bus in two roles that must never overlap: **slave**, answering a CPU cycle (IOX
data, an ident code, the handshake lines), and **master**, running our own DMA cycle after a grant.
`nd_bus_slave.c` and `nd_bus_master.c` each know their own protocol and nothing about the other. In the
PIO engine the state machines keep the two apart ("Who may use DBUS when" above). In the polled back
end (`src/bus/nd_bus_gpio.c`) `src/bus/nd_bus_arbiter.c` does it, called in every poll.

It is a small state machine (`IDLE`, `SLAVE`, `MASTER`) and the only place where the drive enables are
worked out:

```
 bd_oe_enable = (owner==SLAVE  && slave_drive_bd)     // read / ident
             || (owner==MASTER && master_drive_bd)    // address / data-out
                                                      // and nothing otherwise
```

- **A slave cycle and a DMA request in the same step:** the slave wins. The CPU's cycle is answered
  first, the request waits.
- **An IOX to us while we are master** cannot be answered. It is flagged (`anomaly_missed_iox`), never
  driven into a collision. The window for it, around the grant, is short.
- **"Wants the bus" on the real pins** is counted from the grant, not from the request: while LOKI only
  waits for a grant, IOX and IDENT cycles to it are still answered.
- **Interrupt lines** (BINT10–13) are wires of their own. They never go through BD, so the arbiter
  passes them on.

Decisions are made in C and only the timing in PIO: one PIO block has 32 instructions, which is not
room for the cycle logic, and which controller an address belongs to is a table in `nd_devices.c`.

Host tests: `test/host/test_bus_arbiter.c` (233 checks: every kind of cycle, a master that wants the bus
all through an IOX, an IOX that comes in the middle of a DMA cycle) and
`test_bus_arbiter_integration.c` (45 checks, with the real slave and master).

### §2a DBUS is time-multiplexed: what each strobe carries

The eight DBUS wires (GPIO12–19) carry different things; the strobe that is pulsed decides which:

| Strobe | DBUS carries | Direction |
|---|---|---|
| `LE_OUT_0` / `OE_IN_0_n` | BD0–7 | out / in |
| `LE_OUT_1` / `OE_IN_1_n` | BD8–15 | out / in |
| `LE_OUT_2` / `OE_IN_2_n` | BD16–23 | out / in |
| `LE_INT` | the interrupt latch byte, below | out |

**The interrupt latch byte (U16, loaded by the rising edge of `LE_INT`):**

| Bit | Meaning |
|---|---|
| 0–3 | BINT10–13, 1 = line asserted |
| 4 | not connected |
| 5 | CAPTURE (`CAP_STROBE`): pulsed to clock U1–U3 again, for a data word |
| 6–7 | not connected |

Every write carries the whole byte, so the firmware keeps one copy and changes bits in it. Bit names and
rules: `src/hal/rp2350-card/nd_bus_pins.h`. The latches hold the bus level: BD is active low, so the
firmware inverts data on the way in and out; the interrupt latch byte is not inverted.

### §5a Conformance vectors

`host_bus_arbiter --emit-vectors` prints a table of inputs and the outputs they must give, as CSV, one
line a step. Another implementation of the arbiter (in Verilog, for instance) can be run on the same inputs and
compared line by line.
