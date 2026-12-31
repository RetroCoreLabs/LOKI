# Testing

The tests (host suite, PIO engine simulation, first hardware tests), the virtual bus harness,
and how to drive the board and the emulators without asking Ronny.

*(Contains the former `docs/design/HOST-TESTABILITY.md` (removed; in git history) plus the hardware-in-the-loop tools.)*

Goal: unit-test as much of the firmware as possible **on the host**, not on the
RP2350, and reserve the board for what only the board can prove.

## 7.1 Why host testing is possible — the seam + a shim

The interesting device logic lives in `lib/NDDeviceCore` (dependency-free C99, driven
through the `nd_device` vtable) and is already proven on the host and against the
ND-120 RTL. The firmware under `src/` is the hardware-binding layer above that seam —
but several `src/` files hold **pure logic** coupled to pico-sdk/FreeRTOS only by a
*thin* edge (a single `__dmb()` or `time_us_64()`). That thin edge, not real design
coupling, is what kept them off the host.

`test/host/shim/` provides host stand-ins for the handful of pico-sdk headers those
files pull in, so the **identical** firmware `.c`/`.h` compiles on the host with **no
`#ifdef`**:

| Shim header | Replaces | Why it's faithful |
|---|---|---|
| `shim/hardware/sync.h` | `__dmb()` | Host tests are single-threaded; a compiler barrier suffices (no second core to fence). |
| `shim/pico/time.h` | `time_us_64()` | Cores only compare *differences* of this counter, so a monotonic dummy is exact. |

The host CMake (`test/host/CMakeLists.txt`) prepends `shim/` to the include path; the
shim dir is never on the firmware include path, so firmware builds are unaffected —
the tree is invisible to the root `CMakeLists.txt`. Two RP2350-only seams
(`nd_watchpoint` DWT registers, the `nd_core1_bridge` cross-core queue) are no-op
stubs in `test/host/host_stubs.c`.

## 7.2 Build & run

```powershell
cmake -S test/host -B build-host
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

Verdicts use the nd-120 `TB_RESULT: PASS` convention (CTest greps stdout — a silent
test can fail silently). Shared `CHECK` / `CHECK_EQ` / `CHECK_STR_EQ` / `TD_DONE`
macros live in `test/host/td_test.h`. The portable cores build exactly as the
firmware builds them (their own tests off; the firmware-layer tests added on top).

The NDDeviceCore library also has its own host suite:
```powershell
cmake -S lib/NDDeviceCore -B lib/NDDeviceCore/build -DNDDEVICECORE_BUILD_TESTS=ON
cmake --build lib/NDDeviceCore/build
ctest --test-dir lib/NDDeviceCore/build --output-on-failure
```

## 7.3 What the firmware host suite covers (41 tests, all `TB_RESULT: PASS`)

The table lists the older tests; `test/host/CMakeLists.txt` holds every one.

| Test | Exercises | Firmware source on host |
|---|---|---|
| `host_spsc` | lock-free cross-core ring: empty/full/FIFO/wrap arithmetic | `src/bus/nd_spsc.h` |
| `host_media` | one image file in one drive only, under every name it has; a refused one leaves the drive as it was | `src/fs/ndm_media.c`, `src/fs/ndm_in_use.c`, FatFs |
| `host_fs_mount` | the SD card is started only while nobody has it mounted | `src/fs/ndm_fs.c` |
| `host_ndmem` | virtual ND memory + the DMA start/poll/busy HAL, bounds → DMA error | `nd_ndmem.c` |
| `host_bus_slave` | the ND-100 bus-slave IOX/IDENT handshake FSM | `nd_bus_slave.c` |
| `host_bus_master` | the DMA bus master FSM vs a BCU+memory model (incl. read skew) | `nd_bus_master.c` |
| `host_bus_master_hal` | a device DMA word through the master into the shared `nd_ndmem` | `nd_bus_master_hal.c`, `nd_bus_master.c`, `nd_ndmem.c` |
| `host_bus_gpio` | the real-pins backend over a 74LVC574 latch model: 3-chunk LE_OUT/OE_IN, `/BD_OE_BUS`, LE_INT, the CAPTURE strobe that fetches the data word of an IOX write (address read first, one strobe, none for a read or a foreign address), IDENT chain block before an interrupt line is asserted, grant chain block before BREQ; the DMA master on the pins against a bus control unit + memory model (read, write, word 0, slow memory, a grant that is not ours at every alignment of BMEM, IOX answered while waiting, BERROR as a level and as a pulse shorter than a poll in the data and in the address phase, a foreign BERROR while waiting, a timeout of a cycle to us, memory that never answers) and the order of BD against the strobes inside a poll; master clear (BMCL~ as a pulse between two polls in the middle of our DMA write with an interrupt line low: all released in that poll, chains open, the word dropped and not requested again; BMCL~ held: nothing goes out, one clear; afterwards a DMA word and an IOX read) | `nd_bus_gpio.c`, `nd_bus_slave.c`, `nd_bus_arbiter.c`, `nd_bus_ident_gate.c`, `nd_bus_grant_gate.c`, `nd_bus_master.c` |
| `host_bus_ident_gate` | the IDENT chain gate: block before asserting, freeze at BAPR, answer or pass on; safety property checked every step | `nd_bus_ident_gate.c` |
| `host_bus_grant_gate` | the DMA grant chain gate: block before BREQ, freeze at BMEM, take or pass on; alone and with the real DMA master behind it vs a BCU+memory model | `nd_bus_grant_gate.c`, `nd_bus_master.c` |
| `host_pio_bus` | the PIO bus engine as pioasm assembles it, in a cycle-accurate PIO model (`pio_sim.c`), driven by the real driver, against the board and the bus timed in picoseconds: DMA cycle time against the 8 µs bus timer, address/data/direction set-up and hold, every latch's set-up and hold, no two drivers on BD or DBUS, grant taken or passed on, bus timeout and the BERROR latch; IOX read and write, cycles for other cards, interrupts and IDENT (answered or passed on, never both, no search cut short) at four bus-loop speeds; CPU cycles while a DMA word waits; memory cycles of the CPU and of another card's DMA to LOKI's own RAM and to other memory; a bus loop that is too slow; an answer that hangs; master clear in our DMA cycle, as a 60 ns pulse between two passes, and held (§7.7). How it works: §7.7. Needs `pioasm`; left out with a warning without it | `nd_bus_engine.pio`, `nd_bus_pio.c`, `nd_bus_slave.c`, `nd_bus_ident_gate.c` |
| `host_pio_devices` | the firmware's real device registry (FAT build, device DMA on the pins) behind the PIO engine, on the same bus model: every IOX port, IDENT, interrupt + IDENT, the `1560&` floppy autoload and the booted program's 1024-word DMA; the `21560&` start of a SCSI disc, with and without SCSI controller 0; a master clear while the floppy's sector read is "on core 0" (devices back to their power-on words, interrupt released, the same command again ends with the right data) and in the middle of its DMA words; register accesses while the disc side is busy for 1 ms; two floppy controllers, the SMD, eight terminals and the printer at work at once; status reads do not wake the disc side, a write does; the real memory card as LOKI's RAM: a floppy command block and its data in it, read back over the bus, and the error code of a wrong word | `nd_bus_pio.c`, `nd_devices.c`, `nd_master_clear.c`, `nd_terminal_backend.c`, `nd_ndmem.c` + NDDeviceCore; storage from `host_storage_stub.c` |
| `host_two_cores` | the bus side and the disc side on two real threads at the same time, with the firmware's own lock: two floppy controllers, the SMD, two HDLC controllers and eight terminals both ways, LOKI's own RAM (the SMD stores into it while the CPU reads and writes it), interrupts and IDENT, commands called off by a device clear in the middle; every word and character checked, at least 40 rounds. `NDM_TWO_CORES_S` sets the seconds (default 2) | `nd_dev_lock.c`, `nd_devices.c`, `nd_ndmem.c` + NDDeviceCore |
| `host_link_hdlc` | the RP2350 end of the HDLC messages against the ESP32's real route: two channels both ways with slow readers, a stopped controller, too long and bad frames, line and ESP lost in the middle of a frame | `ndm_link_hdlc.c`, `nd_hdlc_backend.c`, `ndm_hdlc_route.c` |
| `host_master_clear` | master clear's queue helpers against the genuine NDDeviceCore DMA, storage and character queues (every request dropped as done + error with no callback, a started storage op reported, a character request in flight polled to its end, the same requests submitted again and completed), and the core 1 → core 0 event (one report per clear, none lost, none twice) | `nd_master_clear.c` |
| `host_bus_arbiter` | the ownership arbiter + collision scenarios, invariant every step | `nd_bus_arbiter.c` |
| `host_bus_arbiter_integration` | the arbiter composed with the REAL slave + master | `nd_bus_arbiter.c`, `nd_bus_slave.c`, `nd_bus_master.c` |
| `host_config_cmd` | the configuration logic the firmware runs: boot order (flash, else the SD card, else the factory set and the old `/ndm.cfg`), every `config` command, the flash read-back, the unsaved and restart warnings, floppy swaps, against a fake flash sector, SD card, media layer and console | `ndm_config_cmd.c` (the board half, `ndm_config_fw.c`, is the table in `ndm_config_port.h`) |
| `host_media_parse` | the `/ndm.cfg` line parser | `ndm_media_parse.c` |
| `host_sd_csd` | SD CSD v1/v2 capacity bit-math | `sd_csd.c` |
| `host_sd_proto` | SD-over-SPI init FSM vs a scripted fake card; checksums both ways: a damaged command or block is refused, sent again, and never stored | `sd_proto.c`, `sd_csd.c` |
| `host_intmap` | interrupt_bits → 4-bit sum + lowest level | `nd_intmap.c` |
| `host_dbg_fmt` | the bus-debug event BODY decode (octal, packed fields, IO_OP) | `ndm_dbg_fmt.c` |
| `host_blockcache` | the PSRAM cache: LRU, hit/miss, write-through, per-unit keying, eviction, range-span, invalidate | `ndm_blockcache.c` |
| `host_dispatch` | the device registry + `nd_devices_dispatch()`: address claim, response class, interrupt aggregation, IDENT — real LP + terminal cores | `nd_devices.c`, `nd_terminal_backend.c` |
| `host_bus_integration` | full path: `nd_bus_slave` → registry adapter → real cores | `nd_bus_slave.c`, `nd_devices.c`, `nd_terminal_backend.c` |

Plus the NDDeviceCore suite (`test_multicontroller.c` enforces the shared-engine
single-master + no-cross-contamination invariants; `test_smd.c`, `test_floppy_dma.c`,
etc.).

## 7.4 Roadmap — what to lift next

Each item: **extract the pure function** from a file that fuses logic with hardware,
then host-test the extracted function; the on-device caller must end up calling that
exact function (else the test proves a copy). Additive — a new `ndm_host_test(...)`
line. Done so far: the bus protocol decode (→ `nd_bus_slave.c`, ✅), the SD/MMC init
FSM (→ `sd_proto.c`, ✅ — confirmed byte-identical on real hardware), the `/ndm.cfg`
parse (→ `ndm_media_parse.c`, ✅), the debug event format (→ `ndm_dbg_fmt.c`, ✅), the
interrupt-level pack (→ `nd_intmap.c`, ✅), the block cache (→ `ndm_blockcache.c`, ✅), the
configuration logic (→ `ndm_config_cmd.c` behind the board table `ndm_config_port.h`, ✅).

**Not built by any host test yet** (counted from `test/host/CMakeLists.txt`, comments left out).
Each needs the same split: the logic into a file the host builds, the board calls behind a
table or the existing shim.

| File | Lines | What blocks a host build |
|---|---|---|
| `src/dbg/ndm_dbg.c` | 2196 | the debug console: FreeRTOS, printf, the bus capture ring |
| `src/app/dos.c` | 1129 | the SD card commands: FatFs and the console |
| `src/ndfs/ndm_ndfs.c` | 871 | NDFS image reading: FatFs files |
| `src/app/hwtest.c` | 828 | the board self-test: pins and PIO (stays on the board; its checks can be split out) |
| `src/link/ndm_link_spi.c` | 578 | the ESP32 SPI link: SPI, DMA, GPIO, FreeRTOS |
| `src/fs/ndm_media.c` | 542 | the image table: FatFs files, a FreeRTOS lock |
| `src/app/commands.c` | 496 | the console command table: printf and every subsystem |
| `src/hal/rp2350-card/nd_bus_pio_hw.c` | 407 | PIO and DMA set-up on the chip (board only) |
| `src/bus/nd_busloop.c` | 368 | the core-1 bus loop: FreeRTOS task body |
| `src/app/floppy_cmd.c` | 303 | floppy console commands: the media layer and printf |
| `src/dbg/ndm_dbglog.c` | 285 | the debug log: FreeRTOS, flash settings |
| `src/bus/nd_memcard_psram.c` | 269 | memory-card words in PSRAM: the QSPI memory |
| `src/main.c` | 229 | start-up order (board only) |
| `src/link/ndm_char_ports.c` | 226 | terminal ports over the link: FreeRTOS queues |
| `src/ndfs/ndm_psram_heap.c` | 210 | a heap in PSRAM: the QSPI memory |
| `src/bus/nd_watchpoint.c` | 197 | bus watchpoints: the capture ring |
| `src/fs/sd_spi.c` | 183 | the SPI byte transport for the SD card (board only) |
| `src/app/console.c` | 165 | the USB console line editor: stdio |
| `src/app/chipinfo.c` | 162 | chip id and clocks (board only) |
| `src/app/timekeep.c` | 144 | the clock: the RTC |
| `src/app/ndm_led.c` | 142 | the status LED: GPIO and a timer |
| `src/bus/nd_bus_virtual.c` | 126 | the virtual bus backend: FreeRTOS |
| `src/app/ndm_settings.c` | 113 | debug settings in flash: the flash sector |
| `src/fs/ff_diskio.c` | 108 | FatFs disc glue (board only) |
| `src/hal/rig-tang/bus_hal.c`, `src/hal/rp2350-card/bus_hal.c` | 117 | board pin tables |
| `src/fs/ndm_fs.c` | 54 | SD card mount |
| `src/bus/ndm_buscmd.c` | 40 | a console command |
| `src/app/buildinfo.c` | 36 | the build stamp |

The "what blocks" column is read from each file's `#include` lines, not from a build attempt.

Two results from that work, carried over from the removed `HOST-TESTABILITY.md`:

- **The bus protocol decode** (item 1) was moved out of the hand-written `gpio_sample()` in
  `nd_bus_gpio.c` into `src/bus/nd_bus_slave.c`, a port of the checked `NDBus.cpp` /
  `ND_BUS_SLAVE.v` handshake (a multi-edge state machine that fetches read data at BINACK, not
  a single `classify()`). The move fixed three bugs the old `gpio_sample()` had: the bus
  inversion was missing, the direction came from `/BINPUT` instead of the address LSB, and the
  IDENT level was taken with `& 0x3F` instead of the 004/011/022/043 table. Tested by
  `host_bus_slave` and `host_bus_integration`. The input-latch capture timing (address phase vs
  data phase) is still `TODO(hw)` for the rig.
- **The SD init state machine** (item 2) was lifted unchanged into `src/fs/sd_proto.c` behind a
  byte-transport table, tested by `host_sd_proto` against a scripted fake card. On the A2 bench
  board (2026-07-30) `dos` then reported CARD SDHC/SDXC, CAPACITY 29.72 GB (62333952 sectors),
  FAT32 mounted with the right label, serial and free/total — the real SPI path works end to
  end. The board's SD is SPI 1-bit only (see the `sd_spi.h` header).

### The nd-120 seam gate

The C device cores are also run against the real CPU-side bus RTL: in the nd-120 repo,
`Verilog/ND-BUS-DEVICES/BUS-IF/gate/` drives `ND_BUS_SLAVE.v` from the CPU side and bridges its
device side to a real `nd_lineprinter` core. Its README states "`make` prints
`TB_RESULT: PASS` (6/6)" and that the gate is not registered in nd-120's test registry. First
commit `56512bb` (branch `nd-bus-seam-gate` in the removed July handoff note).
Remaining: a full virtual-bus loop on the host (the task body is still FreeRTOS-bound;
its core `sample() → nd_devices_dispatch() → drive()` could run as a plain drain loop
over a scripted transport, extending `host_dispatch`).

## 7.5 Guard rails

- Keep the shim **minimal and faithful.** A shim that lies (a `time_us_64` that wraps,
  a `__dmb` that reorders) produces host-green / hardware-red — worse than no test.
  Every shim's fidelity argument is documented (§7.1).
- Host tests are a **separate CMake project** — never let them creep into the firmware
  target or add host-only `#ifdef`s to firmware source. The whole point is that the
  *same* bytes compile both ways.

## 7.6 Hardware-in-the-loop (HIL)

A green host + Verilator result does NOT imply a green HIL result (the cross-core race
in GAP B, chapter 3, is exactly the kind of bug only HIL exposes). On the board:

- **The integrity `soak`** (`dos soak [min] [ctrl] [unit]`, chapter 3) — the strongest
  HIL check: baseline whole-file CRC, a churned+restored scratch window with per-op
  coherency + periodic durability re-reads, eviction double-read consistency, then a
  final CRC that must equal the baseline (file byte-identical). **10 min on the 75 MB
  SMD image = 30 998 writes / 92 994 reads, 0 fails, CRC `a0127939` == `a0127939`.**
- **The cache `bench`** (`dos bench`, chapter 3) — cold/warm/bypass timing;
  warm 20.3 MB/s vs bypass 1.8 MB/s = 11.2×.
- **The concurrency soak** — interleaved `smdtest`/`floppytest`/`smdwrite` for ≥10 min
  through the one shared bus master (GAP A); 12-min run clean, GUARD clean, core-1
  heartbeat monotonic.
- **The GAP-B `stress`** — tight floppy-DMA re-launch, tens of millions of iterations,
  GUARD clean, DWT watchpoint on `_head/_tail` silent.

The general HIL loop is: flash `build/ndmodule.uf2` (BOOTSEL / `picotool load -fx`),
drive the console over USB-CDC, and watch `info` (heartbeat, GUARD, WATCHPT, FAULT,
`BCACHE`). **Never reset a running board without permission** — ask for BOOTSEL.

## 7.7 How the PIO bus engine test works (`host_pio_bus`)

The other host tests call a C function and check what it returns. This one is different: it
runs the PIO programs themselves, with the real driver on top, against a model of the board and
of the ND-100 bus, and it keeps time. It is all in `test/host/test_pio_bus.c` (about 2 900
lines) and `test/host/pio_sim.c`. **It runs on the PC only. It is a simulation.**

### The three parts

```
   the real driver                the PIO programs               a model of the board
   src/bus/nd_bus_pio.c           src/bus/nd_bus_engine.pio      and of the ND-100 bus
   compiled for the PC,           assembled by pioasm into       (test_pio_bus.c),
   unchanged                      the chip's instruction words   time in picoseconds
          |                                |                              |
          |  FIFOs, flags, pins            |  pin levels                  |
          +------- nd_bus_pio_ll ----------+----------- pads -------------+
                                    PIO simulator
                                    (pio_sim.c), one
                                    clock cycle per step
```

1. **The PIO programs as machine code.** The build runs `pioasm`, the assembler of the pico-sdk,
   on `nd_bus_engine.pio`. The test includes the header it writes, so what runs is the same 16-bit
   instruction words the RP2350 would get, not a re-typed copy.
2. **A PIO simulator** (`pio_sim.c`) executes those words one system-clock cycle at a time
   (6.667 ns at 150 MHz). It models three PIO blocks of four state machines, their pin windows
   (`GPIOBASE` 0 or 16), the FIFOs, the IRQ flags within a block and to the next and previous
   block, side-set, delays, `out exec` and autopull, and the two-stage input synchroniser. On
   anything it does not model it stops the test with an error; it never silently does nothing.
3. **The real driver.** `nd_bus_pio.c` reaches the PIO only through the small interface
   `nd_bus_pio_ll` (put a word into a FIFO, take one out, restart a state machine, read a flag,
   read a pin). In the test that interface is nine short functions over the simulator; on the
   board it is `src/hal/rp2350-card/nd_bus_pio_hw.c`. The driver itself is the same file.
4. **The board and the bus.** Every chip between a PIO pin and a bus line is a few lines of C
   with a delay: the 74LVC574A latches, the 74LVT16245B BD drivers, the inverter-and-MOSFET
   strobe drivers, the two chain gates of U14, the XOR that makes the latch clock, the 74LVC14A
   receivers. On the other side of the bus sit a bus control unit, a memory, a CPU that runs IOX
   and IDENT cycles, and a card behind LOKI in both daisy chains.

### How time passes

The PIO moves in clock cycles; the board and the bus move in picoseconds, as a list of events
("line BAPR goes low at 18 554.4 ns"). One step of the test (`tick()`) is:

1. run every event that is due before the next clock edge;
2. if it is the bus task's turn, run one pass of the bus loop (`poll_driver()`); if an interrupt
   cause has been there for `g_irq_latency` cycles (75 = 0.5 µs), run the driver's interrupt
   (`nd_bus_pio_event()`), also in the middle of a pass that takes time;
3. hand the simulator the level of every pin at that clock edge and run one cycle;
4. for every pin the PIO changed, add an event: that pin changes one cycle later plus the pad
   delay, and from there the chip behind it adds its own delay.

"The bus task's turn" comes every N cycles, and N is a test parameter: from 8 cycles (0.05 µs
per pass) to 300 (2 µs), The answers may not depend on it. For the case where the interrupt
is too slow `g_irq_latency` is 450 to 700. On the board
the driver takes time itself; in the test one pass happens in an instant.

### Delays

Each chip delay is a range, minimum to maximum, from the datasheets
(`docs/HARDWARE.md (was CHIP-SELECTION.md)`), or assumed where the table has no figure; the list is at the
top of `test_pio_bus.c`. A run fixes each delay once (`world_reset()`): all minimum, all maximum,
the middle, or each drawn at random from a seed. The phase of the system clock against the bus is
moved as well. The same holds for the machine side: how long the bus control unit, memory and
the CPU take is a range too, wide on purpose, because ND gives few figures.

Two facts about the PIO are parameters for the same reason: the input synchroniser is run with 2
and with 3 stages, and an IRQ flag is seen 1 and 2 cycles after it is set. A program that only
works for one of them fails.

### What is checked, and where

There are two kinds of check.

**Rules, checked by the model itself, at the moment they are broken.** The model calls
`violation()` with a sentence and the time; the test fails if the count is not zero at the end of
a run and prints the first one. There are 42 such rules, for example:

| Kind | Rules |
|---|---|
| Two drivers | BD driven by LOKI and somebody else; DBUS driven by the PIO and a latch; two latches on DBUS |
| Latch timing | DBUS or BD changing less than 2 ns before or after a latch is clocked |
| What memory needs (DMA) | address 40 ns before and 50 ns after BAPR falls; BINPUT 20 ns before BAPR; write data 40 ns before BDAP and held until BDRY; BDAP not while BAPR is low |
| What the CPU needs (IOX, IDENT) | answer on BD 40 ns before BDRY; BD not changing while the CPU takes it; BDRY held until the strobe goes high |
| Nothing out of turn | BDRY only with BIOXE or BINIDENT low; BAPR and BDAP only with a grant; BD drivers only with a grant, a BINACK, or a search stopped at us |
| The chains | a grant or a search never cut short; never taken and passed on; an interrupt line never low before C has asked for the IDENT chain block; the IDENT chain changes only within 80 ns after a BAPR falling edge, is never blocked while BINIDENT is low, and opens outside an edge only in a search that stopped at us; 90 ns after every BAPR edge it is what C asked for before that edge |

**Results, checked by the test** (`CHECK`): memory got the right address, direction and data;
the CPU got the right word or ident code; the device was read or written exactly once; the
interrupt lines are what they should be; nothing of ours is left on the bus (`all_idle()`); the
driver's counters are right and it had nothing to recover from.

### The scenarios

| Function | What it runs |
|---|---|
| `test_simulator` | the simulator against itself: small hand-assembled programs whose pin timing is known from the datasheet (delay, synchroniser, IRQ flags to the next and previous block, FIFOs, `out exec`, autopull, `mov status`) |
| `test_sizes` | each block's programs fit in 32 instructions |
| `test_words`, `test_burst` | 2 176 single DMA words at every delay corner and at random, then 12 in a row, once back to back and once with CPU memory cycles between them |
| `test_foreign_rounds` | a DMA round meant for the card behind us, started at 467 moments around our own request, for nine BMEM-to-grant delays |
| `test_dma_timeout`, `test_dma_stuck` | memory that never answers, with and without the CPU's bus timer; a BERROR before and during our cycle |
| `test_slave` | one long run of everything a slave does (14 CPU cycles, 3 DMA words), at four loop speeds and 20 sets of delays |
| `test_interlock` | a cycle for another card that ends just before our grant; and a latch read put into the PIO by hand at every 3 ns around our DMA cycle |
| `test_ident_race` | the card behind us is flagged and the CPU searches; we raise the same level at 141 moments before, during and after |
| `test_ident_slow_bus` | the same on a slow bus: the search reaches our slot 0.8 µs or 1.2 µs after BAPR rises; we raise level 12 at 121 moments from before BAPR through the pulse and the gap into the search, at three loop speeds; who answers must follow from what C had asked for at the search's BAPR edge |
| `test_dma_during_cycle` | a DMA word asked for at every 23 ns through an IOX read, an IOX write and an IDENT to us |
| `test_cpu_gives_up`, `test_script_abort` | the interrupt far too slow; a CPU that never gives BINACK |
| `test_master_clear` | BMCL~ in the middle of our DMA read with BINT12 low (everything released within 1 µs, the word dropped, the bus loop told once; afterwards an IOX read, a write, an interrupt + IDENT and a DMA word); a 60 ns BMCL~ pulse with one pass every 2 µs (caught by the pad latch); BMCL~ held for 12 µs while an interrupt and a DMA word are asked for (nothing goes out until it is released, then both do). The test plays BMCL~ itself: the bus model's CPU does not clear its own state |

The sweeps are the point. A fault in bus timing usually shows only when two things happen within
a few nanoseconds of each other, so each scenario is repeated with one event moved in small steps
across the other.

### Reading a failure

A failed check prints its sentence. A failed sweep also prints the first few runs that went
wrong, with the moment, the delays' seed, what memory or the CPU saw, and the first rule that was
broken with its time in ns. To see more, put a `printf` of `W.now` into `set_line()` (every
change of a bus line goes through it) and run that one case.

### How the test was checked

A test that passes proves little until it has been seen to fail on a known fault. So 23 copies of
the code were made, each with one fault put in on purpose, and the test was run on each. All 23
made it fail (last run against commit `1b5ce86`, before the driver was moved by interrupts). On
2026-12-29 each of the five interrupt causes was taken away in turn: each made a test fail. The same day,
after the split in bus side and disc side, seven more faults: DMA words not started by the interrupt, no
device reset in the interrupt, interrupt lines not asked for, reads to the wrong controller, terminals on
one line, a dropped DMA word that never ends, no lock in the disc side: each made `host_pio_devices` fail. Nothing in the repo is broken: the copies were
thrown away.

| # | Where | Fault put in | Check that fails |
|---|---|---|---|
| 1 | `ndb_cgate` | `wait 0 irq next 5` replaced by `nop`: C's commands are not held back during our DMA cycle | interlock |
| 2 | `ndb_dma_cycle` | `wait 0 irq next 6` replaced by `nop`: the cycle does not wait for a running command | interlock |
| 3 | `ndb_ichain` | `jmp pin edge` changed to `jmp edge`: the wish applied at once, no BAPR edge waited for | DMA corners, slave (*) |
| 4 | `ndb_ichain` | `jmp pin bapr_low` replaced by `nop`: applied all through the BAPR pulse, not at its edge | IDENT race, slow bus (*) |
| 5 | `ndb_ichain` | `pull noblock` + `mov x, osr` in the edge wait replaced by `nop`s: a wish is taken only while BAPR is low | DMA corners, slave (*) |
| 6 | `ndb_dbus` | `irq clear 7` replaced by `nop` | DMA corners |
| 7 | `ndb_dbus` | the wait before reading U1 cut from `[5]` to `[1]` | DMA corners |
| 8 | `ndb_dma_cycle` | `irq next set 1` replaced by `nop`: a read never clocks the word in | DMA corners |
| 9 | `ndb_dma_cycle` | both `[7]` delays of the BAPR pulse removed | DMA corners |
| 10 | `ndb_grant` | `jmp x-- watch` after the chain block replaced by `nop`: BMEM is not looked at again | foreign round |
| 11 | read script | the wait for BINACK replaced by a no-op | slave |
| 12 | IDENT script | the two delays between "BD drivers on" and BDRY removed | slave |
| 13 | write script | the wait for BIOXE high replaced by a no-op | slave |
| 14 | `mask_write()` | X of `ndb_dbus` not loaded with a new mask | DMA corners |
| 15 | `queue_answer()` | with a DMA word queued, the answer is put behind it | slave |
| 16 | `SL_IOX_ADDR` | the check "BIOXE low through the read and now" switched off | too slow (read) |
| 17 | `SL_IDENT_ADDR` | the answer started in the same pass as the mask write | slave |
| 18 | `SL_IDENT_ADDR` | a search that is not ours is opened at the next BAPR edge (`chain_apply(false)`) instead of at once (`chain_open_now()`) | slave (*) |
| 19 | `script_finished()` | `engine_reset()` removed: a hanging answer is never taken back | hung answer |
| 20 | `iox_look_again()` | the latches are not read again while BIOXE stays low | slave |
| 21 | `dma_service()` | the BERROR flag ignored | DMA timeout |
| 22 | `SL_IDENT_ADDR` | the device's dropped request is not taken out of the interrupt mask | slave |
| 23 | `SL_IOX_DATA` | the check "BIOXE still low" switched off | too slow (write) |

(*) Rows 3, 4, 5 and 18 were rewritten when the chain rule changed from "block after 320 ns of a
quiet bus" to "change only at a BAPR~ falling edge", and were run against that change; the other
rows are from the run against `1b5ce86`.

To repeat one: make the change in `src/bus/nd_bus_engine.pio` or `src/bus/nd_bus_pio.c`, run
`ctest --test-dir build-host -R host_pio_bus --output-on-failure`, expect `TB_RESULT: FAIL`, and
undo the change with `git checkout`. There is no script for this in the repo. When the programs
or the driver change, do it again for the lines that changed. It pays: seven faults put in while
this test was written were NOT caught at first. For five of them the test was missing a case,
which was added (the forced latch read in `test_interlock`, the slow card in `test_ident_race`,
the two placed cases in `test_cpu_gives_up`). For the other two the code they removed turned out
to do nothing, and it was taken out.

### What this test does not prove

- **The PIO simulator is not the chip.** It is written from the RP2350 datasheet. Where the
  datasheet leaves room (synchroniser, flag timing) both readings are run, but a real difference
  between the simulator and the chip would not show here.
- **The bus model is built on assumed figures** wherever ND gives none: how soon the grant follows
  BMEM, how long memory holds read data, how soon a search follows its BAPR. They are listed in
  `docs/PIO-BUS-ENGINE.md` under "What the models assume" and "Open points".
- **`nd_bus_pio_hw.c` is compiled, never executed.** It sets up the real pins and state machines.
  Its pin mappings were written to match `pio_setup()` in the test, by hand; nothing checks that
  they do.
- The test only shows what happens for a given time per interrupt; 0.5 µs is assumed.
  **A pass of the bus loop, measured on the first rev1 board, 2026-12-28** (console `buspass`; build without
  real bus pins, so the time to read the PIO is not in it): about 1.9 µs on average and 2.8 µs at most, also
  during SD card and FTP work. **During disc commands**
  (256 words, 20 commands of each kind): at most 9.5 µs with a floppy, 11.9 µs for an SMD read and
  10.3 µs for an SMD write, one such pass per command: the one in which the command is started. Of
  that, about 2.3 µs is the log of the simulated bus, which the real bus does not have. The end of a
  disc read, 30 µs of work in one step before, now takes 2 µs: the controllers in NDDeviceCore turn
  the bytes around one word at a time, as the words pass. The longest single
  piece of disc work has its own line in `buspass` since 2026-12-29: at most 4.8 µs with a floppy and 3.5 µs
  with the SMD. The bus does not wait for it. The Winchester, measured
  the same day over the simulated bus: no register access longer than 4.2 µs while it read and wrote.
- **No analogue effects.** Lines switch at once after their delay: no ringing, no slow edges, no
  reflections from the backplane.
- **One CPU model.** Its timing ranges are wide, but it is one reading of the ND-100 bus.
- **Master clear: only LOKI's side.** The model's CPU and bus control unit do not take part in a
  master clear; the test drives BMCL~ and lets the model's bus timer end the round that was cut.
  What a real ND does on the bus around BMCL~ (how long it is, whether a cycle can still be
  running) is not known from ND's documents.
- **Only the programs and the driver are in the test.** The bus loop that calls the driver
  (`nd_busloop.c`), the devices behind it (`nd_devices.c`) and a device's DMA engine are not: the
  test has a small device of its own and calls the driver itself.

So: it proves the logic and the timing of the programs and the driver against these models, and
nothing about hardware. What comes after it is in §7.8.

## 7.8 The first tests of the PIO bus engine on hardware

§7.7 is a simulation. This section is the order in which the engine meets hardware: what each
step needs, what to look at, and what it can and cannot show. **None of it has been done
(2026-12-02).** Stop at the first thing that is wrong; a later step does not make up for an
earlier one.

### Where things stand

| Thing | State |
|---|---|
| Firmware with the engine | builds without warnings with `-DNDM_BUS_PIO=ON`, and with `-DNDM_DMA_VIA_PINS=ON` on top. Never run. |
| Olimex RP2350-PICO2-BB48R | on the bench (`docs/FACTS-AND-SOURCES.md`, bench section) |
| Reading the counters | **missing.** `nd_bus_pio_get_stats()` and `nd_busloop_pass_max_us()` exist, but no console command prints them. Step 1 needs one. |
| Tang Nano 20K rig | 33 wires (nd-120 repo, `Verilog/fpga/tang-nano-20k/rig/WIRING-AND-BRINGUP-PLAN.md` and `wiredef.json`, the same pin pairs as `docs/design/nd120_tang20k_rig.cst` here). nd-120 now has a rig top with the CPU core and a model of LOKI's glue chips (`nd120_rig_card.v`, `make RIG=1`, `gowin_build.ps1 -Rig`); nothing is wired or run on hardware yet. `docs/design/nd120_tang20k_rig.v` here is a skeleton without a CPU. |
| LOKI rev1 board | not made: the PCB still has to be brought in line with the schematic |

### Step 1 - the module alone

**Shows:** that `nd_bus_pio_hw.c` connects each program to the pins the test assumed (`pio_setup()`
in `test_pio_bus.c`; nothing checks that today), that the chip runs the programs the way
`pio_sim.c` does, and how long a pass of the bus loop is. **Shows nothing about the bus.**

Set-up:

- The module on USB, nothing else connected.
- Eleven pins are inputs with no pull resistor, because on the board each is driven by a
  74LVC14A. Left open they float. Tie each to GND, which means "line not asserted": GPIO20-23
  and GPIO33-39.
- A logic analyser or a scope on the output pins. One PIO step is 6.67 ns. To tell single steps
  apart the instrument has to sample at 500 MS/s or more; at 100 MS/s a time is good to about
  10 ns. The `LE_INT` pulses (GPIO3) are ONE step wide: a slow analyser does not see them at
  all, so use a scope for that pin.

| # | Do | Expect |
|---|---|---|
| 1 | Reset, and record the output pins until the console prompt | No output pin makes a pulse on the way. At rest: GPIO41-45 high (BAPR, BDRY, BINPUT, BDAP, BREQ released), GPIO32 high (BD drivers off), GPIO26-28 high (input latches off DBUS), GPIO29-31 low, GPIO46 and GPIO47 low (both chains pass), GPIO12-19 not driven. GPIO3 high all the time, before the engine runs (the module's 2.2 kΩ) and after (the engine rests it high): no edge on it at reset or start. GPIO40 (`OE_INT`) high, then low 50 µs after the engine starts. |
| 2 | In the same recording, the moment the engine starts | One `ndb_dbus` operation, the driver writing "no interrupt" into U16: DBUS is driven for about 5 steps with two LOW pulses of one step each on `LE_INT`; then GPIO26 low for 7 steps, GPIO26-28 all high for 2 steps, GPIO27 low for 7 steps. (Counts read from the listing in `nd_bus_engine.pio`.) |
| 3 | Read `nd_busloop_pass_max_us()` after a minute | Under 2. It counts whole microseconds, so 1 or 2 is good. The answers no longer depend on it, only on the longest piece of device work (`docs/PIO-BUS-ENGINE.md`, "The interrupts"). Idle is the best case: the figure has to be read again in step 2 with devices busy. |

More than this cannot be started on a module alone. In a build with a real-pins backend the
bus loop does not serve the console's `iox` and `ident` (it polls the pins instead of the virtual
harness), so no device can be made to raise an interrupt or to ask for a DMA word. An answer or
a DMA cycle needs a partner on the pins: step 2.

One thing would be possible with wires and no partner, if a console command asked for one DMA
word (there is none): every wait in `ndb_grant` and `ndb_dma_cycle` is on a level, so BMEM, the
grant and BDRY can be given by hand, in that order, by touching GPIO33, GPIO37 and GPIO23 to
3.3 V. The whole cycle then appears on the output pins at its real speed, for example BD drivers
on 8 steps (53 ns) before BAPR goes low, and BAPR low for 16 steps (107 ns). A hand is slower
than the 4 096 passes the driver waits for the end of a cycle, so the word ends as "given up"
(`dma_stuck` = 1) with everything released, which is itself one of the cases to see.

### Step 2 - the Tang rig

**Shows:** the whole protocol against a CPU and a memory that somebody else wrote (the ND-120
Verilog), over real wires: IOX read and write, interrupts and IDENT, DMA, and all of them mixed.
**Does not show:** 5 V, the bus drivers, the termination, the backplane.

What has to exist first:

1. **The rig itself.** The gateware (nd-120 repo) with the ND-120 and a model of LOKI's glue
   chips, and the wires, checked with the wiring test of the plan named above.
2. **A model of the board as it is now.** Since 2026-12-02 the skeleton here
   (`nd120_tang20k_rig.v` and `.cst`) and the wire list in nd-120 (`wiredef.json`, now 33 wires: /OE_INT on ball 80 to GPIO40 was added after this list was written)
   have the bus inputs inverted (at the module 1 = asserted, as behind the 74LVC14A),
   `LE_INT` on GPIO3 and a wire for BERROR (ball 85 to GPIO39). Still missing for the engine:
   the latch clock as `BAPR_IN xor CAPTURE`, with CAPTURE = bit 5 of U16; and wires for
   `OE_INT` (GPIO40) and the two chain enables (GPIO46, GPIO47), with a card modelled behind
   LOKI if the chains are to be tested. That is three signals for the one spare ball left
   (80): to be decided.
3. **The bus at its real speed.** Every time in the programs is a count of 6.67 ns steps. If the
   ND-120 on the Tang runs slower than the real 39.3216 MHz, the search comes later after its
   BAPR. `ndb_ichain` no longer minds that (it changes the chain only at a BAPR edge; simulated
   with the search 0.8 µs and 1.2 µs after BAPR), but the other counts in the programs still assume
   the real speed. The polled backend (`nd_bus_gpio.c`) is the one for a slow-clocked rig.
4. **Two things the ND-120 Verilog will do** (read from its sources, 2026-12-02; they are in the
   FPGA model, whether the real board does the same is not known):
   - In a DMA read the model takes the word off BD one clock (25 ns) after BDRY falls; the real
     board is designed to hold it while BDAP is low. LOKI clocks the word in up to 119 ns after
     BDRY, so on the rig a DMA read returns 0 until one side is changed (nd-120:
     `Verilog/ND-BUS-DEVICES/DMA/circuit/ND_DMA_MASTER.v`, the comment at `ST_DATA`).
   - A new request right after the previous DMA cycle is granted but its read is lost; the
     nd-120 DMA master waits 32 clocks (0.81 µs) after BDRY is high before the next BREQ (same
     file, `MIN_GAP_TICKS`). LOKI has no fixed wait there, only what the bus loop takes.

Order on the rig, each with the counters read before and after:

| # | Case | Passed when |
|---|---|---|
| 1 | The machine runs with LOKI connected and no device in use | it runs as without LOKI; LOKI drives nothing |
| 2 | IOX read and IOX write to a LOKI register | right data both ways; `iox_answered` counts each one |
| 3 | An interrupt, then the CPU's IDENT | the line goes low only after `OE_DAISY_IDENT` is high; right ident code; the line is released with the answer; `ident_answered` +1 |
| 4 | One DMA write, then one DMA read of the same word | the word is in the machine's memory and comes back; `dma_words` +2 |
| 5 | A whole transfer (a floppy or disk block) | data identical; no counter of the last row moves |
| 6 | A DMA transfer while the CPU does IOX to LOKI | both right |
| 7 | An address nobody answers, so the CPU's bus timer fires in our DMA cycle | `dma_berror` +1, everything released, next word clean |
| - | In all of them | `stale_cycles`, `cmd_timeouts`, `script_aborts` and `dma_stuck` stay 0, and `nd_busloop_pass_max_us()` stays under 2 |

### Step 3 - the LOKI board on the bench, no machine

**Shows:** what neither the simulation nor the Tang can: the chips, at 5 V, into ND's load.

- Each bus driver into the load of a terminated line (control lines 90 Ω to +5 V and 195 Ω to
  GND, BD 110 Ω and 165 Ω: both ends of the backplane together): low level 0.5 V or less, and
  the edges. The figures and the reasons are in `docs/BUS-INTERFACE-HW.md (was BUS-DRIVE-REVIEW.md)`.
- The latch clock: U1-U3 take BD on a BAPR edge and on a CAPTURE strobe, and on nothing else.
- Both chain gates: pass with the enable low, block with it high, and pass while the RP2350 is
  in reset or has no firmware (U14 runs on the backplane's +5 V, `docs/HARDWARE.md (was CHIP-SELECTION.md)`).
- The rest level of `LE_INT` and of every enable while the RP2350 is in reset: no bus driver on.
- Then steps 1 and 2 of this section again, now through the real chips.

### Step 4 - a real machine

1. LOKI goes in as the **last card of both chains**, with no card behind it. A grant or a
   search cut short (open points 3 and 4) then hurts nobody, and a fault in a chain gate cannot
   take another card's interrupt away.
2. No LOKI device on an address or ident code that a card in the machine already uses: two
   cards answering one IOX fight on BD and BDRY.
3. Logic analyser on J8 (the control lines; BD is not on it, so a BD timing needs a probe on a
   BD pin of J1).
4. The same seven cases as on the rig, in the same order. The first one is the important one: the
   machine must boot and run with LOKI in the slot doing nothing.
5. ND-100 or ND-120: the bus timer is 8 µs on an ND-100 (ND-06.016.01) and 19.5 to 32.5 µs on an
   ND-120, so an answer that is good enough for an ND-120 can still be too slow for
   an ND-100.

### The figures to compare

What LOKI does, from the simulation (`docs/PIO-BUS-ENGINE.md`), against what to measure:

| What | Simulation | Has to be |
|---|---|---|
| DMA: BMEM falls to BDRY falls | 1.03 µs at most | under the bus timer |
| DMA: grant at our slot to BDAP falls | 0.53-0.65 µs | - |
| DMA: address on BD before / after BAPR falls | 50 ns / 146 ns | 40 ns / 50 ns at least |
| DMA: BAPR low | 83-159 ns | - |
| DMA: write data on BD before BDAP falls | 50 ns | 40 ns at least |
| DMA read: word taken after BDRY falls | 119 ns at most | memory must hold it that long |
| IOX read: BAPR falls to our BDRY falls | 1.84 µs at most (0.5 µs per interrupt assumed) | under the bus timer |
| IOX write / IDENT: the same | 2.22 µs / 2.41 µs at most (the same) | under the bus timer |
| Answer on BD before our BDRY falls | 122 ns at least | 40 ns at least |
| BDRY let go after BIOXE or BINIDENT rises | 107 ns at most | - |
| IDENT chain changes after a BAPR falling edge | within 80 ns (checked), only then | before the search reaches our slot |

What an ND-120 CPU does, from its Verilog (nd-120 repo, `Verilog/docs/nd-bus-interface-3202d.md`
and the recorded cycles in `Verilog/docs/bus-cycles/`). That simulation has no gate delays, so
every figure is a whole number of 25.43 ns clocks and the real board adds some tens of ns:

| What | ND-120 |
|---|---|
| BAPR low in an IOX or IDENT | 51 ns |
| Address on BD before BAPR falls / after it falls | 51 ns / 76 ns |
| BAPR falls to BIOXE falls, and to the IDENT search leaving the CPU | 153 ns |
| BINACK falls after BINPUT | 51-76 ns; the CPU is off BD one clock earlier |
| BIOXE or the search high again after BDRY falls | 25-51 ns |
| BMEM falls to the grant leaving the CPU | 76-127 ns |
| Grant taken back after BDRY falls | 25 ns |
| Next cycle after BDRY is high | 76 ns at the earliest; 1.6 µs seen between two IOX instructions |
| Refresh: BMEM low with a BDRY pulse, no BAPR | every 13.02 µs |
| Bus timer: BERROR and BDRY low together | 19.5-32.5 µs after the cycle began, for 25-76 ns |

### What to write down

For every step: the firmware commit, the counters before and after, the longest pass, and the
recordings. A figure that differs from the tables goes into "What the models assume" or "Open
points" of `docs/PIO-BUS-ENGINE.md`, and into the model in `test_pio_bus.c`, so that the
simulation is run again with the real figure.

## 7.9 The memory card test build: every driver running from SRAM

LOKI as an ND memory card keeps the ND words in the module's PSRAM. Flash and PSRAM share the one
QSPI memory bus, so a flash fetch on either core can hold up a PSRAM access that a memory cycle is
waiting for. The test build therefore runs the whole firmware from SRAM, with the memory card,
floppy, SMD and terminal drivers all built in.

**Build** (a separate build folder; nothing else changes, `NDM_ENABLE_MEMCARD` is on by default, `NDM_RUN_FROM_RAM` is not):

```powershell
cmake -S . -B build-ram -G Ninja -DCMAKE_BUILD_TYPE=Debug -DNDM_ENABLE_MEMCARD=ON -DNDM_RUN_FROM_RAM=ON
& "$env:USERPROFILE/.pico-sdk/ninja/v1.13.2/ninja.exe" -C build-ram
```

- `NDM_ENABLE_MEMCARD` builds the NDDeviceCore memory-card core (`nd_memcard`: ND ECC, ECCR at IOX
  100115) with 1M words (2 MB of ND memory) in PSRAM, kept as 3 bytes a word (3 MB). Start and size come from the configuration
  (`config memory <start> <size>`, off by default). It registers the card for its ECCR write and
  adds the console command `memcard` (advanced).
- `NDM_RUN_FROM_RAM` uses pico-sdk's `copy_to_ram` binary type: the boot copies the image into
  SRAM and nothing is fetched from flash while running.

**Check at every link.** With `NDM_RUN_FROM_RAM` the build runs `tools/check_ram_image.py` on the
image and fails if it does not pass. It checks that:
- no firmware function is in flash; only `.flashtext` (the boot entry, the copy loop, the default
  "unhandled interrupt" stubs) may be there, at most 1 KB;
- the memory card, floppy, SMD, terminal and bus-loop code is linked and in SRAM;
- main SRAM (512 KB) keeps at least 16 KB free, and PSRAM fits.

The script runs on any ELF: `python tools/check_ram_image.py build-ram/ndmodule.elf`. A normal
flash build fails it (code in flash, the memory card missing), which is how the check was shown
to fail.

Measured on the first build (host tools only, no board): 446,408 of 524,288 bytes of main SRAM used
(76 KB free), 492 bytes left in flash, 7.375 MB of the 8 MB PSRAM used.

**On the board:** `advanced on`, then `memcard` for the status and `memcard test` for the self-test.
The self-test wipes the card's memory. It:
- writes and reads back all 1M words through the real core;
- runs the ECC checks on PSRAM words: the SINTRAN probe, the never-written pattern, and each of the
  22 single stored-bit faults;
- times one core read and write at 200,000 random addresses with the cycle counter, and reports the
  average and the worst case against the ND bus time-out of 8 us;
- times a write with a read right after it, alone and while the other core copies blocks to and from
  PSRAM, and a read of a word with one bad bit;
- says whether its own code runs from SRAM.

It ends with `TB_RESULT: PASS` or `TB_RESULT: FAIL`. Run on the first rev1 board 2026-12-29 (normal build, code in flash except the bus side): PASS;
the times are in [PIO-BUS-ENGINE.md](PIO-BUS-ENGINE.md).

**Not done:** a real bus. The PIO backend answers memory cycles in the simulation only (`host_pio_bus`,
`host_pio_devices`), and the core has no RTL-equivalence gate in nd-120 yet. The core's
host test is NDDeviceCore `test_memcard` (123 checks, the same expected values as the Verilog
card's testbench).

## 2. Bus harness

*(Was `docs/firmware/02-bus-harness.md`.)*

*(Contains the former `docs/design/VIRTUAL-BUS-HARNESS.md` (removed; in git history). Status: Phases A–D DONE and
validated on hardware; Phase E gpio backend is the unvalidated real-pins stage.)*

Goal: drive the ND-bus *from the console side* so the whole stack — bus decode →
device core (NDDeviceCore) → response — runs and is observable **before a single
physical pin is wired**, and so the same harness later becomes the RTL-equivalence
driver.

### 2.1 What is validated

The end system is a pipeline:

```
  physical ND bus pins
     -> sample control/address/data lines
     -> decode the ND bus cycle (IOX read / IOX write / DMA / IDENT)
     -> dispatch to the addressed NDDeviceCore device
     -> device computes a response (data, BDRY, ident, interrupt)
     -> drive output pins
```

"Validate before physical pins" = run **every stage except the first** off injected
stimuli instead of GPIO, so a console command produces a real decode + real device
response we can see in `/log.txt` and the `dash`.

### 2.2 The seam: one bus transport, two backends

The bus loop talks to ONE abstraction for both directions and never knows whether
it is on real pins or injected state.

```
   console (core 0) --> ndm_buscmd queue --> bus loop (core 1):
                                               for each cycle:
                                                 t = transport->sample()
                                                 r = dispatch(t)          <-- NDDeviceCore
                                                 transport->drive(r)
                        +-----------------------------+-----------------------------+
              virtual backend (built)                             gpio backend (Phase E)
              sample: injected cycle                              sample: PIO/GPIO pin decode
              drive:  capture -> logger/dash                      drive:  PIO/GPIO
```

#### The transport interface (`src/bus/nd_bus_transport.h`)

```c
/* One decoded bus cycle presented to the device layer. Filled by sample(). */
typedef enum { BUS_NONE = 0, BUS_IOX_READ, BUS_IOX_WRITE, BUS_IDENT, BUS_DMA } bus_op;

typedef struct {
    bus_op   op;
    uint32_t address;   /* IOX absolute address / DMA start address */
    uint16_t wdata;     /* IOX write data                          */
    uint16_t level;     /* IDENT level (10-13)                     */
    uint16_t words;     /* DMA length                              */
    bool     is_write;  /* DMA direction                           */
} bus_cycle;

/* The device layer's answer, handed to drive(). */
typedef struct {
    bool     drove_data;  /* IOX read produced data (assert BDRY + data) */
    uint16_t rdata;
    uint16_t ident_code;  /* IDENT answer (0 = none)                     */
    uint16_t int_bits;    /* asserted interrupt levels this tick         */
    bool     error;
} bus_response;

typedef struct nd_bus_transport {
    bool (*sample)(void *ctx, bus_cycle *out);          /* false = bus idle */
    void (*drive) (void *ctx, const bus_cycle *c, const bus_response *r);
    void  *ctx;
} nd_bus_transport;
```

**Decision:** `sample()` presents an ALREADY-DECODED cycle (transaction-level). The
gpio backend does the pin-decode internally; the virtual backend gets the cycle
pre-made from the reverse channel. This keeps device dispatch identical for both and
is what makes console validation practical. A signal-accurate mode can still be
added under the same seam later.

#### The virtual backend (`src/bus/nd_bus_virtual.c`)

- `sample()` pops the next injected `bus_cycle` from a small queue the reverse
  channel fills; returns `BUS_NONE` when empty.
- `drive()` folds the response into the SAME shared state the logger uses and emits
  the matching `ndm_dbg_emit(...)` events so `/log.txt` + `dash` show the real
  device output. This SUBSUMED the earlier cosmetic `dbg_bus_sim_exec` simulator:
  the harness drives the *real* device and then logs what it actually did.

#### The real-pins backend (`src/bus/nd_bus_gpio.c`, `NDM_ENABLE_BUSGPIO`)

Samples the physical pins and drives the 74LVC574 latches through the ownership
arbiter (`nd_bus_arbiter.c`), which gates `/BD_OE_BUS`. Uses the portable decode in
`nd_bus_slave.c` (a byte-verified port of `NDBus.cpp` / `ND_BUS_SLAVE.v`) and the
DMA master in `nd_bus_master.c`. **UNVALIDATED against real hardware** — defaults
off; only the physical input-latch capture timing remains `TODO(hw)`. Host-tested
over a latch model (see chapter 7).

#### The PIO backend (`src/bus/nd_bus_engine.pio`, `src/bus/nd_bus_pio.c`, `NDM_BUS_PIO`)

The same job with everything that has to be on time done by PIO programs: the whole
DMA cycle, the answers to IOX and IDENT, the two daisy chains. C (`nd_bus_pio.c`)
only decides and queues, using the same `nd_bus_slave.c` and `nd_bus_ident_gate.c`.
The backend meant for a real ND-100; the polled one above is too slow for its 8 µs
bus timer. Simulated on the host (`host_pio_bus`), **not run on hardware**. Design,
numbers and open points: `docs/PIO-BUS-ENGINE.md`.

### 2.3 Device dispatch (the real NDDeviceCore API)

`dispatch(bus_cycle) -> bus_response`, a thin LINQ-free switch over a registered
device table (`src/bus/nd_devices.c`), each device with its claimed IOX range:

```
  BUS_IOX_READ : find d with nd_device_claims(d, addr)
                    r.rdata = d->vt->read(d, addr);  r.drove_data = true
  BUS_IOX_WRITE: d->vt->write(d, addr, wdata)
  BUS_IDENT    : walk devices; first nonzero d->vt->ident(d, level) -> r.ident_code
  BUS_DMA      : hand to the device's nd_bus_hal (dma_start / dma_poll loop) over
                 the shared bus master; memory is nd_ndmem now, real ND mem later
  every tick   : r.int_bits |= d->vt->tick(d)  -> drive BINT10-13
```

Registration mirrors the C# oracle: each core (line printer, terminal, floppy, SMD,
…) is constructed with its thumbwheel/ident and IOX range and added to the registry.
Storage-backed devices get their blocks from `ndm_media` via the `nd_storage` seam
(chapters 3–4), so an injected DMA read actually pulls from the attached image.

The registry also exposes the interrupt-aggregation and IDENT-answering logic that
`host_dispatch` / `host_bus_integration` prove on the host (chapter 7).

### 2.4 Injection from the console

Two fidelities:

- **signal-level** (`set <pin> <0|1>`, `int <lvl>`) — poke individual pins; kept
  for corner cases and a future signal-accurate virtual mode.
- **transaction-level** (the practical path) — inject a whole cycle in one command,
  in the `debug>` sub-shell:

```
  iox read  <addr-octal>              -> BUS_IOX_READ,  prints/logs the rdata
  iox write <addr-octal> <val-octal>  -> BUS_IOX_WRITE
  ident <10-13>                       -> BUS_IDENT
  dma read|write <addr> <words>       -> BUS_DMA
```

Each builds a `bus_cycle`, pushes it to the virtual backend's queue; the bus loop
samples it, dispatches to the real device, drives the response, and the logger shows
the full round-trip. A device's interrupt appears on the next tick and can be
answered with `ident`. The higher-level device drivers add `floppytest`, `smdtest`,
`smdwrite`, `stress` (chapter 6) which build the whole register/DMA sequence.
`disccheck` (chapter 6) reads or writes a whole disc or diskette the same way and gives the CRC-32 to compare with
the image on the PC. It runs beside the console, so a `copy` or a network transfer can go on at the same time;
`buspass` then shows the longest single access to the SD card.

Results on the Olimex board, with the images on the SD card. Every read gave the CRC of the data written, worked out on a PC:

| Drive | Sectors | Write | Read |
|---|---|---|---|
| Floppy | 1232 of 1024 bytes, the whole diskette | 98 KB/s | 211 KB/s |
| SMD | 74070 of 1024 bytes, the whole disc | 98 KB/s | 199 KB/s |
| SCSI disc | 76800 of 1024 bytes, the whole disc | 80 KB/s | 183 KB/s |
| SCSI tape | 38000 blocks of 512 bytes | 63 KB/s | 164 KB/s |

The register accesses come from the board's other processor, not over the bus pins; the longest one took 4 us of the 8 us
an ND-100 allows. This says nothing about the bus pins.

### 2.5 Bring-up phases

```
  A  transport seam + virtual backend + device table + dispatch, on core 0.
     Register ONE device (line printer, TX-only). Inject `iox write`; see it in log.
  B  IDENT + interrupt round-trip (device raises int -> tick drives BINT -> ident
     answers). Validate the interrupt path.
  C  A storage device (floppy) with DMA via nd_bus_hal + ndm_media; inject
     `dma read`; confirm bytes come from the attached image.
  D  Move the loop to core 1 (virtual still). Multicore-safe the queues + logger.
  E  gpio backend (real pins). Physical bring-up; no change above the seam.
```

Phases A–C need no hardware beyond the board.

#### The thread checker (Linux or WSL)

`host_two_cores` finds a wrong result only if two accesses meet at the wrong moment. The compiler's thread
checker reports every use of shared data without the lock, whether it went wrong or not:

```bash
cmake -S test/host -B <build folder> -DCMAKE_C_FLAGS=-fsanitize=thread -DNDM_PIOASM=<path of pioasm>
cmake --build <build folder> --target host_two_cores
NDM_TWO_CORES_S=20 setarch -R <build folder>/host_two_cores
```

It must report nothing. Places that look at a flag without the lock on purpose say so in the code
(`ND_UNLOCKED_LOOK`, `nd_look_flag()`; `__atomic` in the lock itself). With the lock taken out it reported
over a hundred places (2026-12-29).

#### Phase D: DONE (validated on hardware, 2026-07-19)

> **⚠ SUPERSEDED same day:** the sample→dispatch→drive→tick loop first ran
> bare-metal on core 1 (`multicore_launch_core1_with_stack`); it was PIVOTED to a
> FreeRTOS task pinned to core 1 (`busloop_task`, `xTaskCreateAffinitySet`). See
> chapter 1 for the reasoning. The cross-core plumbing below carried over verbatim.

Cross-core plumbing (still current):

- **All core0↔core1 channels are lock-free SPSC rings (`nd_spsc.h`), NOT pico
  `queue_t`** — mandated by `include/FreeRTOSConfig.h`. `queue_t` takes a hardware
  spinlock + `save_and_disable_interrupts()` per op; on the core-1 hot path that
  both blows the budget AND deadlocks against core 0's spinlocks. The deadlock was
  observed live (first build's `queue_t` inject ring delivered zero cycles;
  `sampled` stuck at 0); `nd_spsc` fixed it instantly. Channels: inject (0→1),
  char-out + storage-req (1→0), storage-rsp (0→1), and the `ndm_dbg` event pipe for
  CORE-1 emits (1→0, branched on `get_core_num()`; core-0 emits keep the local
  `queue_t`, now single-core-safe).
- **Core 1 never calls FreeRTOS, FatFs/SD, printf/newlib, or malloc.** Storage and
  printed characters marshal to core 0 via `nd_core1_bridge`; the core-0 service
  task does the actual I/O (chapter 3).

Validated: `iox write` injects reach core 1 (`sampled` advances), the LP char bridge
prints `[LP]`, IDENT/IRQ round-trips log, and `floppytest` DMA pulls real sector data
across the storage bridge — all with the loop on core 1.

### 2.6 RTL-equivalence tie-in

The `bus_cycle` stream is exactly the stimulus the RTL gate needs. Feeding the same
sequence to (a) this dispatch over the C `nd_device` and (b) the Verilator ND-120,
then diffing `bus_response`, is the equivalence check. The virtual backend is that
harness's driver — built once, used for both console validation and the gate. (The
Verilator side is nd-120 territory; see the device-validation roadmap.)

### 2.7 Bus scenarios doc — keep it in sync

`docs/BUS-SCENARIOS.md` documents, per scenario (IOX read/write, IDENT,
interrupt, DMA read/write), how the bus interface handles each, with mermaid
sequence + flowchart diagrams, grounded in `nd_bus_slave.c`, `nd_bus_master.c`,
`nd_bus_arbiter.c`, `nd_bus_gpio.c`, `nd_busloop.c`. **Any change to bus-scenario
behaviour in those files MUST update BUS-SCENARIOS.md in the same change** — a stale
diagram is a trap the next reader will believe.

## DRIVING-THE-RIG — how an agent runs things WITHOUT asking Ronny

*(Was `docs/DRIVING-THE-RIG.md`.)*

Ronny's standing complaint: "you dont need me, you can talk to the board." Ask for hands only
for physical actions (BOOTSEL, cables, power, holding a terminal open). Everything below an
agent can and should do itself. Recipes here were used successfully in real sessions (dated);
if one stops working, debug it — don't fall back to asking Ronny to type for you.

### Build + flash from the CLI (no VS Code needed)

```powershell
# ARM firmware (throwaway build dir; the user's own build/ is theirs)
& "$env:USERPROFILE/.pico-sdk/cmake/v3.28.6/bin/cmake.exe" -S . -B build-arm -G Ninja `
    -DCMAKE_MAKE_PROGRAM="$env:USERPROFILE/.pico-sdk/ninja/v1.13.2/ninja.exe"
& "$env:USERPROFILE/.pico-sdk/ninja/v1.13.2/ninja.exe" -C build-arm     # -> build-arm/ndmodule.uf2

# Flash (ONLY after Ronny has released the board/console)
picotool load -fx build-arm/ndmodule.uf2
```

Host tests: see CLAUDE.md (NDDeviceCore ctest + `test/host` ctest, `TB_RESULT: PASS` gated).

### The Olimex console (COM7)

The `ndm` console on COM7 is fully scriptable over serial — HIL stress runs (thousands of
`floppytest` / `mem write` commands), `bench`, `soak`, `crc`, `iolog` were all driven this way
in the 2026-07/08 sessions. Practical notes:

- Only one holder of COM7 at a time — if it doesn't answer, Ronny's terminal has it; ask him to
  disconnect (he'll say "i disconnected"), never force it.
- Diagnostic commands are behind `advanced on` (off by default; reset turns it off again).
- Big transfers: raw media reads run ~0.7 MB/s — a whole-file CRC of the 75 MB SMD image takes
  ~100 s per pass; size timeouts accordingly.
- Sustained rapid scripted output can stall USB CDC — pace commands rather than firehosing.

### Driving nd100x headless (the DISC-TEMA harness, verified 2026-08-02)

nd100x has a `--pipe` mode (stdin keyboard, unbuffered stdout) that reaches Terminal 1 — the
TPE console, which the telnet server does NOT expose. Verified recipe (bash):

```bash
cd <your nd100x checkout>   # https://github.com/RetroCoreLabs/nd100x
( sleep 11; printf 'disc\r'; sleep 3; printf 'FUNCTION\r'; sleep 2; printf 'DISC-75MB-1\r'; \
  sleep 2; printf '0\r'; sleep 2; printf 'YES\r'; sleep 50 ) | timeout 78 \
  ./build/bin/nd100x.exe --pipe --boot=floppy --smd0=test0.img 2>&1 | tr -d '\000'
```

- Boots the floppy image (TPE Monitor + DISC-TEMA J02); `disc` loads DISC-TEMA; `FUNCTION`
  prompts Disc name → Unit (octal) → spare-track warning (YES).
- For a clean unit-0 run attach ONLY `--smd0` (other units attached give spurious "Unit n
  ready" errors).
- Dead ends already tried — don't repeat them: plain stdin without `--pipe`, the telnet server
  (secondary terminals only), and the retrocore MCP `cli_run` for this purpose (hung).

### LOKI's disc controllers in nd100x, under ND's own programs

nd100x builds a second emulator, `nd100x_loki_discs`, when it is told where NDDeviceCore is
(`-DND100X_NDDEVICECORE_DIR=<path>`). It is nd100x with its SMD, floppy, Winchester and SCSI controllers taken out and this
card's put in (`tests/loki_discs.c`), so ND's test programs and SINTRAN run on the same code as the board.
Run the same commands in `nd100x` and compare the screens; work on copies of the images.

- Winchester: `--boot=wd --wd0=<image>`. SCSI: `--boot=scsi --scsi0=hdd:<image>`.
- SCSI tape: `--scsi1=tape:<image>`. A tape image is as long as the tape. A blank tape is a file full of FF bytes: 60 MB is
  `head -c 60M /dev/zero | tr '\0' '\377' > tape.img`.
- The machine starts as an ND-100 does: the register steps of its microcode's load command go to the controller (21540,
  20500, and 21560 for SCSI), which reads the disc or hands over ND's SCSI start program. The steps are done by the
  test program, not by a running microcode. A SCSI disc must have ID 0.

| Setting (environment) | Meaning |
|---|---|
| `LOKI_SMD_TYPE` | `smd15` (default) or `ecc` |
| `LOKI_DISC_WAIT` | ND-100 instructions a disc access takes, default 500 |
| `LOKI_DISC_PAUSE` | instructions every 20th write takes on top of that, default 0; 527500 is a second |
| `LOKI_DISC_TRACE` | a file for every register access: `R`, `W` or `I`, address, value, octal; and each pause |

Programs on the TPE floppy 210523I01-XX-01D (`--boot=floppy`):

- `LOAD FLOPPY-STREA`, `FUNCTION`, `RUN`: the whole test of the floppy card, on a blank diskette mounted
  after the load (1261568 bytes). `PROVOKE-ERRORS`, `All-tests` must provoke every code it tries. Type the
  answers in full (`FLOPPY-DISC-1`, `0`): an empty line only shows the default and asks again.
- `LOAD DISC-TEMA`: the SMD controller (`DISC-75MB-1`) and the Winchester controller (`DISC-74MB-1`), see
  nd100x `docs/DISC-TEMA-TESTING.md`.

Programs on the TPE floppy 210523I01-XX-02D, for SCSI. Both ask for adaptor (`1`) and the SCSI ID of the disc or tape:

- `LOAD SCSI-TV`, `SELECT-DEVICE 1 0`, `RUN-ADAPTOR-TESTS ALL-TESTS`, `RUN-DEVICE-TESTS ALL-TESTS`.
- The same `RUN-DEVICE-TESTS ALL-TESTS` on a tape runs the tape tests and overwrites the tape. `SET-TAPE-PARAMETERS`
  makes test 30 compare what it reads (`Data test`: `Yes`). `TAPE-SERVICES` does `LOAD`, `UNLOAD` and `REWIND`.
- `LOAD DISK-MM`: `VERIFY`, `COPY-DATA`, `MATCH-DATA`, `REASSIGN`, `FORMAT-INITIALIZE`. The last one erases the disc.

What ND's programs say about LOKI's controllers in the emulator:

| Controller | Program and command | Result |
|---|---|---|
| Floppy | FLOPPY-STREA, the whole test | no errors |
| SMD | DISC-TEMA PARITY-CHECK, COMPARE, FORMAT | no errors |
| SMD | DISC-TEMA FUNCTION, 7 tests | 6 pass; test 5 reports two errors, see below |
| Winchester | DISC-TEMA PARITY-CHECK, COMPARE, FORMAT | no errors; FUNCTION does not exist for this disc |
| SCSI | SCSI-TV, 6 card tests and 10 disc tests | all pass |
| SCSI | DISK-MM VERIFY and MATCH-DATA over the whole disc, COPY-DATA, REASSIGN, FORMAT-INITIALIZE | no errors |
| SCSI tape | SCSI-TV, 8 tape tests; also on a 1 MB tape, with a disc on the same cable, and with a slow SD card (the settings below) | all pass |
| SCSI tape | SCSI-TV test 30, 36000 blocks written, read and compared | no errors |
| SCSI tape | SINTRAN III L, BACKUP-SYSTEM I05: `DEVICE-COPY` of a whole SCSI disc (61036 pages) to tape, and back to another disc | "OK"; the restored disc is equal to the original |

SMD test 5 keeps the ND-100's bus so busy that a real controller loses data, and wants to see the status bit for it
("overrun"). LOKI's disc waits for the memory: no data is lost, and the bit never comes on.

BACKUP-SYSTEM needs `@DEFINE-MASS-STORAGE-UNIT` for both the disc and the tape, and restores only to a
disc that already was a SINTRAN pack: use a copy of a pack. A disc image of only zeros is refused ("Unit not generated").

SINTRAN III K boots and lists its files. SINTRAN III M boots from a
Winchester disc and SINTRAN III K from a SCSI disc; files of 336 to 735 KB written there, read again after a restart
and copied once more are equal to the originals, also with `LOKI_DISC_WAIT=5000 LOKI_DISC_PAUSE=263750`. This shows the
controllers' behaviour, not the board's timing nor the bus pins.

### SINTRAN / RetroCore machines

Use the **retroterm MCP** (`terminal_open` → `terminal_send`/`terminal_waitfor`/
`terminal_readscreen`) — never hand-roll TCP/telnet. `terminal_connlist` already has the
machines (D100, D102, 5000 CPU, OPCOM...). Session IDs persist across calls; open once. On a
fresh SINTRAN connection send ESC first; log in with ONE send: `SYSTEM\r\r`.

### Verilog gates

You do NOT run these — ask Ronny or the Verilog agent (see `CLAUDE.md (was AGENT-BOUNDARIES.md)`).
Name the exact targets when asking, e.g. `make test-smd test-smd-iox test-smd-p2 test-smd-ecc`.
