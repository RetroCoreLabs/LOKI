/**************************************************************************
** BUS DEBUG LOGGER - core1→core0 event pipe + shared live state          **
**                                                                        **
** Phase 2 of docs/OBSERVABILITY.md (was BUS-DEBUG-LOGGER.md): the       **
** transport and the                                                     **
** consumer, exercised by a self-test source so the whole pipe runs on the **
** current image with NO bus pins. The real bus loop will call the SAME    **
** NDM_DBG_EMIT() macro when it lands.                                     **
**                                                                        **
** DESIGN (see the doc):                                                  **
**   - Producer (core 1 later; the self-test on core 0 for now) emits a    **
**     fixed-size, device-tagged message. Emit is compile-time gated       **
**     (NDM_ENABLE_DEBUG) AND runtime activation-gated (g_dbg_active), and  **
**     wait-free: a full queue drops (counter++), never blocks.            **
**   - Transport = a pico-sdk queue_t (short internal spinlock; core 1 uses **
**     the non-blocking queue_try_add).                                    **
**   - Consumer (core-0 FreeRTOS task) drains the queue, folds each message **
**     into ONE shared ndm_dbg_state, and feeds the active sink(s). Both    **
**     `debug` (stream, this phase) and `debugw` (dashboard, later) read    **
**     that one state - never the queue directly.                          **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_DBG_H
#define NDM_DBG_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#if NDM_ENABLE_DEBUG

/* Message discriminator - what kind of event this is. */
typedef enum
{
    NDM_MSG_ADDR_LATCH = 1, /* BAPR: address latched (direction in flags)      */
    NDM_MSG_DATA_READ,      /* device→CPU data on the bus                      */
    NDM_MSG_DATA_WRITE,     /* CPU→device data on the bus                      */
    NDM_MSG_PIN_CHANGE,     /* a monitored control pin changed                 */
    NDM_MSG_IRQ_CHANGE,     /* summed interrupt state (levels 10-13) changed   */
    NDM_MSG_IDENT,          /* OUTIDENT on a level → ident code returned       */
    NDM_MSG_DEV_EVENT,      /* device-internal event (seek, char, error, …)    */
    NDM_MSG_MARK,           /* text/user marker                                */
    NDM_MSG_IO_OP           /* resolved disk block I/O op (floppy/SMD read/write) */
} ndm_msg_type;

/* Device class - the ONE canonical list, shared by emitter and receiver.
 * NDModulE-side only; NDDeviceCore stays free of it. Keep in sync with the
 * DEV_NAMES table in ndm_dbg.c. */
typedef enum
{
    NDM_DEV_BUS = 0,        /* pure bus event, not tied to one device          */
    NDM_DEV_FLOPPY,
    NDM_DEV_SMD,
    NDM_DEV_SCSI,
    NDM_DEV_TERMINAL,
    NDM_DEV_LINEPRINTER,
    NDM_DEV_TAPE,
    NDM_DEV_HDLC,
    NDM_DEV_ETHERNET,
    NDM_DEV_RTC,
    NDM_DEV_WINCHESTER,
    NDM_DEV_COUNT
} ndm_dev_class;

/* Top-level flags (bitmask). */
enum
{
    NDM_F_WRITE = 1u << 0,  /* transfer / latch is a WRITE                     */
    NDM_F_ERROR = 1u << 1   /* the device flagged an error                    */
};

/**
 * One log message. Fixed size, POD, trivially copyable into the queue_t.
 * The 32-bit `payload` is packed by `msg_type` (documented in ndm_dbg.c):
 *   ADDR_LATCH : addr (24-bit)
 *   DATA_*     : data (16-bit)
 *   PIN_CHANGE : state(low16) | changed(high16)
 *   IRQ_CHANGE : sum(low8) | level(bits 8-15)
 *   IDENT      : code(low16) | level(bits 16-23)
 *   DEV_EVENT  : code | a<<8 | b<<16 | c<<24
 *   MARK       : four packed chars
 *   IO_OP      : lba(bits 11-31, 21 bits) | words(bits 0-10, 11 bits).
 *                dev_type = ndm_dev_class (FLOPPY/SMD/…), dev_unit = drive,
 *                flags: NDM_F_WRITE = write op, NDM_F_ERROR = the op failed.
 *                Packing limits: LBA <= 2^21-1 sectors (2 GiB at 1 KiB/sector -
 *                covers the 825 MB SMD with margin) and words <= 2047 (one
 *                storage chunk is <= one ND page = 1024 words, so it fits). A
 *                transfer larger than one chunk emits one IO_OP row PER chunk -
 *                each row is exactly one SD/FatFs block op, which is what the
 *                bridge actually performs. See nd_core1_bridge.c (the packer).
 */
typedef struct
{
    uint64_t ts_us;     /* time_us_64() at emit (wall clock applied on render) */
    uint32_t seq;       /* monotonic per-emit counter (gap detection)          */
    uint8_t  msg_type;  /* ndm_msg_type   ┐                                    */
    uint8_t  dev_type;  /* ndm_dev_class  │ top-level, filterable              */
    uint8_t  dev_unit;  /* thumbwheel/unit│                                    */
    uint8_t  flags;     /* NDM_F_*        ┘                                    */
    uint32_t payload;   /* packed per msg_type (see above)                     */
} ndm_msg;

/* The shared live state - latest values, folded by the consumer. Core-0-owned;
 * both `debug` and `debugw` read it (never the queue). */
typedef struct
{
    uint8_t  phase;         /* 0 idle / 1 read / 2 write                       */
    uint16_t pins;          /* last pin snapshot                               */
    uint8_t  irq_sum;       /* OR of interrupt_bits across devices (10-13)     */
    uint32_t last_addr;     /* last latched address                            */
    uint8_t  last_rw;       /* 1 = that latch was a write                      */
    uint16_t last_data;     /* last data read/written                          */
    uint16_t last_ident;    /* last IDENT code                                 */
    uint8_t  last_dev_type; /* device class of the last event                  */
    uint8_t  last_dev_unit; /* its unit                                        */
    uint64_t last_ts_us;    /* ts of the most recent event                     */
    uint32_t events;        /* total folded                                    */
    uint32_t dropped;       /* messages the producer had to drop (queue full)  */
} ndm_dbg_state;

/* Activation gate: the producer checks this FIRST, so an idle build pays one
 * load + not-taken branch per potential event. Core 0 sets it. */
extern volatile uint32_t g_dbg_active;

/** Create the queue and start the consumer task. Call once, from main. */
void ndm_dbg_init(void);

/** Producer entry - wait-free. Fills ts_us/seq; drops (dropped++) if full. */
void ndm_dbg_emit(uint8_t msg_type, uint8_t dev_type, uint8_t dev_unit,
                  uint8_t flags, uint32_t payload);

/**
 * The call-site macro: compile-time gated (this whole block) AND runtime gated
 * (g_dbg_active). The real bus loop / device drivers use THIS.
 */
#define NDM_DBG_EMIT(mt, dt, du, fl, pl)                                     \
    do {                                                                    \
        if (g_dbg_active)                                                   \
            ndm_dbg_emit((mt), (dt), (du), (fl), (pl));                     \
    } while (0)

/**
 * `debug` root command: ENTERS debug mode (a console sub-shell, like `dos`)
 * whose commands set/show filters, show the live bus state, and launch a trace
 * dump. Leave the mode with `exit`. The filter/state/dump internals are shared
 * so the future `debugw` dashboard is just another render sink.
 */
void handle_debug(const char *args);

#else  /* !NDM_ENABLE_DEBUG - the whole feature compiles out */

#define NDM_DBG_EMIT(mt, dt, du, fl, pl) ((void)0)

#endif /* NDM_ENABLE_DEBUG */

#ifdef __cplusplus
}
#endif

#endif /* NDM_DBG_H */
