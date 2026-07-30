# NDModulE - virtual bus harness (validate the architecture before physical pins)

**Status: DESIGN / for approval (2026-07-18). No code written yet.**

Goal (Ronny): drive the ND-bus *from the UART/console side* so the bus CPU path
believes real signal changes happened, and the WHOLE stack - bus decode ->
device core (NDDeviceCore) -> response - runs and is observable, before a single
physical pin is wired. The same harness later becomes the RTL-equivalence driver.

Everything in section 2 was read from the current tree; assumptions elsewhere are
marked **[ASSUMPTION]**.

---

## 1. What we are validating

The end system is a pipeline:

```
  physical ND bus pins
     -> sample control/address/data lines
     -> decode the ND bus cycle (IOX read / IOX write / DMA / IDENT)
     -> dispatch to the addressed NDDeviceCore device
     -> device computes a response (data, BDRY, ident, interrupt)
     -> drive output pins
```

"Validate the architecture before physical pins" = run **every stage except the
first** off injected stimuli instead of GPIO, so a console command produces a real
decode + real device response we can see in `/log.txt` and the `dash`.

---

## 2. Current state (verified against the tree)

**Exists:**
- `src/bus/ndm_buscmd.{c,h}` - a core-0 -> executor `queue_t` reverse channel.
  Commands: `NDM_CMD_SET_PIN`, `NDM_CMD_PULSE_INT`, `NDM_CMD_FORCE_DMA`,
  `NDM_CMD_CLEAR`. Console verbs `set` / `int` / `dma` / `clear` and dash
  scenarios 1-9 submit them.
- `src/dbg/ndm_dbg.c :: dbg_bus_sim_exec()` - the CURRENT executor, gated by
  `g_sim_bus`. It keeps a fake `g_sim_pins`/`g_sim_irq` word and **re-emits
  synthetic events to the logger only**. It paints the dashboard; it calls no
  device logic.
- `NDDeviceCore` is LINKED (CMake `nddevicecore`) and its dispatch API is ready:
  `nd_device_vt { reset, tick, read(addr), write(addr,val), ident(level) }`,
  `nd_device { start_address..end_address, ident_code, int_level, interrupt_bits }`,
  `nd_device_claims()`, and the outward `nd_bus_hal { dma_start, dma_poll,
  dma_busy, ticks }` seam.

**Missing (this is the work):**
- No core-1 bus loop - `main.c` parks core 1.
- `src/hal/*/bus_hal.c` is only `ndm_bus_hal_init()` (pin init); there is NO
  sample/drive transport seam and no header.
- **Nothing dispatches NDDeviceCore** - no call to any `nd_device` vtable entry
  anywhere in the firmware.

So today UART injection reaches a cosmetic simulator, not the architecture.

---

## 3. The seam: a bus transport with two backends

Insert ONE abstraction the bus loop talks to for both directions. The loop never
knows whether it is on real pins or injected state.

```
                        +------------------------------+
   console (core 0) --> |  ndm_buscmd queue (exists)   |
                        +---------------+--------------+
                                        |
                        +---------------v--------------+
                        |   bus loop (to build)        |
                        |   for each cycle:            |
                        |     t = transport->sample()  |
                        |     r = dispatch(t)          |   <-- NDDeviceCore
                        |     transport->drive(r)      |
                        +---------------+--------------+
                                        |
             +--------------------------+--------------------------+
             |                                                     |
   +---------v----------+                              +-----------v---------+
   |  virtual backend   |  (build NOW)                 |  gpio backend       | (later)
   |  sample: injected  |                              |  sample: PIO/GPIO   |
   |  drive:  capture   |                              |  drive:  PIO/GPIO   |
   |    -> logger/dash  |                              |                     |
   +--------------------+                              +---------------------+
```

### 3.1 Transport interface  (new `src/bus/nd_bus_transport.h`)

```c
/* One decoded bus cycle presented to the device layer. Filled by sample(). */
typedef enum { BUS_NONE = 0, BUS_IOX_READ, BUS_IOX_WRITE, BUS_IDENT, BUS_DMA } bus_op;

typedef struct
{
    bus_op   op;
    uint32_t address;   /* IOX absolute address / DMA start address           */
    uint16_t wdata;     /* IOX write data                                     */
    uint16_t level;     /* IDENT level (10-13)                                */
    uint16_t words;     /* DMA length                                         */
    bool     is_write;  /* DMA direction                                      */
} bus_cycle;

/* The device layer's answer, handed to drive(). */
typedef struct
{
    bool     drove_data;  /* IOX read produced data (assert BDRY + data)      */
    uint16_t rdata;
    uint16_t ident_code;  /* IDENT answer (0 = none)                          */
    uint16_t int_bits;    /* asserted interrupt levels this tick              */
    bool     error;
} bus_response;

typedef struct nd_bus_transport
{
    bool (*sample)(void *ctx, bus_cycle *out);          /* false = bus idle    */
    void (*drive) (void *ctx, const bus_cycle *c, const bus_response *r);
    void  *ctx;
} nd_bus_transport;
```

**[DECISION]** `sample()` presents an ALREADY-DECODED cycle (transaction-level).
The gpio backend does the pin-decode internally; the virtual backend gets the
cycle pre-made from the reverse channel. This keeps the device dispatch identical
for both and is what makes UART validation practical (section 5). A future
signal-accurate mode can still be added under the same seam (section 5.1).

### 3.2 Virtual backend  (new `src/bus/nd_bus_virtual.c`)

- `sample()` pops the next injected `bus_cycle` from a small queue the reverse
  channel fills (reuse/extend `ndm_buscmd`, or a parallel `queue_t` of
  `bus_cycle`). Returns `BUS_NONE` when empty.
- `drive()` folds the response into the SAME shared state the logger uses and
  emits the matching `NDM_DBG_*` events (`ndm_dbg_emit`) so `/log.txt` + `dash`
  show the real device output. This SUBSUMES `dbg_bus_sim_exec` - the cosmetic
  simulator is replaced by "drive the real device, then log what it actually
  did." `g_sim_bus` selects virtual vs gpio.

---

## 4. Device dispatch (uses the real NDDeviceCore API)

`dispatch(bus_cycle) -> bus_response`, a thin, LINQ-free switch over a registered
device table (`nd_device *g_devices[]`, each with its claimed IOX range):

```
  BUS_IOX_READ : find d with nd_device_claims(d, addr)
                    r.rdata = d->vt->read(d, addr);  r.drove_data = true
  BUS_IOX_WRITE: d->vt->write(d, addr, wdata)
  BUS_IDENT    : walk devices; first nonzero d->vt->ident(d, level) -> r.ident_code
  BUS_DMA      : hand to the device's nd_bus_hal (dma_start / dma_poll loop),
                 with the harness HAL providing memory (real ND mem later, a
                 simulated buffer now)
  every tick   : r.int_bits |= d->vt->tick(d)   -> drive BINT10-13
```

Registration mirrors the C# oracle: each core (line printer, floppy, ...) is
constructed with its thumbwheel/ident and IOX range and added to `g_devices[]`.
Storage-backed devices (floppy/smd) get their blocks from `ndm_media` via the
`nd_storage` seam, so an injected DMA read actually pulls from the attached
`/floppy/*.IMG` - closing the loop with the media manager already built.

---

## 5. Injection from the console

### 5.1 Two fidelities

```
  +--------------------+---------------------------------------------------+
  | signal-level       | `set <pin> <0|1>`, `int <lvl>` - already exist.   |
  | (existing)         | Poke individual pins. Kept for corner cases and   |
  |                    | for a future signal-accurate virtual mode.        |
  +--------------------+---------------------------------------------------+
  | transaction-level  | NEW: inject a whole cycle in one command. This is |
  | (recommended)      | the practical validation path.                    |
  +--------------------+---------------------------------------------------+
```

### 5.2 New transaction verbs (debug sub-shell)

```
  iox read  <addr-octal>              -> BUS_IOX_READ,  prints/logs the rdata
  iox write <addr-octal> <val-octal>  -> BUS_IOX_WRITE
  ident <10-13>                       -> BUS_IDENT
  dma read|write <addr> <words>       -> BUS_DMA   (supersedes today's `dma`)
```

Each builds a `bus_cycle`, pushes it to the virtual backend's queue; the bus loop
samples it, dispatches to the real device, drives the response, and the logger
shows the full round-trip. A device's interrupt then appears on the next tick and
can be answered with `ident`.

---

## 6. Where the loop runs

- **Phase 1: on core 0**, as a FreeRTOS task, `g_sim_bus = true`. Simplest to
  build and debug; no multicore hazards; enough to validate decode + dispatch +
  device + response + logging end to end.
- **Phase 2: move to core 1** bare-metal (the eventual home), fed by the virtual
  backend still. Same dispatch code.
- **Phase 3: gpio backend** on core 1 reads real pins; nothing above `sample()`
  changes. `g_sim_bus = false`.

This matches the existing `g_sim_bus` flag and the "core 1 parked until the bus
stage is enabled" note in `main.c`.

### 6a. The core-1 loop MUST run from SRAM, not flash/PSRAM  **[REQUIREMENT]**
The bare-metal core-1 loop (Phase 2/3) is timing-critical against real ND-bus
handshakes, so it must not stall on flash-XIP cache misses (a QSPI fetch is
hundreds of ns) and must NEVER execute from PSRAM (slower still — PSRAM is
data-only; today zero code lives at `0x11xxxxxx`, confirmed by `nm`).

RP2350-native placement (pico-sdk `pico/platform/sections.h`):
- **Code:** wrap every hot function the loop calls each cycle in
  `__time_critical_func(name)` (or `__not_in_flash_func(name)`) — the linker
  copies it into SRAM at boot so it runs with no flash latency. That means the
  gpio backend's `sample()`/`drive()`, the pin decode, the DMA/engine ticks, and
  the dispatch fast-path.
- **Hot data:** put the loop's per-cycle state (pin mirrors, cycle registers) in
  the RP2350's per-core single-cycle scratch banks via `__scratch_x(group)` /
  `__scratch_y(group)` — core 1 gets its own bank with no bus contention against
  core 0. All other loop data stays in SRAM; **never PSRAM** on the hot path.
- **Already correct:** `g_mem` (virtual ND memory) and pin state are SRAM;
  PSRAM holds only ndfs metadata + the log ring, which the bus loop never
  touches. Keep it that way — a bus-loop access to PSRAM would be a latency bug.

The virtual/core-0 loop (Phase 1, today) is NOT timing-critical and needs none
of this; these attributes are added when the loop moves to core 1.

---

## 7. Observability (already have it)

`drive()` emits `ndm_dbg_emit(...)` for each pin change / data / ident / device
event, so:
- `dash` shows live pins + last cycle,
- `/log.txt` captures the dated, device-tagged transcript (just validated),
- the reverse channel + these events together are a full closed-loop trace.

No new observability work - the debug logger is the scope.

---

## 8. Phases

```
  A  nd_bus_transport seam + virtual backend + device table + dispatch, on
     core 0. Register ONE device (line printer - TX-only, simplest). Inject
     `iox write` from UART; see LP consume it in /log.txt + dash.
  B  Add IDENT + interrupt round-trip (device raises int -> tick drives BINT ->
     `ident` answers). Validate the interrupt path.
  C  Add a storage device (floppy) with DMA via nd_bus_hal + ndm_media; inject
     `dma read`; confirm bytes come from the attached image.
  D  Move the loop to core 1 (virtual still). Multicore-safe the queues + logger.
  E  gpio backend (real pins). Physical bring-up; no change above the seam.
```

Phases A-C need no hardware beyond the board and are fully checkable now.

### Phase D status: DONE (validated on hardware, 2026-07-19)

> **⚠ SUPERSEDED (2026-07-19, same day): the bare-metal core-1 loop below was PIVOTED to a
> FreeRTOS task pinned to core 1 (`configNUMBER_OF_CORES 2`, SMP + affinity).** The current
> loop is `busloop_task` in `nd_busloop.c` (`xTaskCreateAffinitySet`, not
> `multicore_launch_core1_with_stack`). This section is kept as HISTORY — the cross-core
> plumbing (lock-free SPSC rings, the `queue_t` deadlock lesson) still holds and carried over,
> but "runs bare-metal / never calls FreeRTOS" is no longer literally true: the pinned task
> simply avoids the kernel on the 8 µs hot path as a latency choice. See CLAUDE.md / README.

The sample->dispatch->drive->tick loop ran bare-metal on core 1
(`multicore_launch_core1_with_stack`), launched from the core-0 service task
AFTER the scheduler is up (launching before it races the FreeRTOS SMP core
bring-up and core 1 never runs). Cross-core plumbing:

- **All core0<->core1 channels are lock-free SPSC rings (`nd_spsc.h`), NOT pico
  `queue_t`.** This is mandated by `include/FreeRTOSConfig.h`. `queue_t` takes a
  hardware spinlock + `save_and_disable_interrupts()` on every add/remove; on
  the core-1 hot path that both blows the 100 ns IDENT budget AND deadlocks
  against core 0's queue/FreeRTOS spinlocks. The deadlock was observed live:
  the first Phase-D build (queue_t inject ring) never delivered a single cycle
  to core 1 (`sampled` stuck at 0); switching to `nd_spsc` fixed it instantly.
  Channels: inject (0->1), char-out + storage-req (1->0), storage-rsp (0->1),
  and the `ndm_dbg` event pipe for CORE-1 emits (1->0, branched on
  `get_core_num()`; core-0 emits keep the local `queue_t`, which is now
  single-core and safe).
- **Core 1 NEVER calls FreeRTOS, FatFs/SD, printf/newlib, or malloc.** Storage
  (`ndm_media_read/write`) and printed characters marshal to core 0 via
  `nd_core1_bridge`; the core-0 service task does the actual I/O.

Validated: `iox write` injects reach core 1 (`sampled` advances), the LP char
bridge prints `[LP]`, IDENT/IRQ round-trips log, and `floppytest` DMA pulls real
sector data across the storage bridge - all with the loop on core 1.

**OPEN (tracked): a core-1 wedge whose root cause is not yet identified.** With
`g_core1_stack` at 4 KB, core 1 would lock up (heartbeat frozen) mid-session,
faulting on a trivial vtable call (`floppy_tick`, which is just
`return interrupt_bits`) - the signature of a corrupted `.bss`/vtable, i.e.
memory corruption, NOT a hang. Enlarging the stack to 16 KB + relocating it made
core 1 rock-solid under heavy stress (115+ injects, DMA, IRQ path). BUT the
stack canary shows only ~208 bytes of core-1 stack are ever used, so this was
NOT stack-depth overflow - the enlargement merely moved core 1's stack away from
whatever writes out of bounds near the old address. A canary at the stack bottom
(`nd_busloop_core1_stack_free_words()`, shown in `info`) is the live tripwire.
Finding the real out-of-bounds writer is a follow-up.

---

## 9. RTL-equivalence tie-in

The `bus_cycle` stream is exactly the stimulus the RTL gate needs. Feeding the
same sequence to (a) this dispatch over the C `nd_device` and (b) the Verilator
ND-120, then diffing `bus_response`, is the equivalence check in
`docs/rtl-gate-plan.md`. The virtual backend is that harness's driver - build it
once, use it for both validation and the gate.

---

## 10. Open decisions

1. Reuse `ndm_buscmd` (extend with a transaction command) vs a dedicated
   `queue_t` of `bus_cycle`. **[LEAN]** dedicated queue - `bus_cycle` is wider
   than the 8-byte `ndm_bus_cmd`, and keeping the transaction path separate from
   the signal-poke path is cleaner.
2. Device registry location - a new `src/bus/nd_devices.c` that constructs and
   registers the enabled cores, vs folding into the bus loop. **[LEAN]** separate
   registry (one place that owns the `nd_device` instances + their ctx).
3. DMA memory model in virtual mode - a fixed simulated RAM window vs pulling
   straight from `ndm_media`. **[LEAN]** for storage devices, the device core's
   own `nd_storage` already reaches `ndm_media`; the harness HAL only needs a
   small scratch for the "ND memory" side of a DMA. Confirm against how the C#
   oracle frames DMA (blocking-DMA + centralized storage contract).
4. Signal-accurate virtual mode (drive individual pins through a real decode) -
   defer until a specific decode bug needs it; transaction-level covers
   architecture validation.
