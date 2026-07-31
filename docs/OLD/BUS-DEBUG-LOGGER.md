# NDModulE — Bus Debug Logger & Timekeeping (design)

**Status: PARTLY IMPLEMENTED. §1–12 are the original design (2026-07-18); §13b, §17 and
the "IMPLEMENTED" call-outs record what has since shipped.** Built and live on the board:
the core-1→core-0 event pipe (`src/dbg/ndm_dbg.c`), the `debug` stream + `dash` dashboard,
the FAT `/log.txt` PSRAM-cached sink, timekeeping (`date`/`time`/`settime`), the `iolog`
disk-op trace (§13b), and the on-board LED machine (§17). Still design-only: the ESP32
clock-sync hook (§9) and `log.txt` rotation (§10 open decision).
Author target: the `debug` / `debugw` console features + the core-1→core-0 event pipe +
FAT `log.txt` sink + on-chip timekeeping, with a future ESP32-over-SPI clock-sync hook.

Grounded in the current tree (verified by reading, not assumed):
- `src/app/console.c` — core-0 FreeRTOS console task, polled USB-CDC line editor.
- `src/app/commands.c` — `Command{name,helpText,handler}` table; `console_enter_mode/exit_mode`
  gives full-screen "modes" (that is how `dos` works). Handler sig: `void h(const char *args)`.
- `src/hal/{rp2350-card,rig-tang}/bus_hal.c` — **both skeletons**; only `ndm_bus_hal_init()` exists.
- Root `CMakeLists.txt` — `NDM_ENABLE_FAT` / `NDM_ENABLE_DOS` option pattern; `ndmodule_core`
  static lib; core 1 is the pinned bus-loop task (FreeRTOS SMP; was "bare-metal" pre-2026-07-19);
  PSRAM present (BB48R = RP2350B, 8 MB PSRAM).

> Assumptions are marked **[ASSUMPTION]**. Anything not so marked is read from the code above or is
> a settled requirement from Ronny (2026-07-18).

---

## 1. Goal

Observe the ND-bus interface from the USB serial terminal:

- **`debug`** — a plain serial *stream*: one line per bus event (pin change, address latched, data
  read/write, interrupt change, IDENT). This is the MVP.
- **`debugw`** — a VT220 colour *dashboard*: a fixed top pane showing **current** state (bus phase,
  pin state, summed interrupt state across all devices, last latched address, last data) and a
  scrolling activity log below.
- **File logging** — later: stream the same events to `log.txt` on the SD/FAT card, buffered through
  a PSRAM ring so a burst never drops entries.
- Every entry carries **date + time**.

Two hard requirements from Ronny:
1. **Compile-time enable/disable** — when off, zero code and zero cost on the bus path.
2. **Activation-gated at runtime** — even when compiled in, core 1 does the extra work *only* while
   the core-0 (USB) side has switched logging on.

---

## 2. Constraints that dictate the architecture

| Constraint (verified) | Consequence for this design |
|---|---|
| Core 1 = pinned bus-loop task on the 8 µs bus cycle (PIO owns the ~100 ns IDENT / ~7 ns capture) | Producer must be **wait-free** on the hot path: a few stores, no locks, no malloc, no stdio, no kernel calls. (A latency choice for the deadline — the task *may* use FreeRTOS off the hot path, but the emit path does not.) |
| Core 0 = FreeRTOS (USB/FAT/SD) | Consumer is an ordinary task; it may block on USB/FAT. |
| Two cores, one direction of flow | **SPSC** (single-producer/single-consumer) ring in SRAM — the one lock-free structure that needs no critical section. |
| PSRAM present but shared with XIP | Keep the **hot** ring in SRAM. Use PSRAM only on the **core-0 side** as a big spill/cache buffer feeding FAT — never as the core-1 hot ring. **[ASSUMPTION]** PSRAM data access contends with core-1 XIP; SRAM ring avoids it. |
| NDDeviceCore is dependency-free by contract | The logger lives in NDModulE (`src/dbg/`), **not** in NDDeviceCore. Cores stay pico-sdk-free. |

---

## 3. Architecture (data flow)

```
   CORE 1  (pinned bus-loop task)                 CORE 0  (FreeRTOS)
  ┌───────────────────────────────┐             ┌──────────────────────────────────┐
  │ bus HAL / device tick          │  SPSC ring  │ dbg_consumer task                 │
  │   NDM_DBG_EMIT(type,addr,data) │──(SRAM)────▶│  drain → fold into ONE            │
  │   • wait-free                  │  fixed-size │  ndm_dbg_state (latest values);   │
  │   • gated by g_dbg_active      │  events     │  both views read that struct:     │
  │   • drops++ if full (no block) │             │   • USB stream (debug) ┐ same     │
  │                                │             │   • VT220     (debugw) ┘ source   │
  │                                │             │   • PSRAM spill → FAT log.txt     │
  └───────────────────────────────┘             └──────────────────────────────────┘
             ▲                                              │ sets
             └──────────── g_dbg_active (1 word) ◀──────────┘  (activation gate)
```

- **One writer** (core 1), **one reader** (core 0) → a classic SPSC ring: producer owns `head`,
  consumer owns `tail`, both `volatile`, published with an ordering barrier. No mutex.
- **Overflow policy:** if the ring is full, core 1 increments a `dropped` counter and returns
  immediately (NEVER blocks). Core 0 surfaces "⟨N events dropped⟩" so loss is visible, not silent.
- **The activation gate** (`g_dbg_active`) is a single word core 0 sets. Core 1's emit is
  `if (!g_dbg_active) return;` first — so an idle build pays one predictable-branch load per event.

---

## 4. The message model — a device-tagged, fixed-size union envelope

**DECIDED (Ronny, 2026-07-18): a fixed-size envelope with the filterable fields at the top level and
a `union` payload keyed by message type.** Fixed-size (not TLV) because `queue_t` copies fixed-size
elements and a fixed record is the fastest to *create* on core 1 and to *parse/filter* on the
receiver — the explicit goal. Target **24 bytes**.

Every message carries **device identity** (type + unit) at the top level so the receiver can filter
("show only SMD unit 0", "hide terminal chatter") without decoding the union.

```c
/* Message discriminator. */
typedef enum : uint8_t {
    NDM_MSG_ADDR_LATCH = 1, /* BAPR: address latched (+ R/W direction)            */
    NDM_MSG_DATA_READ,      /* device→CPU data placed on the bus                  */
    NDM_MSG_DATA_WRITE,     /* CPU→device data taken from the bus                 */
    NDM_MSG_PIN_CHANGE,     /* a monitored control pin changed                    */
    NDM_MSG_IRQ_CHANGE,     /* summed interrupt state (levels 10–13) changed      */
    NDM_MSG_IDENT,          /* OUTIDENT on a level → ident code returned          */
    NDM_MSG_DEV_EVENT,      /* device-internal event (seek, char, error, …)       */
    NDM_MSG_MARK,           /* text marker injected from core 0 (e.g. "boot")     */
} ndm_msg_type;

/* Device class — the ONE canonical list, shared by emitter and receiver.
 * Lives NDModulE-side (the registrar knows each device's type + thumbwheel);
 * NDDeviceCore stays dependency-free and does NOT carry it. */
typedef enum : uint8_t {
    NDM_DEV_BUS = 0,        /* pure bus event, not tied to one device             */
    NDM_DEV_FLOPPY, NDM_DEV_SMD, NDM_DEV_SCSI, NDM_DEV_TERMINAL,
    NDM_DEV_LINEPRINTER, NDM_DEV_TAPE, NDM_DEV_HDLC, NDM_DEV_ETHERNET, NDM_DEV_RTC,
} ndm_dev_class;

/* Top-level flags (bitmask). */
enum { NDM_F_WRITE = 1<<0, NDM_F_ERROR = 1<<1 };

typedef struct {
    uint64_t ts_us;      /* time_us_64() at emit (cheap MMIO read; wall-clock applied on core 0) */
    uint32_t seq;        /* monotonic per-emit counter — detects gaps/ordering    */
    uint8_t  msg_type;   /* ndm_msg_type   ┐                                       */
    uint8_t  dev_type;   /* ndm_dev_class  │ TOP-LEVEL, filterable without         */
    uint8_t  dev_unit;   /* thumbwheel/unit│ touching the union                    */
    uint8_t  flags;      /* NDM_F_*        ┘                                       */
    union {                                 /* 4 bytes, keyed by msg_type          */
        struct { uint32_t addr; } latch;    /* addr in low 24 bits (dir in flags)  */
        struct { uint16_t data; } xfer;     /* data read/write                     */
        struct { uint16_t state, changed; } pin;  /* pin snapshot + changed mask   */
        struct { uint8_t sum, level; } irq; /* OR of interrupt_bits + which level  */
        struct { uint8_t level; uint16_t code; } ident;
        struct { uint8_t code; uint8_t a, b, c; } dev; /* device-specific detail   */
        char text[4];                       /* short marker tag (longer via seq of MARKs) */
    } u;
} ndm_msg;               /* 24 bytes; POD, trivially copyable into queue_t         */
```

- **Timestamp captured on core 1** as monotonic µs-since-boot (`time_us_64()`, no formatting).
  Wall-clock is applied **on core 0** at render (§9) — core 1 does no calendar math.
- **Device tag is set at emit.** For bus-level messages the bus loop knows which device (if any) the
  strobed address decodes to, so it fills `dev_type`/`dev_unit`; unmatched bus traffic is `NDM_DEV_BUS`.
  Device-internal `NDM_MSG_DEV_EVENT`s are tagged by the device driver's call site.
- **Colour lives nowhere in here.** The message is pure data + tags; the receiver colours it from the
  theme (§8). That is what keeps presentation configurable without touching the wire format.
- `NDM_MSG_IRQ_CHANGE.u.irq.sum` = OR of `interrupt_bits` across all devices (bits 10–13), which the
  bus loop already computes to drive /BINT. **[ASSUMPTION]** it exposes that OR at the /BINT drive point.

---

## 5. Emit API (compile-time + activation gated)

```c
/* src/dbg/ndm_dbg.h — included by the bus HAL / device tick on core 1 */
#if NDM_ENABLE_DEBUG
  /* Fills ts_us/seq itself; caller passes the discriminator, device tag, flags
   * and the 4-byte payload. Wait-free (queue_try_add). */
  void ndm_dbg_emit(uint8_t msg_type, uint8_t dev_type, uint8_t dev_unit,
                    uint8_t flags, uint32_t payload);
  extern volatile uint32_t g_dbg_active;
  #define NDM_DBG_EMIT(mt,dt,du,fl,pl) \
      do { if (g_dbg_active) ndm_dbg_emit((mt),(dt),(du),(fl),(pl)); } while (0)
  /* Convenience wrappers keep call sites terse, e.g.:
   *   NDM_DBG_LATCH(NDM_DEV_SMD, unit, addr, is_write)
   *   NDM_DBG_DEV(NDM_DEV_LINEPRINTER, unit, DEV_CHAR, byte)          */
#else
  #define NDM_DBG_EMIT(mt,dt,du,fl,pl) ((void)0)   /* compiles to nothing */
#endif
```
The 4-byte `payload` is reinterpreted into the right `union` arm by `msg_type` inside `ndm_dbg_emit`
(a single 32-bit store — no per-arm branching on the hot path).

- With `NDM_ENABLE_DEBUG=OFF` the macro is **gone** — no ring, no counter, no branch. That is the
  "save space/performance" switch.
- With it ON but no session active, cost = one load + not-taken branch per event.
- The bus loop sprinkles `NDM_DBG_EMIT(...)` at the natural points: after BAPR latches an address,
  after a device Read/Write, when the /BINT OR changes, on OUTIDENT/IDENT. **These call sites land
  when the bus loop is written (t03_sniff→fw_main); the API is defined now so it is ready.**

### Testing before the bus loop exists
A hidden `debug test` subcommand (or a compile-time `NDM_DBG_SELFTEST`) makes **core 0** inject
synthetic events through a second producer path, so the whole pipe (ring → consumer → USB/VT220 →
FAT) is exercised on the current rung-1 image with **no bus pins touched**. This decouples the logger
from the bus-bring-up blocker entirely.

---

## 6. The SPSC ring (`src/dbg/ndm_ring.c`)

- `ndm_dbg_event buf[NDM_DBG_RING_LEN]` in **SRAM**, `NDM_DBG_RING_LEN` a power of two (e.g. 1024
  events = 16 KiB) — sized by a CMake cache var.
- `volatile uint32_t head` (producer), `volatile uint32_t tail` (consumer), free-running; index =
  `& (LEN-1)`. Full = `head - tail == LEN`.
- Producer: compute slot, store event fields, then publish `head` with a release barrier
  (`__dmb()` / `atomic_store_explicit(..., release)`). Consumer reads with the acquire pair.
- `volatile uint32_t dropped` — bumped by the producer on a full ring; consumer reads & reports,
  then it is cleared.

**DECIDED (Ronny, 2026-07-18): reuse pico-sdk `queue_t`** (`pico_util`) rather than a hand-rolled
ring. Its spinlock is short and core-1-safe; core 1 uses the non-blocking `queue_try_add()` so a full
queue returns `false` immediately (→ `dropped++`, never a stall). Core 0 uses `queue_try_remove()`
in a drain loop. This trades a possible brief core-1 spin (if core 0 holds the lock mid-add) for far
less code and a battle-tested structure. If that spin ever shows up against the 7 ns capture budget,
revisit the hand-rolled wait-free variant — the emit call site does not change either way.

---

## 7. Core-0 consumer + the shared live-state struct

**`debug` and `debugw` read from the SAME core-0 source** (Ronny, 2026-07-18). There is exactly one
authoritative model on the USB side; the two commands are just two *renderings* of it — never two
independent readers of the ring. The consumer owns it; the commands only read it.

### The shared state (`ndm_dbg_state`, core-0-owned, single instance)
As it drains each event, the consumer folds it into one struct that always holds the **latest**
values — the "current state" the top pane needs, and the same fields the stream annotates:

```c
typedef struct {
    /* latest bus snapshot (updated per event) */
    uint8_t  phase;        /* IDLE / READ / WRITE                                   */
    uint16_t pins;         /* bitmask: BAPR,BIOXE,BDRY,BINACK,OUTIDENT,/BINT10-13   */
    uint8_t  irq_sum;      /* OR of interrupt_bits across all devices (levels 10-13)*/
    uint32_t last_addr;    /* last latched address        */
    uint8_t  last_rw;      /* direction of that latch     */
    uint16_t last_data;    /* last data read or written   */
    uint16_t last_ident;   /* last IDENT (level<<8 | code) */
    uint8_t  last_dev_type;/* device class of the last event (for the header) */
    uint8_t  last_dev_unit;/* its unit/thumbwheel                             */

    /* optional per-device-class activity (for the dashboard + filtering):
     * last-seen ts + a small event counter per (class,unit). Kept tiny. */
    /* ndm_dev_activity dev[NDM_DEV_COUNT][NDM_MAX_UNITS];  // see §8 filtering */

    /* counters / bookkeeping */
    uint64_t last_ts_us;   /* ts of the most recent event */
    uint32_t events;       /* total folded                */
    uint32_t dropped;      /* pulled from the ring's drop counter */
    bool     clock_valid;  /* has the AON clock been set?  */
} ndm_dbg_state;

/* single instance, core-0 only; readers take a snapshot copy under a short guard */
const ndm_dbg_state *ndm_dbg_state_get(void);   /* or ndm_dbg_state_snapshot(dst) */
```

- The struct is **core-0-local** — it is fed only by the consumer draining the SRAM ring, so no
  cross-core locking is needed to maintain it. A reader (`debugw` redraw) either reads it directly
  (same task context if rendering happens in the consumer) or copies a snapshot under a brief guard.
- **[ASSUMPTION]** rendering runs in the consumer task (or a task at the same priority), so "read the
  struct" needs no heavy synchronisation. If a *separate* command task reads it, add a snapshot copy.

### The consumer task
While any sink is active it:
1. Drains the ring in batches.
2. **Folds each event into `ndm_dbg_state`** (updates the fields above).
3. Fans the event out to the **active** sinks: the `debug` stream printer, the `debugw` renderer
   (top pane from the struct, scroll line from the event), and the FAT writer.
4. Surfaces `dropped` as an inline notice.
When no sink is active it sleeps and clears `g_dbg_active`, so core 1 does nothing either.

---

## 8. The console surface

Both commands render the **one** `ndm_dbg_state` (§7) + the shared event feed — `debug` prints the
event as a line and lets the struct back its summaries; `debugw` paints the struct in the top pane
and the events in the scroll region. Neither owns its own copy of the truth.

### `debug` — a console sub-shell (mode), like `dos` (IMPLEMENTED)
`debug` ENTERS a `debug>` mode (via `console_enter_mode`); `exit` leaves it (like `dos`). Inside:
- `filter [dev] [unit] [msg] | clear` — set/replace the filter (e.g. `filter smd 0 irq`); `filters`
  shows it. A match on the top-level `dev_type`/`dev_unit`/`msg_type` fields — no union decode.
- `state` — the current bus state from the shared `ndm_dbg_state` (phase, irq sum, last addr/data/ident).
- `dump` — stream matching events; **any key** returns to `debug>`. Each line carries the device tag:
  ```
  +3.142197  SMD/0   LATCH  0154000 R
  +3.142210  SMD/0   READ   = 000123
  +3.143001  BUS     IRQ    sum=01 lvl=11
  +3.143655  SMD/0   IDENT  lvl=11 ident=21
  ```
- `test [n]` — inject synthetic events then dump (proves the pipe with no bus pins).
- `dash` — the `debugw` colour view (Phase 4; declines cleanly for now).
- **Reuse:** the filter, the shared `ndm_dbg_state`, and `dbg_run_view(sink)` (the run-until-key loop)
  are factored so `debugw` is just `dbg_run_view(SINK_DASH)` — a second render sink, same machinery.

### `debugw` — colour dashboard (ANSI, not VT220-specific)
- Enters a **console mode** (reuses `console_enter_mode`, like `dos`) so it owns the screen until
  exit. Plain **ANSI**: a scroll region for the log + addressed writes for a fixed header.
  ```
  ┌ NDModulE bus monitor ───────────────── 2026-07-18 12:04:31 ┐   ← header (fixed)
  │ PHASE: READ   BAPR:1 BIOXE:0 BDRY:1 BINACK:1 OUTID:1        │     redrawn on change
  │ IRQ(sum): 10·  11●  12·  13·      last: SMD/0 0154000 R     │     (colour by role)
  │ last data: 0000123                 dropped: 0               │
  ├────────────────────────────────────────────────────────────┤
  │ 12:04:31.442  SMD/0  LATCH 0154000 R                        │   ← scroll region
  │ 12:04:31.442  SMD/0  READ  0154000 = 0000123               │     (colour per device)
  └────────────────────────────────────────────────────────────┘
  ```
- Mechanics: `ESC[<top>;<bot>r` scroll region, `ESC[H`-addressed header writes, SGR colour from the
  **theme** (below). Redraw the header only when a field changes; append to the scroll region per event.
  Same optional class/unit filter as `debug`.
- Exit on `q` / Ctrl-] → `console_exit_mode()`, restore (`ESC[r`, `ESC[2J`).
- **[ASSUMPTION]** the terminal honours ANSI scroll-regions + 16 colour (essentially universal). If
  colour is off (see below) it degrades to a plain repaint — no cursor-save/restore reliance.

### Colour theme & config (ANSI, file-configurable)
- **Semantic roles, not hard-coded colours.** The renderer colours by *role*: `pin_hi`, `pin_lo`,
  `error`, `addr`, `data`, `irq`, and one colour **per device class** (SMD, SCSI, floppy, terminal,
  line-printer, …) so each device's lines are visually distinct. A small `theme[role] → ANSI SGR`
  table holds the defaults.
- **`colour` command:** `colour on` / `colour off` (mono fallback) / `colour reload` (re-read the
  file). Off means no escape codes at all — safe for a dumb capture.
- **FAT config file `debug.cfg`** (root of the SD card), loaded at boot if present, e.g.:
  ```
  # role      = ansi-sgr
  error       = 1;31      # bold red
  smd         = 36        # cyan
  scsi        = 35        # magenta
  lineprinter = 33        # yellow
  pin_hi      = 32
  pin_lo      = 90
  ```
  Missing file → built-in defaults. Missing role line → that role keeps its default. Parsing is a
  tiny `role = number[;number…]` reader (FatFs is already present under `NDM_ENABLE_FAT`).
- **Rejected: full termcap/terminfo.** It is a terminal-capability *database* aimed at portability
  across many terminal types; here the firmware talks to one known terminal, so a role→SGR file gives
  the same practical result at a fraction of the code. (A termcap *subset* remains possible later if a
  real need appears.)

---

## 9. Timekeeping

**Chosen: on-chip AON timer now; ESP32 NTP-over-SPI later.** (Ronny, 2026-07-18.)

- RP2350 has **no legacy RTC** (that peripheral was removed vs RP2040). **VERIFIED against the
  installed SDK 2.3.0** (`pico_aon_timer/include/pico/aon_timer.h`): `aon_timer_start_calendar`,
  `aon_timer_set_time_calendar`, `aon_timer_get_time_calendar`, `aon_timer_is_running` — all using
  `struct tm`; the calendar path converts via `pico_mktime`, and `pico_aon_timer` pulls in
  `hardware_powman` on RP2350. Confirmed compiles+links into the firmware.
  **[STILL UNVERIFIED]** on-chip runtime behaviour (needs a flash + `settime` on the board) and whether
  POWMAN retains time across warm reset; it will **not** survive a full power-off without external backup.
- **IMPLEMENTED (Phase 1, `src/app/timekeep.c`):** `tk_set_calendar()` is the single setter that both
  `settime` and the future ESP32 clock-sync call. `settime` is the authoritative setter; `date`/`time`
  are display-only (one setter = no ambiguity about the time-of-day when only a date is given).
- **Commands as built:**
  - `date` / `time` — print current wall clock (or "clock not set").
  - `settime YYYY-MM-DD HH:MM:SS` — set the AON
    timer. Until set, log lines fall back to `+<µs-since-boot>` relative stamps (clearly marked).
- **Render path:** core-0 keeps `epoch`: the wall-clock instant corresponding to a known
  µs-since-boot reference. Each event's `ts_us` → wall clock = `epoch + (ts_us - ref_us)`. Sub-second
  precision (µs) comes from `ts_us`; the calendar part from the AON timer.

### Future: ESP32 Wi-Fi/NTP over SPI
Ties into the existing companion-SPI plan (see NDDeviceCore memory *terminal-connect-plan*: ESP32 on
SPI0 GPIO4-7 + GPIO0/1, the same mux that carries terminal/HDLC channels). The ESP32 gets time from
NTP and **pushes** it to the Pico. Reserve two message types in the (to-be-defined) ESP32↔Pico SPI
protocol:
- `MSG_CLOCK_SET  { unix_seconds:u64, nanos:u32, source:u8 }` — ESP32 → Pico, sets/steps the AON clock.
- `MSG_CLOCK_REQ  {}` / `MSG_CLOCK_ACK { … }` — Pico asks / ESP32 answers (boot-time sync).
The Pico applies `MSG_CLOCK_SET` exactly as the `settime` command does — one code path. **[ASSUMPTION]**
these ride the same framed SPI mux as terminals/HDLC; the mux framing is not designed yet (separate doc).

---

## 10. FAT `log.txt` sink + PSRAM cache (later phase)

- Sink writes formatted lines to `log.txt` on the SD/FAT volume (FatFs already in the tree, gated by
  `NDM_ENABLE_FAT`). Opened append, flushed on a timer / N-line boundary.
- **PSRAM ring** (core-0 side) sits between the consumer and FatFs so an SD write stall (block erase,
  ~ms) doesn't back-pressure the SRAM ring: consumer copies events into the big PSRAM buffer fast,
  a separate writer drains PSRAM → FatFs. Sized in MiB (8 MB PSRAM). **[ASSUMPTION]** `hardware_psram`
  memory-maps the 8 MB so it is usable as a plain array; confirm the SDK 2.3 PSRAM init + address.
- Rotation: cap `log.txt`, roll to `log.001` etc. **Decision needed (§13):** size cap + rotation count.

---

## 11. Compile-time flags (CMake)

Mirror the existing `NDM_ENABLE_FAT/DOS` pattern in the root `CMakeLists.txt`:

```cmake
option(NDM_ENABLE_DEBUG  "Bus debug logger (debug/debugw commands, core1→core0 event ring)" ON)
option(NDM_ENABLE_DEBUG_FILE "Stream the debug log to FAT log.txt (needs FAT + PSRAM)" OFF)
set(NDM_DBG_RING_LEN 1024 CACHE STRING "SPSC event ring length (power of two)")
```
- `NDM_ENABLE_DEBUG=OFF` → `NDM_DBG_EMIT` compiles out entirely; `src/dbg/*` not built.
- `NDM_ENABLE_DEBUG_FILE=ON` requires `NDM_ENABLE_FAT=ON` (fatal error otherwise, like DOS).
- Propagate as `target_compile_definitions` on `ndmodule_core`; add `src/dbg/*.c` to it; the `debug`
  /`debugw` rows join `ROOT_COMMANDS` under `#if NDM_ENABLE_DEBUG`, and `date`/`time` unconditionally.

---

## 12. Phased implementation plan

1. **Timekeeping** — `pico_aon_timer` wrapper + `date`/`time`/`settime` commands. Standalone, testable
   on the current image immediately.
2. **Ring + consumer + emit API — DONE** (`src/dbg/ndm_dbg.{c,h}`): `queue_t` transport,
   `g_dbg_active` gate, `dbg_consumer` task, `NDM_DBG_EMIT` macro, 24-byte device-tagged message
   (uint32 packed payload), self-test producer. `NDM_ENABLE_DEBUG` CMake option; `ndm_dbg_init()`
   started from `main`; `DEBUG` shown in `build`.
3. **`debug`** command — DONE (basic): `debug on|off|test [n]|status`; stream prints tagged lines.
   Device-tag *filtering* (`debug smd 0`) still TODO.
4. **`debugw`** ANSI colour dashboard (mode, header, scroll region) + `colour`/`debug.cfg` theme.
5. **Wire real events** — call `NDM_DBG_EMIT` from the bus loop / device drivers when the bus loop
   lands (the bus-stage compile flag on the single `ndmodule` firmware).
6. **FAT `log.txt` + PSRAM cache** (`NDM_ENABLE_DEBUG_FILE`).
7. **ESP32 SPI clock-sync messages** — when the ESP32 link exists.

Phases 1–4 need **no bus pins** and run on the single `ndmodule` firmware (bus stage off) →
shippable/flashable now.

---

## 13. Open decisions (need Ronny)

1. ~~Ring primitive~~ — **DECIDED: pico-sdk `queue_t`** with non-blocking `queue_try_add/remove` (§6).
2. ~~Event model~~ — **DECIDED: 24-byte fixed device-tagged union envelope** (§4), 64-bit `ts_us`.
3. ~~Colour~~ — **DECIDED: ANSI + FAT `debug.cfg` role→SGR** (§8); termcap rejected. **DECIDED: two
   commands** `debug` (stream) + `debugw` (dashboard).
4. ~~`settime`~~ — **DECIDED & BUILT: `settime` is the single setter; `date`/`time` display-only** (§9).
5. **`debugw` exit key** — proposed `q` / Ctrl-] (minor).
6. **`log.txt` size cap + rotation** count (§10).
7. **Which control pins** the monitor names in the header (BAPR/BIOXE/BDRY/BINACK/OUTIDENT + /BINT10-13
   proposed) — confirm the set from CONTROLLER-DESIGN.md pin map.

---

## 13b. Disk-I/O activity trace — `iolog` (IMPLEMENTED 2026-07-30/31)

A focused trace built ON TOP of the pipe above: **one line per resolved disk block
op** (floppy / SMD read or write), separate from the full bus stream. Grew out of
"I want to see which sectors get read/written", and now also drives the on-board
activity LED (§17).

**The event.** A new message type `NDM_MSG_IO_OP` (appended after `NDM_MSG_MARK` —
never renumber) carries a resolved op in the 32-bit payload:

```
payload = lba(bits 11-31, 21 bits) | words(bits 0-10, 11 bits)
dev_type = ndm_dev_class (FLOPPY/SMD/…)   dev_unit = drive
flags: NDM_F_WRITE = write op   NDM_F_ERROR = the op failed
```

Rendered (ndm_dbg_fmt.c) as e.g. `SMD /0  IO  RD lba=1234 n=512w`. Packing limits
(documented in `ndm_dbg.h`): LBA ≤ 2²¹−1 sectors (2 GiB at 1 KiB/sector — covers the
825 MB SMD with margin), words ≤ 2047 (one storage chunk ≤ one ND page = 1024 words).
A transfer larger than one chunk emits one row **per chunk** — each row is exactly one
SD/FatFs block op, which is what the bridge actually performs.

**Where it is emitted — NOT core 1.** Unlike the bus events, `IO_OP` is emitted from
**core 0**, inside `nd_core1_bridge_service()` — the single funnel every controller's
SD I/O crosses (see `src/bus/nd_core1_bridge.c`). So it costs the core-1 8 µs bus
deadline **nothing**, needs no core-1 emit, and touches **no** NDDeviceCore file
(the nd-120 equivalence gate is unaffected). The bridge sees only a *byte position*
(block size is "the driver's business", `nd_storage.h`), so the LBA is reconstructed
per controller from the drivers' own rules — SMD = 1024 B/sector (`nd_smd.c`
`ND_SMD_SECTOR_BYTES`); floppy = 512 vs 1024 by image size, matching
`nd_floppy_dma.c read_format_bits()` — cited so they cannot drift.

**Two independent sinks, sharing `/log.txt`:**

| Command | Sink | Notes |
|---|---|---|
| `iolog on` / `off` | **file** `/log.txt` (PSRAM-cached, §10) | independent of the full `log` — captures ONLY the op rows, none of the bus firehose. `g_dbg_active` follows the full-trace intent only, so `iolog` alone does not wake the core-1 bus-event macro. |
| `iolog con on` / `off` | **console** (USB-CDC), live | idle-drained, CDC-gated ring (below). `blink`-free — no keepalive interference. |
| `iolog` | — | status: file/console state + rows dropped to a full ring |

The file is opened when EITHER intent goes on and closed only when BOTH are off.

**Console echo = idle-drained, CDC-gated, bounded ring (no stall, bounded memory).**
The consumer task never prints the row itself (printing there could block on a busy
CDC). Instead it drops the `ndm_msg` into a fixed **64-entry SPSC ring** (~1.5 KB,
allocated once). A dedicated **lowest-priority** drain task (`ioecho_task`,
`tskIDLE_PRIORITY`, pinned core 0) prints a row **only** when core 0 is otherwise
idle AND USB-CDC is connected with room for the whole line
(`tud_cdc_connected()` + `tud_cdc_write_available()`). If CDC is busy/absent the row
**waits** in the ring — no blocking, no priority inversion of the interactive console.
The **only** place a row is ever dropped is a full ring (producer `try_add` fails,
counted and shown in `iolog` status) — so memory stays flat no matter how hard the
disks are hammered. (Adds `pico_stdio_usb` to `ndmodule_core` so the CDC-ready calls
resolve; the executable already enabled USB stdio, this only exposes the headers.)

Both sinks were verified live on the Olimex: correct controller/unit/LBA/count,
CHS→LBA linear per cylinder, the write/read-back round-trip visible as `WR lba=N`
then `RD lba=N`, and a 12-op burst drained in order with the console never stalling.

## 14. What this does NOT change
- NDDeviceCore stays pico-sdk-free (logger lives in NDModulE `src/dbg/`). The `ndm_dev_class` enum is
  NDModulE-side; NDDeviceCore does not learn about logging or device classes.
- Nothing here drives a bus pin. The bus-bring-up stages are compile-time flags on the single
  `ndmodule` firmware (bus **off** by default — the documented "prove capture before driving" safety);
  the logger *is* the read-out for the sniff stage when it is enabled.

---

## 15. Firmware structure (naming realignment, Ronny 2026-07-18)
- **One firmware, `ndmodule` → `ndmodule.uf2`**, built from `src/main.c`. No ladder of `t0x`
  executables — the same base with compile-time on/off features (`NDM_ENABLE_FAT/DOS/DEBUG/…`).
- The former bring-up rungs (blink / gpio-walk / sniff / full-bus) become **compile-time stages**, not
  separate programs; the bus stage defaults **off** so a default build touches no bus pin — the same
  safety the ladder gave, expressed as a flag.

---

## 17. On-board LED — keepalive / I/O-activity machine (IMPLEMENTED 2026-07-31)

The single user LED (GPIO25, "User_Led" per the BB48R manual, `PICO_DEFAULT_LED_PIN`)
is no longer a fixed 500 ms blink. `src/app/ndm_led.c` runs a small state machine on a
low-priority core-0 task and is controlled by the root `led` command:

| Mode | Behaviour |
|---|---|
| `auto` (default) | Steady **keepalive** blink (500 ms) until the FIRST disk block op, then **I/O-activity** indication — LED lit ~120 ms per read/write, each op EXTENDING the lit window so heavy I/O reads near-solid and a lone op is a clear flash. Falls back to keepalive after **30 s** with no I/O. A reset always starts in keepalive. |
| `keepalive` (alias `blink`) | force the steady heartbeat |
| `io` | force pure I/O-activity indication |
| `on` / `off` | force solid on / off |

Bare `led` prints the mode and whether it is presently showing I/O. The mode is **not
persisted** — a reset returns to `auto` by design ("fall back to blink on reset").

**The activity signal is the storage bridge's op-counter, not the debug pipe.**
`nd_core1_bridge_io_count()` is a cheap monotonic count bumped on EVERY block op on
core 0, independent of `iolog` — so the LED reflects real disk activity whether or not
any trace is enabled, and the bridge stays ignorant of the LED (the LED module polls
the counter; the counter does not know about the LED). This is the same core-0 funnel
that emits `IO_OP` (§13b), so the LED and the `iolog` trace share one source of truth.
