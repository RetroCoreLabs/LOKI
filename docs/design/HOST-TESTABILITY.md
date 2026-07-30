# Host testability — running firmware logic off the Pico

**Status: LIVE scaffold + roadmap (updated 2026-07-29).** Goal: unit-test as much of the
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

15 host tests, all gated on `TB_RESULT: PASS`, all green (2026-07-30):

| Test | Exercises | Firmware source run on host |
|---|---|---|
| `host_spsc` | lock-free cross-core ring: empty/full/FIFO/wrap arithmetic | `src/bus/nd_spsc.h` (header-only) |
| `host_ndmem` | virtual ND memory + the DMA start/poll/busy HAL contract, bounds → DMA error | `src/bus/nd_ndmem.c` |
| `host_bus_slave` | the ND-100 bus-slave IOX/IDENT handshake FSM, scripted like `nd_bus_slave_tb.v` | `src/bus/nd_bus_slave.c` |
| `host_bus_master` | the DMA bus master FSM against a BCU+memory model (incl. early-release read skew) | `src/bus/nd_bus_master.c` |
| `host_bus_master_hal` | a device DMA word through the real master handshake into the shared `nd_ndmem` window | `nd_bus_master_hal.c`, `nd_bus_master.c`, `nd_ndmem.c` |
| `host_bus_gpio` | the real-pins backend over a 74LVC574 latch model: 3-chunk LE_OUT/OE_IN sequencing, `/BD_OE_BUS` gating, the LE_INT interrupt latch | `nd_bus_gpio.c`, `nd_bus_slave.c`, `nd_bus_arbiter.c` |
| `host_bus_arbiter` | the ownership arbiter: IOX/IDENT/DMA/interrupt/grant + collision scenarios, safety invariant every step | `src/bus/nd_bus_arbiter.c` |
| `host_bus_arbiter_integration` | the arbiter composed with the REAL slave + master, deriving inputs from actual FSM state | `nd_bus_arbiter.c`, `nd_bus_slave.c`, `nd_bus_master.c` |
| `host_media_parse` | the `/ndm.cfg` line parser (pure string logic) — **roadmap item 3** | `src/fs/ndm_media_parse.c` |
| `host_sd_csd` | SD CSD v1/v2 capacity bit-math extracted from `sd_spi.c` | `src/fs/sd_csd.c` |
| `host_sd_proto` | SD-over-SPI init FSM (CMD0/CMD8/ACMD41/CMD58/CMD16), card-type detect + LBA byte-vs-block, vs a scripted fake card | `src/fs/sd_proto.c` |
| `host_intmap` | interrupt_bits (levels 10..13) → the bus-debug logger's 4-bit sum + lowest-asserted-level, extracted from the busloop task | `src/bus/nd_intmap.c` |
| `host_dbg_fmt` | the bus-debug event BODY decode (octal radix, packed-field splits) — **roadmap item 4** | `src/dbg/ndm_dbg_fmt.c` |
| `host_dispatch` | **the device registry + `nd_devices_dispatch()`**: address claim routing, response class tagging, interrupt aggregation, IDENT answering — driving the REAL line-printer + terminal cores | `src/bus/nd_devices.c`, `src/bus/nd_terminal_backend.c` |
| `host_bus_integration` | full path: `nd_bus_slave` → the real registry adapter → real cores | `nd_bus_slave.c`, `nd_devices.c`, `nd_terminal_backend.c` |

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

2. **`sd_spi.c` — the SD/MMC init state machine. ✅ DONE (2026-07-29).** The whole protocol
   core (CMD0/CMD8/ACMD41/CMD58/CMD16 init + block-I/O sequences) was lifted VERBATIM into
   the portable `src/fs/sd_proto.c` behind an `sd_transport` byte-transport vtable
   (`xchg`/`read`/`write`/`cs`/`ticks_ms`); `sd_spi.c` is now just the real transport
   (spi_/gpio_/pico-time) + public API calling `sd_proto_init()`/`sd_proto_read_blocks()`.
   Host-tested by **`host_sd_proto`**, which drives the real FSM against a scripted fake
   card: card-type detection (SDHC/SDv2/SDv1/MMC), the CSD capacity read, and byte-vs-block
   LBA addressing - all on the host, no Pico. Stays SPI 1-bit (the board's only mode -
   4-bit is physically impossible, see the sd_spi.h header). **On-device behaviour is
   byte-identical** (same command order/CRCs/retries). **✅ Confirmed on real hardware
   (2026-07-30):** `dos` on the A2 board reported CARD SDHC/SDXC, CAPACITY 29.72 GB
   (62333952 sectors), FAT32 mounted with correct label/serial and FREE/TOTAL - so the
   physical SPI path (init + CSD decode + block reads via FatFs) works end to end, not just
   the host fake.

3. **`ndm_media.c` — the config parser. ✅ DONE (2026-07-23).** The pure string handling of
   `parse_cfg_line()` was lifted verbatim into `src/fs/ndm_media_parse.c`
   (`ndm_media_parse_cfg_line()`); the on-device `parse_cfg_line()` (`ndm_media.c:285`) now
   calls that exact function, then applies the parsed fields against FatFs. Host-tested by
   **`host_media_parse`**. (Note: `apply_defaults()` / the `[controller][unit]` table logic
   is still FatFs-coupled — only the line parse was extracted, which was the risky bit.)

4. **`ndm_dbg.c` — event formatting. ✅ DONE (2026-07-23).** The pure payload→text BODY decode
   was extracted into `src/dbg/ndm_dbg_fmt.c` (`ndm_dbg_fmt_body()`); the on-device formatter
   (`ndm_dbg.c:305`) calls that exact function. Host-tested by **`host_dbg_fmt`**, which pins
   the wire-format render of every `ndm_msg_type` (octal radix, direction char, packed-field
   splits). (The `queue_t` / `time_us_64` / `get_core_num` colourise+filter plumbing around it
   stays on-device; only the format body — the part with real decode logic — was lifted.)

5. **Full virtual-bus loop on the host.** `nd_busloop.c` is a FreeRTOS task, but its core
   is `sample() -> nd_devices_dispatch() -> drive()`. A host driver could replace the task
   with a plain drain loop over a scripted `nd_bus_virtual` transport and assert the whole
   decode→device→response path end to end (extends `host_dispatch`). **Partial (2026-07-30):**
   the task's pure interrupt-level packing (`int_sum`/`int_level`) was extracted into
   `src/bus/nd_intmap.c` and host-tested by **`host_intmap`**; the on-device busloop now
   calls `nd_intmap_sum()`/`nd_intmap_lowest_level()`. The remaining task body is still
   FreeRTOS-bound (the drain loop over the transport).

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
