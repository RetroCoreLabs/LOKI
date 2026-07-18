# NDModulE — Bus Debug Logger & Timekeeping (design)

**Status: DESIGN / for approval (2026-07-18). No code written yet.**
Author target: the `debug` / `debugw` console features + the core-1→core-0 event pipe +
FAT `log.txt` sink + on-chip timekeeping, with a future ESP32-over-SPI clock-sync hook.

Grounded in the current tree (verified by reading, not assumed):
- `src/app/console.c` — core-0 FreeRTOS console task, polled USB-CDC line editor.
- `src/app/commands.c` — `Command{name,helpText,handler}` table; `console_enter_mode/exit_mode`
  gives full-screen "modes" (that is how `dos` works). Handler sig: `void h(const char *args)`.
- `src/hal/{rp2350-card,rig-tang}/bus_hal.c` — **both skeletons**; only `ndm_bus_hal_init()` exists.
- Root `CMakeLists.txt` — `NDM_ENABLE_FAT` / `NDM_ENABLE_DOS` option pattern; `ndmodule_core`
  static lib; core 1 is "bare-metal (bus loop)"; PSRAM present (BB48R = RP2350B, 8 MB PSRAM).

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
| Core 1 = bare-metal bus loop, ~100 ns IDENT / ~7 ns capture deadlines | Producer must be **wait-free**: a few stores, no locks, no malloc, no stdio, no FreeRTOS calls. |
| Core 0 = FreeRTOS (USB/FAT/SD) | Consumer is an ordinary task; it may block on USB/FAT. |
| Two cores, one direction of flow | **SPSC** (single-producer/single-consumer) ring in SRAM — the one lock-free structure that needs no critical section. |
| PSRAM present but shared with XIP | Keep the **hot** ring in SRAM. Use PSRAM only on the **core-0 side** as a big spill/cache buffer feeding FAT — never as the core-1 hot ring. **[ASSUMPTION]** PSRAM data access contends with core-1 XIP; SRAM ring avoids it. |
| NDDeviceCore is dependency-free by contract | The logger lives in NDModulE (`src/dbg/`), **not** in NDDeviceCore. Cores stay pico-sdk-free. |

---

## 3. Architecture (data flow)

```
   CORE 1  (bare metal, bus loop)                 CORE 0  (FreeRTOS)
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

## 4. The bus-event model

A fixed-size, trivially-copyable record (target **16 bytes**, cache-friendly, power-of-two ring):

```c
typedef enum : uint8_t {
    NDM_EV_ADDR_LATCH = 1,  /* BAPR: 24-bit address latched (+ R/W direction)      */
    NDM_EV_DATA_READ,       /* device→CPU data placed on the bus                    */
    NDM_EV_DATA_WRITE,      /* CPU→device data taken from the bus                   */
    NDM_EV_PIN_CHANGE,      /* a monitored control pin changed (BIOXE/BDRY/…)       */
    NDM_EV_IRQ_CHANGE,      /* summed interrupt state (levels 10–13) changed        */
    NDM_EV_IDENT,           /* OUTIDENT on a level → ident code returned            */
    NDM_EV_MARK,            /* user/text marker injected from core 0 (e.g. "boot")  */
} ndm_ev_type;

typedef struct {
    uint64_t ts_us;    /* time_us_64() sampled at emit (cheap MMIO read)            */
    uint32_t addr;     /* 24-bit bus address (or 0)                                 */
    uint16_t data;     /* 16-bit data word (or 0)                                   */
    uint8_t  type;     /* ndm_ev_type                                               */
    uint8_t  aux;      /* type-specific: R/W flag, pin id, irq bitmask, level/ident */
} ndm_dbg_event;       /* 16 bytes                                                  */
```

- **Timestamp is captured on core 1** as monotonic µs-since-boot (`time_us_64()` — a couple of
  timer reads, no formatting). Wall-clock date/time is applied **on core 0** at render time by adding
  the AON epoch (§9). This keeps core 1 free of any calendar math.
- `NDM_EV_IRQ_CHANGE.aux` carries the OR of `interrupt_bits` across all registered devices (bits
  10–13). The bus loop already computes this to drive the /BINT lines, so the logger just snapshots
  it — no new work. **[ASSUMPTION]** the future bus loop exposes that OR at the point it drives /BINT.

---

## 5. Emit API (compile-time + activation gated)

```c
/* src/dbg/ndm_dbg.h — included by the bus HAL / device tick on core 1 */
#if NDM_ENABLE_DEBUG
  void ndm_dbg_emit(uint8_t type, uint32_t addr, uint16_t data, uint8_t aux); /* wait-free */
  extern volatile uint32_t g_dbg_active;
  #define NDM_DBG_EMIT(t,a,d,x) do { if (g_dbg_active) ndm_dbg_emit((t),(a),(d),(x)); } while (0)
#else
  #define NDM_DBG_EMIT(t,a,d,x) ((void)0)   /* compiles to nothing */
#endif
```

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

### `debug` — serial stream (MVP)
- New root command. Turns on the USB-stream sink, sets `g_dbg_active`, and prints events as lines:
  ```
  12:04:31.442197  LATCH  addr=0177400 R
  12:04:31.442210  READ   addr=0177400 data=0000123
  12:04:31.443001  IRQ    lvl={11}          (sum across devices)
  12:04:31.443655  IDENT  lvl=11 ident=021
  ```
- A keypress (`q` / Ctrl-C) stops it and clears the gate. `debug off` also works non-interactively.

### `debugw` — VT220 dashboard
- Enters a **console mode** (reuses `console_enter_mode`, like `dos`) so it owns the screen until
  exit. ANSI/VT220 with colour, scroll-region split:
  ```
  ┌ NDModulE bus monitor ───────────────── 2026-07-18 12:04:31 ┐   ← top pane (fixed)
  │ PHASE: READ   /BIOXE:0 /BDRY:1 /BAPR:1 /BINACK:1            │     redrawn on change
  │ IRQ(sum): 10:· 11:● 12:· 13:·      last addr: 0177400 R     │
  │ last data: 0000123                 dropped: 0               │
  ├────────────────────────────────────────────────────────────┤
  │ 12:04:31.442  LATCH 0177400 R                               │   ← scroll region
  │ 12:04:31.442  READ  0177400 = 0000123                       │     (log tail)
  │ …                                                           │
  └────────────────────────────────────────────────────────────┘
  ```
- Uses `ESC[<top>;<bot>r` to set a scroll region for the log, `ESC[H`-addressed writes for the top
  pane, and SGR colours (green=idle, yellow=active, red=dropped/error). Redraw the top pane only when
  a field changes; append to the scroll region per event.
- Exit on `q` / Ctrl-] → `console_exit_mode()`, restore the screen (`ESC[r`, `ESC[2J`).
- **[ASSUMPTION]** the user's terminal honours VT220 scroll-regions + 8/16 colour. Degrade to a plain
  repaint if not (no cursor-save/restore reliance).

---

## 9. Timekeeping

**Chosen: on-chip AON timer now; ESP32 NTP-over-SPI later.** (Ronny, 2026-07-18.)

- RP2350 has **no legacy RTC** (that peripheral was removed vs RP2040). The pico-sdk provides
  `pico_aon_timer` (backed by **POWMAN**'s always-on timer on RP2350) with `aon_timer_start`,
  `aon_timer_set_time`/`_from_timespec`, `aon_timer_get_time` using `struct tm`/`timespec`.
  **[ASSUMPTION — verify against the RP2350 datasheet/SDK]** exact API names + that POWMAN keeps time
  across warm resets; it will **not** survive a full power-off without external backup.
- **New commands:**
  - `date` / `time` — print current wall clock.
  - `date YYYY-MM-DD` and `time HH:MM:SS` (or a combined `settime YYYY-MM-DD HH:MM:SS`) — set the AON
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
2. **Ring + consumer + emit API** — `src/dbg/` SPSC ring, `g_dbg_active`, `dbg_consumer` task, the
   `NDM_DBG_EMIT` macro, and the self-test producer (§5) so it runs with no bus loop.
3. **`debug`** serial-stream command (over the self-test source first).
4. **`debugw`** VT220 dashboard (mode, panes, colour, live state snapshot).
5. **Wire real events** — call `NDM_DBG_EMIT` from the bus loop when it lands (t03_sniff → fw_main).
6. **FAT `log.txt` + PSRAM cache** (`NDM_ENABLE_DEBUG_FILE`).
7. **ESP32 SPI clock-sync messages** — when the ESP32 link exists.

Phases 1–4 need **no bus pins** and run on the current `t01_blink` image → shippable/flashable now.

---

## 13. Open decisions (need Ronny)

1. ~~Ring primitive~~ — **DECIDED: pico-sdk `queue_t`** with non-blocking `queue_try_add/remove` (§6).
2. **Event size / timestamp width:** 16 B with 64-bit `ts_us` (proposed) vs 32-bit µs to shrink to
   12 B (needs wrap handling on core 0).
3. **`debugw` exit key** and whether `debug`/`debugw` are two commands or `debug` + `debug -w`.
4. **`log.txt` size cap + rotation** count (§10).
5. **Which control pins** the monitor tracks by name in the top pane (BAPR/BIOXE/BDRY/BINACK/OUTIDENT
   + /BINT10-13 proposed) — confirm the set from CONTROLLER-DESIGN.md pin map.
6. **`settime` syntax** — separate `date`/`time` vs one combined command.

---

## 14. What this does NOT change
- NDDeviceCore stays pico-sdk-free (logger lives in NDModulE `src/dbg/`).
- The bus-bring-up ladder (t02/t03) is unchanged; the logger *rides* the sniff rung and gives it its
  read-out. Nothing here drives a bus pin.
