/**************************************************************************
** ND-100 BUS SLAVE - see nd_bus_slave.h.                                 **
**                                                                        **
** A line-for-line port of simDevices/NDBus.cpp proccess_bif_signal()     **
** (the IOX + IDENT path; DMA mastering is a separate module, see          **
** ND_DMA_MASTER.v / a future nd_bus_master.c). Each edge handler cites the **
** NDBus.cpp / ND_BUS_SLAVE.v line it mirrors so the equivalence stays     **
** auditable. Do not "optimise" the edge order - it matches the reference  **
** and the CPU RTL it was gated against.                                   **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include "nd_bus_slave.h"

/* Bus idle / released value: active low, all ones (NDBus.cpp: 0xFFFFFF). */
#define ND_BUS_RELEASED  0xFFFFFFu

void nd_bus_slave_init(nd_bus_slave *s, const nd_bus_slave_dev *dev)
{
    s->dev = dev;

    /* Inactive-high is the released level for every active-low line. */
    s->prev_bapr_n     = true;
    s->prev_bioxe_n    = true;
    s->prev_binack_n   = true;
    s->prev_outident_n = true;

    s->phase       = ND_BUS_SLAVE_IDLE;
    s->bus_address = 0;
    s->bus_claimed = false;
    s->idcode      = 0;

    s->bd_in_n  = ND_BUS_RELEASED;
    s->binput_n = true;
    s->bdap_n   = true;
    s->bdry_n   = true;
}

void nd_bus_slave_step(nd_bus_slave *s, const nd_bus_slave_in *in,
                       nd_bus_slave_out *out)
{
    /* Edge helpers: an active-low line "falls" when it goes high(1)->low(0),
     * i.e. was released (prev == true) and is now asserted (in == false). */
    const bool bapr_fall     = (!in->bapr_n)     &&   s->prev_bapr_n;
    const bool bioxe_fall    = (!in->bioxe_n)    &&   s->prev_bioxe_n;
    const bool bioxe_rise    = ( in->bioxe_n)    && (!s->prev_bioxe_n);
    const bool binack_fall   = (!in->binack_n)   &&   s->prev_binack_n;
    const bool outident_fall = (!in->outident_n) &&   s->prev_outident_n;
    const bool outident_rise = ( in->outident_n) && (!s->prev_outident_n);

    /* --- Address phase: BAPR falling (NDBus.cpp:55-91) -------------------- *
     * Capture the de-inverted 24-bit address, decide direction from bit 0
     * (0 = read, 1 = write), and claim-check BOTH parities because bit 0 is
     * the R/W flag, not part of the register match.
     *
     * A cycle is OURS only if a device claims the address AND it is not a
     * memory cycle. BMEM~ low at BAPR~ means the address is a memory address,
     * from the CPU or from a DMA master (our own included): ND's 3207 blocks
     * its address comparator with BMEM~ for exactly this reason, or a memory
     * address with the same low bits would be taken for an IOX address.
     *
     * `phase` leaves IDLE ONLY for a cycle that is ours. NDBus.cpp set it on
     * every BAPR and cleared it only when BIOXE went high - so after any
     * memory cycle or IDENT (no BIOXE follows) the slave looked busy for good,
     * and the bus arbiter, which reads phase != IDLE as "slave cycle in
     * progress", would never let the DMA master have the bus. */
    if (bapr_fall)
    {
        s->bus_address = (~in->bd_out_n) & 0xFFFFFFu;         /* :59 invert    */
        s->bus_claimed = in->bmem_n &&
                         (s->dev->claims(s->dev->ctx, s->bus_address & ~1u) ||
                          s->dev->claims(s->dev->ctx, s->bus_address |  1u)); /* :75 */
        if (!s->bus_claimed)
            s->phase = ND_BUS_SLAVE_IDLE;                     /* not for us    */
        else
            s->phase = (s->bus_address & 1u) ? ND_BUS_SLAVE_WRITE
                                             : ND_BUS_SLAVE_READ;  /* :78-87  */
        s->binput_n = true;                                   /* :90 clear     */
    }

    /* --- IDENT poll: OUTIDENT falling (NDBus.cpp:94-157) ------------------ *
     * The POLL CODE lives in the address captured at BAPR, ENCODED as one of
     * 004/011/022/043 (levels 10/11/12/13) - decode via table, never a mask,
     * and NOT the level integer (only 011 resembles its level). What the device
     * drives back (s->idcode below) is a SEPARATE IDENTITY CODE naming the
     * device (e.g. floppy DMA 021), not the level. Two distinct octal codes.
     * The poll code sits in the low bits: we decode s->bus_address & 0xFFFF to
     * match ND_BUS_SLAVE.v:82-85 ([15:0]) - the level is in address bits 0-5 and
     * bits 16-23 carry no meaning in an IDENT poll. (NDBus.cpp:99 switched on the
     * full 24-bit value; identical for every real poll code, which is zero in the
     * high byte - see BUS-SCENARIOS.md sec 5.)
     *
     * THE ANSWER IS BD + BDRY, NOTHING ELSE. An IDENT cycle has no BINPUT~ and
     * no BINACK~: neither is in ND's IDENT figures (ND-06.016.01 Fig. IV.2.3,
     * IV.2.5) and ND's own 3207 controller uses neither - it puts the ident
     * code on BD and pulls BDRY~ when BINIDENT~ reaches it, and lets BDRY~ go
     * when BINIDENT~ goes high. (NDBus.cpp and ND_BUS_SLAVE.v assert BINPUT and
     * wait for BINACK here, as for an IOX read. That only works against a CPU
     * model that answers BINACK in an IDENT cycle; a card that waits for it on
     * a CPU that does not never answers, and the CPU runs into its timeout.)
     * The backend puts BD on the bus before the control lines in the same
     * step (nd_bus_gpio.c), so the code is there before BDRY~. */
    if (outident_fall)
    {
        uint16_t level = 0;
        switch (s->bus_address & 0xFFFFu)                     /* :99-116, [15:0] */
        {
        case 0004u: level = 10; break;
        case 0011u: level = 11; break;
        case 0022u: level = 12; break;
        case 0043u: level = 13; break;
        default:    level = 0;  break;   /* unknown code -> no valid level     */
        }

        s->idcode = s->dev->ident(s->dev->ctx, level);        /* :122          */
        if (s->idcode > 0)
        {
            /* We own this interrupt: drive the code (inverted) and say it is
             * valid with BDRY. */
            s->bd_in_n = (~(uint32_t)s->idcode) & 0xFFFFFFu;
            s->bdry_n  = false;
        }
        else
        {
            /* Nobody on this level: stay off the bus (NDBus.cpp:143-156). */
            s->bd_in_n = ND_BUS_RELEASED;
        }
    }

    /* --- IDENT release: OUTIDENT rising (NDBus.cpp:159-173) --------------- *
     * The CPU has taken the code at BDRY and ends the search: let BDRY go. */
    if (outident_rise)
    {
        if (s->idcode > 0)
        {
            s->idcode = 0;
            s->bdry_n = true;
        }
        /* Always release the ident data lines so no stale code lingers. */
        s->bd_in_n = ND_BUS_RELEASED;

        /* That address cycle was an IDENT. If its level code also happened to
         * be a claimed IOX address, the IOX state it left behind ends here:
         * no BIOXE will come to clear it. */
        s->phase       = ND_BUS_SLAVE_IDLE;
        s->bus_claimed = false;
    }

    /* --- IOX data phase: BIOXE falling (NDBus.cpp:194-217) ---------------- *
     * The (write) data is on BD now. WRITE claimed -> hand it to the device
     * and assert BDRY (accepted). READ claimed -> assert BINPUT and wait for
     * BINACK (we must ask permission before driving the bus). */
    if (bioxe_fall)
    {
        const uint16_t data = (uint16_t)((~in->bd_out_n) & 0xFFFFu);  /* :200 */

        if (s->phase == ND_BUS_SLAVE_WRITE && s->bus_claimed)
        {
            s->dev->write(s->dev->ctx, s->bus_address, data);  /* :207         */
            s->bdry_n = false;                                 /* :208 accepted */
        }
        if (s->phase == ND_BUS_SLAVE_READ && s->bus_claimed)
        {
            s->binput_n = false;                               /* :215          */
        }
    }

    /* --- Read answer: BINACK falling (NDBus.cpp:220-236) ------------------ *
     * CPU is ready to receive: a claimed IOX READ drives the read data and
     * asserts BDRY. This is the IOX read path ONLY. BINACK means nothing in an
     * IDENT cycle (the answer went out when BINIDENT fell, above), and while an
     * IDENT answer is on the bus it must not start a device read: the level
     * code left in bus_address by the IDENT's BAPR may happen to be a claimed
     * IOX address.
     * BDAP is NOT asserted here: on the ND-100 bus only a DMA master drives
     * BDAP~ (ND 3207 drawings: BDAP~ comes from the DMA logic alone), so an
     * IOX/IDENT slave must leave it released. (NDBus.cpp asserted it; that was
     * the emulator's shortcut, wrong on a real backplane.) */
    if (binack_fall && s->idcode == 0)
    {
        if (s->phase == ND_BUS_SLAVE_READ && s->bus_claimed)
        {
            uint16_t rd = s->dev->read(s->dev->ctx, s->bus_address);
            s->bd_in_n = (~(uint32_t)rd) & 0xFFFFFFu;          /* :225 invert   */
            s->bdry_n  = false;
        }
    }

    /* --- IOX release: BIOXE rising (NDBus.cpp:239-248) -------------------- */
    if (bioxe_rise)
    {
        s->bdry_n   = true;
        s->bdap_n   = true;
        s->binput_n = true;
        s->bd_in_n  = ND_BUS_RELEASED;
        s->phase    = ND_BUS_SLAVE_IDLE;
        s->bus_claimed = false;
    }

    /* Latch previous levels for next step's edge detection (NDBus.cpp:312+). */
    s->prev_bapr_n     = in->bapr_n;
    s->prev_bioxe_n    = in->bioxe_n;
    s->prev_binack_n   = in->binack_n;
    s->prev_outident_n = in->outident_n;

    /* Publish the held outputs. */
    out->bd_in_n  = s->bd_in_n;
    out->binput_n = s->binput_n;
    out->bdap_n   = s->bdap_n;
    out->bdry_n   = s->bdry_n;
}

void nd_bus_slave_cycle_not_ours(nd_bus_slave *s)
{
    /* BIOXE low (as of the last step): an IOX data phase is running, so the
     * cycle is an IOX and whoever called is wrong about it. Leave it alone -
     * BIOXE going high ends it. */
    if (!s->prev_bioxe_n)
        return;

    s->phase       = ND_BUS_SLAVE_IDLE;
    s->bus_claimed = false;
}
