/**************************************************************************
** ND BUS PIO BACKEND - the real pins through the PIO bus engine          **
**                                                                        **
** The same job as nd_bus_gpio (answer IOX and IDENT, raise interrupts,   **
** move DMA words), but everything on the bus that has to be on time is    **
** done by the PIO programs in nd_bus_engine.pio. This file is the part    **
** that decides: it watches the bus, asks the devices, and queues words    **
** and scripts for the PIO. It contains no pico-sdk call: it reaches the   **
** PIO through the small interface below, so the SAME code runs on the     **
** RP2350 (src/hal/rp2350-card/nd_bus_pio_hw.c) and on the host against    **
** the PIO simulator (test/host/test_pio_bus.c).                           **
**                                                                        **
** STATUS: simulated only. NOT run on hardware.                            **
** Design and numbers: docs/PIO-BUS-ENGINE.md.                           **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef ND_BUS_PIO_H
#define ND_BUS_PIO_H

#include <stdint.h>
#include <stdbool.h>

#include "nd_bus_slave.h"
#include "nd_bus_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

/* The eight state machines of nd_bus_engine.pio. */
typedef enum
{
    NDB_SM_LOAD = 0,    /* PIO0  24 bits into the output latches U7-U9          */
    NDB_SM_DBUS,        /* PIO0  U16 writes, reading U1/U2                      */
    NDB_SM_CGATE,       /* PIO1  lets C's ndb_dbus commands through             */
    NDB_SM_GRANT,       /* PIO1  BREQ~ and the grant chain                      */
    NDB_SM_CYCLE,       /* PIO2  the DMA cycle                                  */
    NDB_SM_BERR,        /* PIO2  BERROR~ latch                                  */
    NDB_SM_EXEC,        /* PIO2  IOX / IDENT answer scripts                     */
    NDB_SM_ICHAIN,      /* PIO1  the IDENT chain enable                         */
    NDB_SM_COUNT
} ndb_sm;

/* IRQ flags of the engine that C looks at (all in PIO2). */
typedef enum
{
    NDB_FLAG_BERR_ARM  = 1,     /* ndb_berr armed (C only clears it)            */
    NDB_FLAG_BERR      = 2,     /* BERROR~ seen during our DMA cycle             */
    NDB_FLAG_SCRIPT_DONE = 3,   /* an answer script ran to its end               */
    NDB_FLAG_DMA_CYCLE = 5      /* our DMA cycle is running (flag D)             */
} ndb_flag;

/* What this file needs from whatever holds the PIO: the RP2350, or the
 * simulator. None of these may block. */
typedef struct nd_bus_pio_ll
{
    void *ctx;

    /* FIFOs. tx_put returns false if the FIFO is full; rx_get false if empty. */
    bool (*tx_put)(void *ctx, ndb_sm sm, uint32_t word);
    bool (*rx_get)(void *ctx, ndb_sm sm, uint32_t *word);

    /* Back to the first instruction, FIFOs and shift registers empty. */
    void (*restart)(void *ctx, ndb_sm sm);

    /* The whole engine back to its idle state: every state machine stopped
     * FIRST, then every IRQ flag of the three blocks cleared, then each one
     * back to its first instruction with empty FIFOs, then all started again.
     * Restarting one by one is not enough after an abort in the middle of a
     * DMA cycle: a "go" flag set for the next block (PIO0 flag 0, ndb_load)
     * and not yet taken would be taken by the restarted program at once,
     * and the next DMA word would put its DATA on the bus as the address. */
    void (*reset_all)(void *ctx);

    /* Load a waiting state machine's X register (only used for ndb_dbus). */
    void (*set_x)(void *ctx, ndb_sm sm, uint32_t value);

    bool (*flag)(void *ctx, ndb_flag flag);
    void (*flag_clear)(void *ctx, ndb_flag flag);

    /* Level at a pin, whoever drives it (gpio_get). */
    bool (*pin)(void *ctx, unsigned gpio);

    /* Tell ndb_ichain what the IDENT chain should be: blocked (true) or open
     * (false). It is applied at the next BAPR~ falling edge and held until
     * the one after (ND-06.016.01 p IV-2-9/IV-2-10; the 3207's 74LS273
     * clocked on BAPR~) - never in between, so never while a search passes.
     * False if the wish could not be queued: say it again. */
    bool (*chain_request)(void *ctx, bool block);

    /* Open the IDENT chain NOW, not at the next edge, and forget any wish
     * that is waiting: ndb_ichain stopped, FIFO emptied, X = 0, the pin set
     * open, restarted. Only for the late re-open of a search that stopped at
     * our blocked slot and is not ours (opening late is safe), and for an
     * engine reset. */
    void (*chain_open_now)(void *ctx);

    /* Every bus pin the PIO drives back to its idle level (after an abort,
     * with the state machines that drive them restarted). */
    void (*release_bus)(void *ctx);

    /* BMCL~ (master clear) asserted since the last call: the pad's rising-
     * edge latch on NDB_PIN_BMCL_IN (behind the 74LVC14, so BMCL~ falling
     * on the bus is a rising edge at the pin), read AND cleared. A pulse
     * shorter than a pass is not lost. NULL: only the level is looked at. */
    bool (*mcl_latched)(void *ctx);

    /* The bus lines at the last BAPR~ falling edge, NDB_LINE_* bits, 1 =
     * asserted (ndb_ichain's note). */
    uint32_t (*bapr_lines)(void *ctx);

    /* NDB_EDGE_* bits: the CPU's strobes that fell since the last call, from
     * the pads' edge latches, read AND cleared. */
    unsigned (*strobe_edges)(void *ctx);

    /* Keep nd_bus_pio_event() out, and let it in again. NULL: not needed. */
    uint32_t (*lock)(void *ctx);
    void (*unlock)(void *ctx, uint32_t was);
} nd_bus_pio_ll;

#define NDB_EDGE_BIOXE    1u
#define NDB_EDGE_INIDENT  2u
#define NDB_EDGE_BDAP     4u

/* nd_bus_pio_ll.bapr_lines: distances from BAPR_IN (GPIO20) */
#define NDB_LINE_BMEM     (1u << 13)
#define NDB_LINE_BINPUT   (1u << 16)

/** THE INTERRUPT. One step of the state machine; the PIO and the pads call for
 *  it: BIOXE~, BINIDENT~ or BMCL~ fell (BDAP~ too if the devices have
 *  memory, nd_bus_slave_dev.mem_claims), ndb_dbus delivered (address, data,
 *  mask written), a script ended, our DMA cycle ended. Core 1 only. */
void nd_bus_pio_event(void);

/** Answer nothing any more (the corruption guard has tripped). */
void nd_bus_pio_stop(void);

/** Bind to a PIO and put everything into its idle state. The state machines
 *  must already be loaded, configured and running (the ll owner does that). */
void nd_bus_pio_init(const nd_bus_pio_ll *ll);

/** One pass: look at the bus, take what the PIO has delivered, act. Call it
 *  from the bus loop as often as possible - how often decides how fast an IOX
 *  or IDENT is answered (two to three passes plus about 0.5 us). `dev` must
 *  be stable. */
void nd_bus_pio_poll(const nd_bus_slave_dev *dev);

/** Interrupt lines, as nd_bus_gpio_set_int(): only records the wish. */
void nd_bus_pio_set_int(uint16_t level, bool assert);

/** DMA: the nd_bus_hal for a device's DMA engine. One word per dma_start. */
const nd_bus_hal *nd_bus_pio_dma_hal(void);

/** Master clear (BMCL~, nd_master_clear.h). The poll looks at BMCL~ first
 *  of all, and on a new one: every state machine restarted, everything of
 *  ours off the bus, interrupt mask 0, both chains open, the DMA word in
 *  flight DROPPED (not re-queued, not completed), and the devices put to
 *  their power-on state (nd_bus_slave_dev.master_clear), all in the
 *  interrupt. While BMCL~ stays asserted nothing is driven or started.
 *  take: true once per master clear (then the caller runs
 *  nd_devices_after_clear()).
 *  held: BMCL~ is still asserted - do not tick the devices. */
bool nd_bus_pio_take_master_clear(void);
bool nd_bus_pio_master_clear_held(void);

typedef struct nd_bus_pio_stats
{
    uint32_t iox_answered;      /* IOX cycles to us, answered                      */
    uint32_t ident_answered;    /* IDENT searches answered with an ident code      */
    uint32_t mem_reads;         /* memory reads answered from our own RAM          */
    uint32_t mem_writes;        /* memory writes taken into our own RAM            */
    uint32_t dma_words;         /* DMA words completed without error               */
    uint32_t dma_berror;        /* DMA words ended by BERROR~                      */
    uint32_t dma_stuck;         /* DMA words given up: granted, never ended        */
    uint32_t stale_cycles;      /* a cycle was over before we had its address      */
    uint32_t cmd_timeouts;      /* a DBUS command never came back: engine restarted */
    uint32_t script_aborts;     /* an answer began after its cycle was over (the    *
                                 * CPU had given up): engine restarted              */
    uint32_t master_clears;     /* BMCL~ seen: engine and devices reset             */
    uint32_t mcl_dma_dropped;   /* DMA words dropped by a master clear              */
} nd_bus_pio_stats;

void nd_bus_pio_get_stats(nd_bus_pio_stats *out);

#ifdef __cplusplus
}
#endif

#endif /* ND_BUS_PIO_H */
