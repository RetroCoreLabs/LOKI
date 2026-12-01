# 7. Testing

*(Folds in the former `HOST-TESTABILITY.md` plus the hardware-in-the-loop tools.)*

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

## 7.3 What the firmware host suite covers (16 tests, all `TB_RESULT: PASS`)

| Test | Exercises | Firmware source on host |
|---|---|---|
| `host_spsc` | lock-free cross-core ring: empty/full/FIFO/wrap arithmetic | `src/bus/nd_spsc.h` |
| `host_ndmem` | virtual ND memory + the DMA start/poll/busy HAL, bounds → DMA error | `nd_ndmem.c` |
| `host_bus_slave` | the ND-100 bus-slave IOX/IDENT handshake FSM | `nd_bus_slave.c` |
| `host_bus_master` | the DMA bus master FSM vs a BCU+memory model (incl. read skew) | `nd_bus_master.c` |
| `host_bus_master_hal` | a device DMA word through the master into the shared `nd_ndmem` | `nd_bus_master_hal.c`, `nd_bus_master.c`, `nd_ndmem.c` |
| `host_bus_gpio` | the real-pins backend over a 74LVC574 latch model: 3-chunk LE_OUT/OE_IN, `/BD_OE_BUS`, LE_INT, the CAPTURE strobe that fetches the data word of an IOX write (address read first, one strobe, none for a read or a foreign address), IDENT chain block before an interrupt line is asserted, grant chain block before BREQ; the DMA master on the pins against a bus control unit + memory model (read, write, word 0, slow memory, a grant that is not ours at every alignment of BMEM, IOX answered while waiting, BERROR as a level and as a pulse shorter than a poll in the data and in the address phase, a foreign BERROR while waiting, a timeout of a cycle to us, memory that never answers) and the order of BD against the strobes inside a poll | `nd_bus_gpio.c`, `nd_bus_slave.c`, `nd_bus_arbiter.c`, `nd_bus_ident_gate.c`, `nd_bus_grant_gate.c`, `nd_bus_master.c` |
| `host_bus_ident_gate` | the IDENT chain gate: block before asserting, freeze at BAPR, answer or pass on; safety property checked every step | `nd_bus_ident_gate.c` |
| `host_bus_grant_gate` | the DMA grant chain gate: block before BREQ, freeze at BMEM, take or pass on; alone and with the real DMA master behind it vs a BCU+memory model | `nd_bus_grant_gate.c`, `nd_bus_master.c` |
| `host_pio_bus` | the PIO bus engine as pioasm assembles it, in a cycle-accurate PIO model (`pio_sim.c`), driven by the real driver, against the board and the bus timed in picoseconds: DMA cycle time against the 8 µs bus timer, address/data/direction set-up and hold, every latch's set-up and hold, no two drivers on BD or DBUS, grant taken or passed on, bus timeout and the BERROR latch; IOX read and write, cycles for other cards, interrupts and IDENT (answered or passed on, never both, no search cut short) at four bus-loop speeds; CPU cycles while a DMA word waits; a bus loop that is too slow; an answer that hangs. Needs `pioasm`; left out with a warning without it | `nd_bus_engine.pio`, `nd_bus_pio.c`, `nd_bus_slave.c`, `nd_bus_ident_gate.c` |
| `host_bus_arbiter` | the ownership arbiter + collision scenarios, invariant every step | `nd_bus_arbiter.c` |
| `host_bus_arbiter_integration` | the arbiter composed with the REAL slave + master | `nd_bus_arbiter.c`, `nd_bus_slave.c`, `nd_bus_master.c` |
| `host_media_parse` | the `/ndm.cfg` line parser | `ndm_media_parse.c` |
| `host_sd_csd` | SD CSD v1/v2 capacity bit-math | `sd_csd.c` |
| `host_sd_proto` | SD-over-SPI init FSM vs a scripted fake card | `sd_proto.c`, `sd_csd.c` |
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
interrupt-level pack (→ `nd_intmap.c`, ✅), the block cache (→ `ndm_blockcache.c`, ✅).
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
