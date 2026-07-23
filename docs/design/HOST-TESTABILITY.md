# Host testability — running firmware logic off the Pico

**Status: LIVE scaffold + roadmap (2026-07-23).** Goal: unit-test as much of the
firmware as possible on the host, not on the RP2350. The device cores in
`lib/NDDeviceCore` are already host-tested; this extends the same discipline to the
firmware integration layer under `src/`.

Full path to this file: `E:\Dev\Ronny\NDModulE\docs\design\HOST-TESTABILITY.md`

---

## Why this is possible at all

The project already has the right seam. The interesting device logic lives in
`lib/NDDeviceCore` (dependency-free C99, driven through the `nd_device` vtable) and is
proven on the host **and** against the real ND-120 RTL in the Verilator gate. The
firmware under `src/` is meant to be the *hardware-binding* layer above that seam.

The problem the analysis found: several `src/` files still hold **pure logic on the
firmware side of the seam**, coupled to pico-sdk / FreeRTOS only by a *thin* edge
(often a single call — `__dmb()`, `time_us_64()`). That thin edge, not any real
design coupling, is what kept them off the host.

## The mechanism — a host shim, no `#ifdef` in the source

`test/host/shim/` provides host stand-ins for the handful of pico-sdk headers the
pure-logic files pull in:

| Shim header | Replaces | Why it's faithful |
|---|---|---|
| `shim/hardware/sync.h` | `__dmb()` | Host tests are single-threaded; a compiler barrier is sufficient (no second core to fence against). |
| `shim/pico/time.h` | `time_us_64()` | Cores only ever compare *differences* of this counter (see `nd_bus_hal.h`), so a monotonic dummy is exact and deterministic. |

The host CMake (`test/host/CMakeLists.txt`) prepends `shim/` to the include path, so the
**identical** firmware `.c`/`.h` compiles on the host with **no `#ifdef`**. The shim dir
is never on the firmware include path, so firmware builds are completely unaffected —
this whole tree is invisible to the root `CMakeLists.txt`.

Two RP2350-only seams that have no host meaning (`nd_watchpoint` DWT registers,
`nd_core1_bridge` cross-core queue) are provided as no-op stubs in
`test/host/host_stubs.c`.

## Build & run

```powershell
cmake -S test/host -B build-host
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

Verdicts use the nd-120 `TB_RESULT: PASS` convention (CTest greps stdout —
a silent test can fail silently), identical to the NDDeviceCore suite. Shared
`CHECK`/`CHECK_EQ`/`TD_DONE` macros live in `test/host/td_test.h`.

## What is covered today

| Test | Exercises | Firmware source run on host |
|---|---|---|
| `host_spsc` | lock-free cross-core ring: empty/full/FIFO/wrap arithmetic | `src/bus/nd_spsc.h` (header-only) |
| `host_ndmem` | virtual ND memory + the DMA start/poll/busy HAL contract, bounds → DMA error | `src/bus/nd_ndmem.c` |
| `host_dispatch` | **the device registry + `nd_devices_dispatch()`**: address claim routing, response class tagging, interrupt aggregation, IDENT answering — driving the REAL line-printer + terminal cores | `src/bus/nd_devices.c`, `src/bus/nd_terminal_backend.c` |

`host_dispatch` is the headline: the registry/dispatch integration logic (which core
claims which address, how IDENT/interrupt levels aggregate) previously ran only on the
Pico, validated by hand at the console. It now runs deterministically on the host.

## Roadmap — what to lift next (highest value first)

These need a small refactor: **extract the pure function** from a file that currently
fuses logic with hardware in the same routine, then host-test the extracted function.
This is the same "host-test FIRST" discipline the device-validation roadmap already
mandates.

1. **`nd_bus_gpio.c` — the bus protocol classifier. ✅ DONE (2026-07-23).** The decode was
   extracted into `src/bus/nd_bus_slave.c` — a portable, SDK-free port of the byte-verified
   `NDBus.cpp` / `ND_BUS_SLAVE.v` handshake (not a single `classify()`, because the real ND
   cycle is a multi-edge state machine that fetches read data mid-cycle at BINACK). It fixes
   the three bugs the hand-rolled `gpio_sample()` had: missing bus inversion, direction from
   `/BINPUT` instead of the address LSB, and IDENT level via `& 0x3F` instead of the
   004/011/022/043 table. `nd_bus_gpio.c` is now just pin plumbing around it
   (`nd_bus_gpio_poll()`), and the registry is exposed to it via
   `nd_devices_bus_slave_dev()`. Host-tested by **`host_bus_slave`** (fake device, mirrors
   `nd_bus_slave_tb.v`) and **`host_bus_integration`** (real registry + real cores). Only the
   physical input-latch capture timing (address vs data phase) remains `TODO(hw)` for the rig.

2. **`sd_spi.c` — the SD/MMC init state machine.** CMD0/CMD8/ACMD41/CMD58 + card-type
   detection is classic protocol logic interleaved with every SPI transfer. Introduce a
   byte-transport function pointer so the R1/R7 response state machine can be driven by a
   fake transport on the host.

3. **`ndm_media.c` — the config parser.** `parse_cfg_line()` / `apply_defaults()` are
   pure string parsing but call FatFs `f_open` inline. Split parsing from `media_open()`
   so the `[controller][unit]` table logic is testable without a filesystem.

4. **`ndm_dbg.c` — event formatting/filter.** The colourise/filter logic is reusable but
   tangled with `queue_t` + `time_us_64` + `get_core_num`. Extract a pure
   `format_event(event, char *out, size_t)` and test its output strings.

5. **Full virtual-bus loop on the host.** `nd_busloop.c` is a FreeRTOS task, but its core
   is `sample() -> nd_devices_dispatch() -> drive()`. A host driver could replace the task
   with a plain drain loop over a scripted `nd_bus_virtual` transport and assert the whole
   decode→device→response path end to end (extends `host_dispatch`).

Each item is incremental and additive: a new `ndm_host_test(...)` line in
`test/host/CMakeLists.txt` and (for 1–4) one pure function pulled out behind a seam. No
firmware behaviour changes; the on-device code keeps calling the same function it always
did.

## Guard rails

- Keep the shim **minimal and faithful**. A shim that lies (e.g. a `time_us_64` that
  wraps or a `__dmb` that reorders) produces host-green / hardware-red — worse than no
  test. Document every shim's fidelity argument (done above).
- Host tests are a **separate CMake project** — never let them creep into the firmware
  target or add host-only `#ifdef`s to firmware source. The whole point is that the *same*
  bytes compile both ways.
- When extracting a pure function for a roadmap item, the on-device caller must end up
  calling that exact function — otherwise the test proves a copy, not the shipped code.
