# 2. Bus harness

*(Folds in the former `VIRTUAL-BUS-HARNESS.md`. Status: Phases A–D DONE and
validated on hardware; Phase E gpio backend is the unvalidated real-pins stage.)*

Goal: drive the ND-bus *from the console side* so the whole stack — bus decode →
device core (NDDeviceCore) → response — runs and is observable **before a single
physical pin is wired**, and so the same harness later becomes the RTL-equivalence
driver.

## 2.1 What is validated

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

## 2.2 The seam: one bus transport, two backends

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

### The transport interface (`src/bus/nd_bus_transport.h`)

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

### The virtual backend (`src/bus/nd_bus_virtual.c`)

- `sample()` pops the next injected `bus_cycle` from a small queue the reverse
  channel fills; returns `BUS_NONE` when empty.
- `drive()` folds the response into the SAME shared state the logger uses and emits
  the matching `ndm_dbg_emit(...)` events so `/log.txt` + `dash` show the real
  device output. This SUBSUMED the earlier cosmetic `dbg_bus_sim_exec` simulator:
  the harness drives the *real* device and then logs what it actually did.

### The real-pins backend (`src/bus/nd_bus_gpio.c`, `NDM_ENABLE_BUSGPIO`)

Samples the physical pins and drives the 74LVC574 latches through the ownership
arbiter (`nd_bus_arbiter.c`), which gates `/BD_OE_BUS`. Uses the portable decode in
`nd_bus_slave.c` (a byte-verified port of `NDBus.cpp` / `ND_BUS_SLAVE.v`) and the
DMA master in `nd_bus_master.c`. **UNVALIDATED against real hardware** — defaults
off; only the physical input-latch capture timing remains `TODO(hw)`. Host-tested
over a latch model (see chapter 7).

### The PIO backend (`src/bus/nd_bus_engine.pio`, `src/bus/nd_bus_pio.c`, `NDM_BUS_PIO`)

The same job with everything that has to be on time done by PIO programs: the whole
DMA cycle, the answers to IOX and IDENT, the two daisy chains. C (`nd_bus_pio.c`)
only decides and queues, using the same `nd_bus_slave.c` and `nd_bus_ident_gate.c`.
The backend meant for a real ND-100; the polled one above is too slow for its 8 µs
bus timer. Simulated on the host (`host_pio_bus`), **not run on hardware**. Design,
numbers and open points: `docs/design/PIO-BUS-ENGINE.md`.

## 2.3 Device dispatch (the real NDDeviceCore API)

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

## 2.4 Injection from the console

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

## 2.5 Bring-up phases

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

### Phase D: DONE (validated on hardware, 2026-07-19)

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

## 2.6 RTL-equivalence tie-in

The `bus_cycle` stream is exactly the stimulus the RTL gate needs. Feeding the same
sequence to (a) this dispatch over the C `nd_device` and (b) the Verilator ND-120,
then diffing `bus_response`, is the equivalence check. The virtual backend is that
harness's driver — built once, used for both console validation and the gate. (The
Verilator side is nd-120 territory; see the device-validation roadmap.)

## 2.7 Bus scenarios doc — keep it in sync

`docs/design/BUS-SCENARIOS.md` documents, per scenario (IOX read/write, IDENT,
interrupt, DMA read/write), how the bus interface handles each, with mermaid
sequence + flowchart diagrams, grounded in `nd_bus_slave.c`, `nd_bus_master.c`,
`nd_bus_arbiter.c`, `nd_bus_gpio.c`, `nd_busloop.c`. **Any change to bus-scenario
behaviour in those files MUST update BUS-SCENARIOS.md in the same change** — a stale
diagram is a trap the next reader will believe.
