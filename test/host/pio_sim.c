/**************************************************************************
** PIO SIMULATOR - see pio_sim.h.                                        **
***************************************************************************/
#include <stdio.h>
#include <string.h>

#include "pio_sim.h"

static void sim_fail(pio_sim *sim, const pio_sim_sm *sm, const char *what, unsigned instr)
{
    if (sim->error != NULL)
        return;
    snprintf(sim->error_text, sizeof sim->error_text, "%s: %s (instruction 0x%04x at %u)",
             sm->name ? sm->name : "?", what, instr, sm->pc);
    sim->error = sim->error_text;
}

void pio_sim_init(pio_sim *sim)
{
    unsigned i;

    memset(sim, 0, sizeof *sim);
    sim->sync_stages = 2u;
    sim->irq_latency = 1u;
    for (i = 0u; i < PIO_SIM_NGPIO; i++)
        sim->gpio_owner[i] = -1;
}

pio_sim_sm *pio_sim_get_sm(pio_sim *sim, unsigned block, unsigned sm)
{
    return &sim->blk[block].sm[sm];
}

void pio_sim_sm_start(pio_sim *sim, unsigned block, unsigned sm)
{
    pio_sim_sm *m = &sim->blk[block].sm[sm];

    m->pc = m->wrap_target;
    m->x = m->y = m->isr = m->osr = 0u;
    m->delay_left = 0u;
    m->stalled = false;
    m->irq_wait_pending = false;
    m->osr_count = 32u;
    m->isr_count = 0u;
    m->push_pending = false;
    m->exec_pending = false;
    m->tx_n = m->rx_n = 0u;
    m->executed = 0u;
    m->enabled = true;
}

void pio_sim_claim_gpio(pio_sim *sim, unsigned gpio, unsigned block)
{
    sim->gpio_owner[gpio] = (int)block;
}

void pio_sim_preset_pin(pio_sim *sim, unsigned block, unsigned gpio, bool level, bool is_output)
{
    pio_sim_block *b = &sim->blk[block];
    const uint32_t bit = 1u << ((gpio - b->gpio_base) & 31u);

    b->pin_level = level     ? (b->pin_level | bit) : (b->pin_level & ~bit);
    b->pin_dir   = is_output ? (b->pin_dir   | bit) : (b->pin_dir   & ~bit);
}

void pio_sim_sm_set_x(pio_sim *sim, unsigned block, unsigned sm, uint32_t value)
{
    sim->blk[block].sm[sm].x = value;
}

bool pio_sim_tx_put(pio_sim *sim, unsigned block, unsigned sm, uint32_t word)
{
    pio_sim_sm *m = &sim->blk[block].sm[sm];

    if (m->tx_n >= (m->fjoin_tx ? PIO_SIM_FIFO_MAX : PIO_SIM_FIFO))
        return false;
    m->tx[m->tx_n++] = word;
    return true;
}

bool pio_sim_rx_get(pio_sim *sim, unsigned block, unsigned sm, uint32_t *word)
{
    pio_sim_sm *m = &sim->blk[block].sm[sm];
    unsigned i;

    if (m->rx_n == 0u)
        return false;
    if (word != NULL)
        *word = m->rx[0];
    for (i = 1u; i < m->rx_n; i++)
        m->rx[i - 1u] = m->rx[i];
    m->rx_n--;
    return true;
}

bool pio_sim_gpio_is_output(const pio_sim *sim, unsigned gpio)
{
    const int owner = sim->gpio_owner[gpio];
    const pio_sim_block *b;

    if (owner < 0)
        return false;
    b = &sim->blk[owner];
    return ((b->pin_dir >> ((gpio - b->gpio_base) & 31u)) & 1u) != 0u;
}

bool pio_sim_gpio_level(const pio_sim *sim, unsigned gpio)
{
    const int owner = sim->gpio_owner[gpio];
    const pio_sim_block *b;

    if (owner < 0)
        return false;
    b = &sim->blk[owner];
    return ((b->pin_level >> ((gpio - b->gpio_base) & 31u)) & 1u) != 0u;
}

unsigned pio_sim_block_instructions(const pio_sim *sim, unsigned block)
{
    unsigned total = 0u, s;

    for (s = 0u; s < PIO_SIM_SMS; s++)
        if (sim->blk[block].sm[s].enabled)
            total += sim->blk[block].sm[s].len;
    return total;
}

/* ---- helpers ------------------------------------------------------------- */

static uint32_t ror32(uint32_t v, unsigned n)
{
    n &= 31u;
    return n ? ((v >> n) | (v << (32u - n))) : v;
}

static uint32_t bitrev32(uint32_t v)
{
    uint32_t r = 0u;
    unsigned i;

    for (i = 0u; i < 32u; i++)
        if (v & (1u << i))
            r |= 1u << (31u - i);
    return r;
}

/* Write `count` pins starting at GPIO `base` from the low bits of `value`. */
static void write_group(pio_sim_block *b, uint32_t *reg, unsigned base, unsigned count, uint32_t value)
{
    unsigned i;

    for (i = 0u; i < count; i++)
    {
        const uint32_t bit = 1u << ((base - b->gpio_base + i) & 31u);

        if ((value >> i) & 1u) *reg |= bit;
        else                   *reg &= ~bit;
    }
}

/* The block's 32 input pins as the synchroniser shows them. */
static uint32_t window_in(const pio_sim *sim, const pio_sim_block *b)
{
    const uint64_t synced = sim->pad_hist[sim->sync_stages - 1u];

    return (uint32_t)(synced >> b->gpio_base);
}

/* The IN pin group: rotated to in_base, masked by IN_COUNT. */
static uint32_t in_pins(const pio_sim *sim, const pio_sim_block *b, const pio_sim_sm *m)
{
    uint32_t v = ror32(window_in(sim, b), m->in_base - b->gpio_base);

    if (m->in_count != 0u && m->in_count < 32u)
        v &= (1u << m->in_count) - 1u;
    return v;
}

static pio_sim_block *irq_target(pio_sim *sim, unsigned block, unsigned mode, bool *ok)
{
    *ok = true;
    switch (mode)
    {
    case 0u: return &sim->blk[block];
    case 1u: return &sim->blk[(block + PIO_SIM_BLOCKS - 1u) % PIO_SIM_BLOCKS];   /* prev */
    case 3u: return &sim->blk[(block + 1u) % PIO_SIM_BLOCKS];                    /* next */
    default: *ok = false; return &sim->blk[block];                               /* rel  */
    }
}

/* Autopull: the next word from the TX FIFO into the OSR, if there is one. */
static void autopull_refill(pio_sim_sm *m)
{
    unsigned i;

    if (m->tx_n == 0u)
        return;
    m->osr = m->tx[0];
    for (i = 1u; i < m->tx_n; i++)
        m->tx[i - 1u] = m->tx[i];
    m->tx_n--;
    m->osr_count = 0u;
}

/* ---- one instruction ------------------------------------------------------ */

static void step_sm(pio_sim *sim, unsigned block, unsigned index)
{
    pio_sim_block *b = &sim->blk[block];
    pio_sim_sm    *m = &b->sm[index];
    unsigned instr, opcode, field, delay_bits, delay, arg;
    bool     advance = true, jumped = false;
    const bool from_exec = m->exec_pending;
    bool     new_exec = false;
    unsigned target = 0u;

    if (!m->enabled || sim->error != NULL)
        return;
    if (m->delay_left != 0u)
    {
        m->delay_left--;
        return;
    }

    instr  = from_exec ? m->exec_instr : m->prog[m->pc];
    opcode = instr >> 13;
    field  = (instr >> 8) & 0x1Fu;
    arg    = instr & 0xFFu;

    delay_bits = 5u - m->sideset_bits;
    delay      = field & ((1u << delay_bits) - 1u);

    switch (opcode)
    {
    case 0u:    /* JMP */
    {
        const unsigned cond = (arg >> 5) & 7u;
        bool take = false;

        switch (cond)
        {
        case 0u: take = true; break;
        case 1u: take = (m->x == 0u); break;
        case 2u: take = (m->x != 0u); m->x--; break;
        case 3u: take = (m->y == 0u); break;
        case 4u: take = (m->y != 0u); m->y--; break;
        case 5u: take = (m->x != m->y); break;
        case 6u: take = ((window_in(sim, b) >> ((m->jmp_pin - b->gpio_base) & 31u)) & 1u) != 0u; break;
        default: take = m->osr_count < (m->pull_thresh != 0u ? m->pull_thresh : 32u); break;    /* !OSRE */
        }
        if (take)
        {
            jumped = true;
            target = arg & 0x1Fu;
        }
        break;
    }

    case 1u:    /* WAIT */
    {
        const bool     polarity = (arg & 0x80u) != 0u;
        const unsigned source   = (arg >> 5) & 3u;
        const unsigned idx      = arg & 0x1Fu;
        bool level;

        if (source == 1u)                          /* PIN: relative to in_base */
        {
            level = ((in_pins(sim, b, m) >> idx) & 1u) != 0u;
            advance = (level == polarity);
        }
        else if (source == 2u)                     /* IRQ */
        {
            bool ok;
            pio_sim_block *t = irq_target(sim, block, (idx >> 3) & 3u, &ok);
            const uint8_t bit = (uint8_t)(1u << (idx & 7u));

            if (!ok) { sim_fail(sim, m, "relative IRQ index is not modelled", instr); return; }
            level = (t->irq & bit) != 0u;
            advance = (level == polarity);
            if (advance && polarity)
                t->irq &= (uint8_t)~bit;           /* wait 1 irq clears the flag */
        }
        else
        {
            sim_fail(sim, m, "WAIT GPIO / JMPPIN is not modelled", instr);
            return;
        }
        break;
    }

    case 2u:    /* IN */
    {
        const unsigned source = (arg >> 5) & 7u;
        unsigned n = arg & 0x1Fu;
        uint32_t data;

        if (n == 0u) n = 32u;
        if (m->push_pending)                        /* shifted already: only the push is left */
        {
            if (m->rx_n >= PIO_SIM_FIFO) { advance = false; break; }
            m->rx[m->rx_n++] = m->isr;
            m->isr = 0u;
            m->isr_count = 0u;
            m->push_pending = false;
            break;
        }
        switch (source)
        {
        case 0u: data = in_pins(sim, b, m); break;
        case 1u: data = m->x; break;
        case 2u: data = m->y; break;
        case 3u: data = 0u; break;
        case 6u: data = m->isr; break;
        case 7u: data = m->osr; break;
        default: sim_fail(sim, m, "IN source is not modelled", instr); return;
        }
        if (n < 32u)
            data &= (1u << n) - 1u;
        if (m->in_shift_right)
            m->isr = (n == 32u) ? data : ((m->isr >> n) | (data << (32u - n)));
        else
            m->isr = (n == 32u) ? data : ((m->isr << n) | data);
        m->isr_count = (m->isr_count + n > 32u) ? 32u : (m->isr_count + n);
        if (m->autopush && m->isr_count >= 32u)
        {
            if (m->rx_n < PIO_SIM_FIFO)
            {
                m->rx[m->rx_n++] = m->isr;
                m->isr = 0u;
                m->isr_count = 0u;
            }
            else
            {
                m->push_pending = true;
                advance = false;
            }
        }
        break;
    }

    case 3u:    /* OUT (shift right) */
    {
        const unsigned dest = (arg >> 5) & 7u;
        unsigned n = arg & 0x1Fu;
        uint32_t data;

        if (n == 0u) n = 32u;
        if (m->autopull && m->osr_count >= 32u)
        {
            /* An OUT on an empty OSR: refill if the FIFO has a word, and
             * stall this cycle either way (RP2350 datasheet, "Autopull"). */
            autopull_refill(m);
            advance = false;
            break;
        }
        data = (n == 32u) ? m->osr : (m->osr & ((1u << n) - 1u));
        m->osr = (n == 32u) ? 0u : (m->osr >> n);
        m->osr_count = (m->osr_count + n > 32u) ? 32u : (m->osr_count + n);
        if (m->autopull && m->osr_count >= 32u)
            autopull_refill(m);                 /* the OUT that empties it refills at once */
        switch (dest)
        {
        case 0u: write_group(b, &b->next_level, m->out_base, m->out_count, data); break;
        case 1u: m->x = data; break;
        case 2u: m->y = data; break;
        case 3u: break;
        case 4u: write_group(b, &b->next_dir, m->out_base, m->out_count, data); break;
        case 6u: m->isr = data; m->isr_count = n; break;
        case 7u: m->exec_instr = data & 0xFFFFu; new_exec = true; break;   /* runs next cycle */
        default: sim_fail(sim, m, "OUT destination is not modelled", instr); return;
        }
        break;
    }

    case 4u:    /* PUSH / PULL */
    {
        const bool is_pull = (arg & 0x80u) != 0u;
        const bool block_f = (arg & 0x20u) != 0u;

        if ((arg & 0xF0u) == 0x10u && m->rx_put)        /* MOV RXFIFO[n], ISR */
        {
            m->putget[(arg & 8u) ? (arg & 3u) : (m->y & 3u)] = m->isr;
            break;
        }
        if ((arg & 0x5Fu) != 0u)
        {
            sim_fail(sim, m, "conditional PUSH/PULL or FIFO MOV is not modelled", instr);
            return;
        }
        if (is_pull)
        {
            if (m->tx_n == 0u)
            {
                if (block_f) advance = false;
                else         m->osr = m->x;
            }
            else
            {
                unsigned i;

                m->osr = m->tx[0];
                for (i = 1u; i < m->tx_n; i++)
                    m->tx[i - 1u] = m->tx[i];
                m->tx_n--;
            }
            if (advance)
                m->osr_count = 0u;
        }
        else
        {
            if (m->rx_n >= (m->fjoin_tx ? 0u : PIO_SIM_FIFO))
            {
                if (block_f) advance = false;
                else         { m->isr = 0u; m->isr_count = 0u; }    /* dropped */
            }
            else
            {
                m->rx[m->rx_n++] = m->isr;
                m->isr = 0u;
                m->isr_count = 0u;
            }
        }
        break;
    }

    case 5u:    /* MOV */
    {
        const unsigned dest = (arg >> 5) & 7u;
        const unsigned op   = (arg >> 3) & 3u;
        const unsigned src  = arg & 7u;
        uint32_t v;

        switch (src)
        {
        case 0u: v = in_pins(sim, b, m); break;
        case 1u: v = m->x; break;
        case 2u: v = m->y; break;
        case 3u: v = 0u; break;
        case 5u:
        {
            bool ok;
            const pio_sim_block *t = irq_target(sim, block,
                                               (m->status_n >> 3) == 1u ? 1u : (m->status_n >> 3) == 2u ? 3u : 0u, &ok);

            if (!m->status_irq) { sim_fail(sim, m, "STATUS from a FIFO level is not modelled", instr); return; }
            v = ((t->irq >> (m->status_n & 7u)) & 1u) ? 0xFFFFFFFFu : 0u;
            break;
        }
        case 6u: v = m->isr; break;
        case 7u: v = m->osr; break;
        default: sim_fail(sim, m, "MOV source is not modelled", instr); return;
        }
        if (op == 1u)      v = ~v;
        else if (op == 2u) v = bitrev32(v);
        else if (op == 3u) { sim_fail(sim, m, "MOV operation is reserved", instr); return; }

        switch (dest)
        {
        case 0u: write_group(b, &b->next_level, m->out_base, m->out_count, v); break;
        case 1u: m->x = v; break;
        case 2u: m->y = v; break;
        case 3u: write_group(b, &b->next_dir, m->out_base, m->out_count, v); break;
        case 6u: m->isr = v; m->isr_count = 0u; break;
        case 7u: m->osr = v; m->osr_count = 0u; break;
        default: sim_fail(sim, m, "MOV destination is not modelled", instr); return;
        }
        break;
    }

    case 6u:    /* IRQ */
    {
        const bool clr  = (arg & 0x40u) != 0u;
        const bool wait = (arg & 0x20u) != 0u;
        bool ok;
        pio_sim_block *t = irq_target(sim, block, (arg >> 3) & 3u, &ok);
        const uint8_t bit = (uint8_t)(1u << (arg & 7u));

        if (!ok || (arg & 0x80u)) { sim_fail(sim, m, "IRQ form is not modelled", instr); return; }
        if (clr)
        {
            t->irq &= (uint8_t)~bit;
        }
        else if (!m->irq_wait_pending)
        {
            t->irq_set_pipe[sim->irq_latency - 1u] |= bit;
            if (wait)
            {
                m->irq_wait_pending = true;
                advance = false;
            }
        }
        else
        {
            unsigned i;
            bool still = (t->irq & bit) != 0u;

            for (i = 0u; i < 4u; i++)
                if (t->irq_set_pipe[i] & bit)
                    still = true;
            if (still) advance = false;
            else       m->irq_wait_pending = false;
        }
        break;
    }

    default:    /* SET */
    {
        const unsigned dest = (arg >> 5) & 7u;
        const uint32_t data = arg & 0x1Fu;

        switch (dest)
        {
        case 0u: write_group(b, &b->next_level, m->set_base, m->set_count, data); break;
        case 1u: m->x = data; break;
        case 2u: m->y = data; break;
        case 4u: write_group(b, &b->next_dir, m->set_base, m->set_count, data); break;
        default: sim_fail(sim, m, "SET destination is not modelled", instr); return;
        }
        break;
    }
    }

    /* Side-set: taken even when the instruction stalls, and it wins over an
     * OUT/SET/MOV to the same pin in the same cycle. */
    if (m->sideset_bits != 0u)
    {
        const unsigned pins   = m->sideset_bits - (m->sideset_opt ? 1u : 0u);
        const uint32_t value  = (field >> delay_bits) & ((1u << pins) - 1u);
        const bool     enable = m->sideset_opt ? (((field >> 4) & 1u) != 0u) : true;

        if (enable)
            write_group(b, &b->next_level, m->sideset_base, pins, value);
    }

    m->stalled = !advance;
    if (!advance)
        return;

    m->executed++;
    if (from_exec)
    {
        /* an instruction from the data stream: the program counter already
         * points past the OUT EXEC that fetched it */
        if (jumped)
            m->pc = target;
    }
    else if (jumped)             m->pc = target;
    else if (m->pc == m->wrap)   m->pc = m->wrap_target;
    else                         m->pc++;
    m->exec_pending = new_exec;
    if (m->pc >= m->len)
        sim_fail(sim, m, "ran off the end of the program", instr);
    m->delay_left = delay;
}

void pio_sim_clock(pio_sim *sim, uint64_t pads)
{
    unsigned block, s, i;

    for (i = 3u; i > 0u; i--)
        sim->pad_hist[i] = sim->pad_hist[i - 1u];
    sim->pad_hist[0] = pads;

    for (block = 0u; block < PIO_SIM_BLOCKS; block++)
    {
        sim->blk[block].next_level = sim->blk[block].pin_level;
        sim->blk[block].next_dir   = sim->blk[block].pin_dir;
    }

    for (block = 0u; block < PIO_SIM_BLOCKS; block++)
        for (s = 0u; s < PIO_SIM_SMS; s++)
            step_sm(sim, block, s);

    for (block = 0u; block < PIO_SIM_BLOCKS; block++)
    {
        pio_sim_block *b = &sim->blk[block];

        b->pin_level = b->next_level;
        b->pin_dir   = b->next_dir;
        b->irq |= b->irq_set_pipe[0];
        for (i = 0u; i < 3u; i++)
            b->irq_set_pipe[i] = b->irq_set_pipe[i + 1u];
        b->irq_set_pipe[3] = 0u;
    }
    sim->cycle++;
}
