/**************************************************************************
** ND-100 BUS SLAVE - the IOX/IDENT handshake state machine (portable)   **
**                                                                        **
** A dependency-free C port of the device-side ND-100 bus adapter. It is  **
** the C twin of nd-120/Verilog/ND-BUS-DEVICES/BUS-IF/circuit/            **
** ND_BUS_SLAVE.v, which is itself the RTL port of the byte-verified C     **
** reference simDevices/NDBus.cpp (proccess_bif_signal). Keeping this      **
** portable (only <stdint.h>/<stdbool.h>) means the SAME logic runs on the **
** host under test AND on the RP2350 core-1 bus loop - and can be checked  **
** against the exact stimuli of nd_bus_slave_tb.v.                         **
**                                                                        **
** WHAT IT IS: the classifier + responder. Fed the raw ND-bus signal      **
** levels each poll, it decodes the two-phase cycle (address then data),   **
** calls the device layer (claims/read/write/ident), and drives the        **
** response signals. See docs/BUS-PROTOCOL.md (was                       **
** ND-100-BUS-PROTOCOL.md) for the                                       **
** protocol, every claim cited to the RTL/manual.                          **
**                                                                        **
** THREE THINGS THE OLD gpio decode GOT WRONG, FIXED HERE BY CONSTRUCTION: **
**   1. The bus is ACTIVE LOW and inverted: every capture is ~raw, every   **
**      drive is ~value, idle = 0xFFFFFF (NDBus.cpp:59,140,200).           **
**   2. IOX direction is the ADDRESS LSB (0=read, 1=write), NOT /BINPUT    **
**      (NDBus.cpp:78, ND_BUS_SLAVE.v:117). /BINPUT is an OUTPUT we drive.  **
**   3. IDENT level is an ENCODED address decoded by table 004/011/022/043 **
**      -> 10/11/12/13, keyed on OUTIDENT (NDBus.cpp:99-116), NOT & 0x3F.  **
**                                                                        **
** TWO PLACES WHERE THIS DELIBERATELY DIFFERS FROM NDBus.cpp /            **
** ND_BUS_SLAVE.v, to match a real ND-100 backplane (ND's 3207 drawings,  **
** ND-06.016.01 Fig. IV.2.3/IV.2.5):                                      **
**   a. BDAP is never asserted: only a DMA master drives it.              **
**   b. IDENT is answered with the ident code on BD and BDRY, at once.    **
**      No BINPUT, no wait for BINACK - those belong to an IOX read.      **
**   c. An address is ours only if BMEM is high at BAPR (not a memory     **
**      cycle), and the cycle state is IDLE unless a cycle is ours.       **
**                                                                        **
** SIGNAL CONVENTION: every *_n field carries the raw wire LEVEL, active   **
** low - true (1) = released/inactive/high, false (0) = ASSERTED/low. So   **
** "BAPR asserted" is bapr_n == false. This matches the Verilog ports      **
** (BAPR_n == 1'b0 is the active edge) exactly.                            **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef ND_BUS_SLAVE_H
#define ND_BUS_SLAVE_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * The device layer the slave talks to (deviceManager in NDBus.cpp). All four
 * are pure - they must never block. Addresses are LOGICAL (already de-inverted)
 * IOX device-register addresses.
 */
typedef struct nd_bus_slave_dev
{
    /** Does any device own this register address? (checked at BAPR). */
    bool (*claims)(void *ctx, uint32_t address);

    /** IOX read of a claimed register (called at BINACK for a read cycle). */
    uint16_t (*read)(void *ctx, uint32_t address);

    /** IOX write to a claimed register (called at BIOXE for a write cycle).
     *  The ND-100 gets its answer after this returns, and waits 8 us in all: the
     *  device takes the word and leaves long work to its tick() (nd_bus_hal.h,
     *  lock). A later read, IDENT or int_bits must see the write done. */
    void (*write)(void *ctx, uint32_t address, uint16_t data);

    /** IDENT on a binary level (10..13). @return ident code, or 0 = nobody.
     *  The device that answers drops ITS interrupt request on that level as
     *  part of this call (as a real card does when it is identified). Other
     *  devices pending on the same level keep theirs. */
    uint16_t (*ident)(void *ctx, uint16_t level);

    void *ctx;

    /** OPTIONAL (may be NULL): the interrupt levels the devices want asserted
     *  right now, bit N = level N (10..13). The slave itself does not use it.
     *  The real-pins backend asks it right after an IDENT was put to the
     *  devices, to release a BINT line in the same step as the answer when no
     *  device is left pending on that level. Last in the struct so that
     *  existing five-member initialisers leave it NULL. */
    uint16_t (*int_bits)(void *ctx);

    /** OPTIONAL (may be NULL): our own DMA word is done. The PIO backend calls it
     *  from its interrupt, so the next word follows whatever the disc side is
     *  doing (nd_dma_engine_word). */
    void (*dma_word)(void *ctx);

    /** OPTIONAL (may be NULL): BMCL~, everything of ours is off the bus: put the
     *  devices to their power-on state NOW, from the interrupt - the next bus
     *  cycle may come before the bus task runs again. */
    void (*master_clear)(void *ctx);

    /** OPTIONAL (all three or none): our own memory on the ND bus, by 24-bit word
     *  address. read gives the word in bits 0-15 and what goes on BD16-21 (the
     *  error code) above it. Called from the PIO backend's interrupt. */
    bool     (*mem_claims)(void *ctx, uint32_t address);
    uint32_t (*mem_read)(void *ctx, uint32_t address);
    void     (*mem_write)(void *ctx, uint32_t address, uint16_t data);
} nd_bus_slave_dev;

/** Raw bus inputs sampled this step (all active low; see convention above). */
typedef struct nd_bus_slave_in
{
    bool     bapr_n;      /* Bus Address PResent  - falling edge = capture addr */
    bool     bmem_n;      /* Bus MEMory reference - asserted (false) at BAPR =  *
                           * a memory address, never an IOX address for us.    *
                           * MUST be driven: leave it true if there is no BMEM. */
    bool     bioxe_n;     /* Bus I/O eXecute      - opens the IOX data phase    */
    bool     binack_n;    /* Bus INput ACKnowledge- CPU ready for IOX read data */
    bool     outident_n;  /* IDENT poll token     - falling edge = IDENT poll   */
    uint32_t bd_out_n;    /* BD 0-23 as driven BY the CPU (raw, active low)     */
} nd_bus_slave_in;

/** Raw bus outputs we drive (all active low; released BD = 0xFFFFFF). */
typedef struct nd_bus_slave_out
{
    uint32_t bd_in_n;     /* BD 0-23 we drive back TO the CPU (raw, active low) */
    bool     binput_n;    /* IOX read only: "I have data, wait for BINACK".     *
                           * Never asserted in an IDENT cycle.                  */
    bool     bdap_n;      /* data present                                       */
    bool     bdry_n;      /* data ready / accepted (terminates the data phase)  */
} nd_bus_slave_out;

/** Internal transaction phase. IDLE unless an IOX cycle addressed to one of
 *  our devices is in progress: set at BAPR (direction from the address LSB)
 *  only for a claimed, non-memory address; back to IDLE when BIOXE goes high,
 *  when an IDENT search ends (ours: seen by the slave; not ours: reported with
 *  nd_bus_slave_cycle_not_ours), or at the next BAPR that is not for us. The
 *  bus arbiter reads phase != IDLE as "slave cycle in progress". */
typedef enum
{
    ND_BUS_SLAVE_IDLE  = 0,
    ND_BUS_SLAVE_READ  = 1,
    ND_BUS_SLAVE_WRITE = 2
} nd_bus_slave_phase;

typedef struct nd_bus_slave
{
    const nd_bus_slave_dev *dev;

    /* Previous raw levels, for edge detection (prev_*_n in NDBus.cpp). */
    bool prev_bapr_n;
    bool prev_bioxe_n;
    bool prev_binack_n;
    bool prev_outident_n;

    nd_bus_slave_phase phase;
    uint32_t           bus_address;   /* logical (de-inverted) 24-bit address   */
    bool               bus_claimed;   /* does a device own bus_address?         */
    uint16_t           idcode;        /* latched IDENT answer for this poll      */

    /* Held output state (the *_IN drives in NDBus.cpp persist across steps). */
    uint32_t bd_in_n;
    bool     binput_n;
    bool     bdap_n;
    bool     bdry_n;
} nd_bus_slave;

/** One-time init. dev must outlive the slave. */
void nd_bus_slave_init(nd_bus_slave *s, const nd_bus_slave_dev *dev);

/**
 * Advance one bus step: detect edges on the inputs, run the IOX/IDENT
 * handshake, and publish the driven outputs. Call it once per poll of the
 * bus lines (the core-1 loop on hardware, a scripted sequence in tests).
 */
void nd_bus_slave_step(nd_bus_slave *s, const nd_bus_slave_in *in,
                       nd_bus_slave_out *out);

/**
 * The address cycle the slave last saw is NOT an IOX cycle for us after all:
 * back to IDLE. For the layer that sees more of the bus than the slave does.
 *
 * The case it exists for: an IDENT search that is not ours. The IDENT chain
 * gate hides such a search from the slave, so the slave only saw its BAPR. If
 * the level code on BD (004, 011, 022, 043) is also an IOX address one of our
 * devices claims, that BAPR looked like the start of an IOX cycle - and no
 * BIOXE will ever come to end it.
 *
 * Does nothing while BIOXE is asserted: then an IOX data phase is running and
 * the cycle IS an IOX. Call it after nd_bus_slave_step; harmless to repeat.
 */
void nd_bus_slave_cycle_not_ours(nd_bus_slave *s);

#ifdef __cplusplus
}
#endif

#endif /* ND_BUS_SLAVE_H */
