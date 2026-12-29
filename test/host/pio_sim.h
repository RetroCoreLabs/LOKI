/**************************************************************************
** PIO SIMULATOR - a cycle-accurate model of the RP2350 PIO, for the host **
**                                                                       **
** Runs PIO programs exactly as pioasm assembled them (the 16-bit         **
** instruction words), one system-clock cycle per call, so that a bus     **
** program's TIMING can be tested on a laptop: which cycle a pin changes  **
** in, how long a state machine waits, what two blocks do to each other.  **
** It is the PIO side only; the test supplies the board and the bus.      **
**                                                                       **
** What is modelled (RP2350 datasheet, chapter "PIO"):                    **
**  - three blocks of four state machines; per block a GPIOBASE (0 or 16), **
**    8 IRQ flags, and ONE shared register each for pin levels and pin     **
**    directions that all its state machines write into;                   **
**  - every instruction: JMP WAIT IN OUT PUSH PULL MOV IRQ SET, with       **
**    delay and side-set (side-set also on a stalled instruction);         **
**  - version 1 additions used here: IRQ flags of the previous / next      **
**    block in the ring, MOV PINDIRS, IN_COUNT masking;                    **
**  - 4-word TX and RX FIFOs, wrap, the input synchroniser.                **
**  - OUT EXEC (an instruction taken from the data stream runs in the next **
**    cycle), autopull (an OUT on an empty shift register refills it and   **
**    waits one cycle), the TX FIFO joined to 8 words, MOV from STATUS     **
**    with an IRQ flag as its source.                                      **
**  - autopush at 32 bits (an IN that fills the shift register waits while **
**    the RX FIFO is full), MOV RXFIFO[n] from the ISR, JMP !OSRE with its threshold.                  **
** NOT modelled: clock dividers (everything runs at the system clock),     **
** OUT/MOV to PC, MOV EXEC, STATUS from a FIFO level, the        **
** relative IRQ index, WAIT JMPPIN. A program that uses one of these       **
** stops the simulation with an error - it never silently does nothing.    **
**                                                                       **
** Two timing facts are parameters, because the datasheet leaves room and  **
** a bus program must not depend on one cycle either way:                  **
**  sync_stages  an instruction in cycle n sees a pin as it was at the     **
**               clock edge that began cycle n - (sync_stages - 1).        **
**               2 = the two flip-flops of the real synchroniser.          **
**  irq_latency  an IRQ flag set in cycle n is seen from cycle             **
**               n + irq_latency on. 1 = registered, the expected case.    **
** A pin written in cycle n changes at the clock edge that ends cycle n.   **
***************************************************************************/
#ifndef NDM_HOST_PIO_SIM_H
#define NDM_HOST_PIO_SIM_H

#include <stdint.h>
#include <stdbool.h>

#define PIO_SIM_BLOCKS   3
#define PIO_SIM_SMS      4
#define PIO_SIM_FIFO     4            /* 8 for a joined TX FIFO */
#define PIO_SIM_FIFO_MAX 8
#define PIO_SIM_NGPIO    48

typedef struct
{
    /* the program, as pioasm emitted it (origin 0) */
    const uint16_t *prog;
    unsigned        len;
    unsigned        wrap_target, wrap;
    const char     *name;

    /* configuration (what sm_config_set_* would set). Pin numbers are GPIO
     * numbers; they must lie inside the block's 32-pin window. */
    unsigned sideset_bits;      /* total bits taken from the delay field, incl. the opt bit */
    bool     sideset_opt;
    unsigned sideset_base;
    unsigned out_base, out_count;
    unsigned set_base, set_count;
    unsigned in_base,  in_count;   /* in_count 0 = no masking (32) */
    unsigned jmp_pin;
    bool     in_shift_right;       /* out shift is always right here */
    bool     autopull;             /* OSR refilled from the TX FIFO after 32 bits   */
    bool     autopush;             /* ISR to the RX FIFO after 32 bits              */
    unsigned pull_thresh;          /* JMP !OSRE: bits out that count as empty, 0 = 32 */
    bool     rx_put;               /* RX FIFO is 4 registers for MOV RXFIFO[], ISR   */
    bool     fjoin_tx;             /* TX FIFO 8 words deep, no RX FIFO              */
    bool     status_irq;           /* MOV x, STATUS = all ones if an IRQ flag is set */
    unsigned status_n;             /* which: 0-7 this block, +8 previous, +16 next   */

    /* state */
    bool     enabled;
    unsigned pc;
    uint32_t x, y, isr, osr;
    unsigned delay_left;
    bool     stalled;              /* the current instruction is waiting */
    bool     irq_wait_pending;
    unsigned osr_count;            /* bits shifted out of the OSR; 32 = empty        */
    unsigned isr_count;            /* bits shifted into the ISR                      */
    bool     push_pending;         /* an IN has filled the ISR and waits for the FIFO */
    bool     exec_pending;         /* an OUT EXEC instruction runs next              */
    unsigned exec_instr;

    uint32_t tx[PIO_SIM_FIFO_MAX];
    unsigned tx_n;
    uint32_t rx[PIO_SIM_FIFO_MAX];
    unsigned rx_n;

    uint32_t putget[4];            /* the RX FIFO as registers (rx_put)              */

    uint64_t executed;             /* instructions completed, for tests */
} pio_sim_sm;

typedef struct
{
    unsigned   gpio_base;          /* 0 or 16 */
    pio_sim_sm sm[PIO_SIM_SMS];
    uint8_t    irq;                /* flags visible now */
    uint8_t    irq_set_pipe[4];    /* sets on their way (irq_latency) */
    uint32_t   pin_level;          /* shared output level register (window bits) */
    uint32_t   pin_dir;            /* shared direction register, 1 = output      */
    uint32_t   next_level, next_dir;
} pio_sim_block;

typedef struct
{
    pio_sim_block blk[PIO_SIM_BLOCKS];
    unsigned sync_stages;          /* 1..4, normally 2 */
    unsigned irq_latency;          /* 1..3, normally 1 */
    uint64_t cycle;
    uint64_t pad_hist[4];          /* pad levels at the last clock edges */
    int      gpio_owner[PIO_SIM_NGPIO];   /* block that has the pin's function, -1 = none */
    const char *error;             /* set when a program does something unmodelled */
    char     error_text[160];
} pio_sim;

/* Empty simulator: no programs, no pin owners, 2 synchroniser stages, IRQ
 * latency 1. */
void pio_sim_init(pio_sim *sim);

/* The state machine to configure. Fill in prog/len/wrap/pins, then
 * pio_sim_sm_start(). */
pio_sim_sm *pio_sim_get_sm(pio_sim *sim, unsigned block, unsigned sm);
void pio_sim_sm_start(pio_sim *sim, unsigned block, unsigned sm);

/* Give a pin's output function to a block (gpio_set_function). */
void pio_sim_claim_gpio(pio_sim *sim, unsigned gpio, unsigned block);

/* Set pin levels / directions as C would before starting the state machines
 * (pio_sm_set_pins_with_mask / pio_sm_set_pindirs_with_mask). */
void pio_sim_preset_pin(pio_sim *sim, unsigned block, unsigned gpio, bool level, bool is_output);

/* Load a state machine's X register, as C does with pio_sm_exec (put a word,
 * execute "pull", execute "mov x, osr") while it waits. */
void pio_sim_sm_set_x(pio_sim *sim, unsigned block, unsigned sm, uint32_t value);

bool pio_sim_tx_put(pio_sim *sim, unsigned block, unsigned sm, uint32_t word);
bool pio_sim_rx_get(pio_sim *sim, unsigned block, unsigned sm, uint32_t *word);

/* One system-clock cycle. `pads` = the level of every GPIO pad (bit n =
 * GPIO n) at the clock edge that begins this cycle, as the outside world and
 * our own outputs make it. */
void pio_sim_clock(pio_sim *sim, uint64_t pads);

/* What the PIO drives after the last cycle: is the pin an output, and at
 * which level. */
bool pio_sim_gpio_is_output(const pio_sim *sim, unsigned gpio);
bool pio_sim_gpio_level(const pio_sim *sim, unsigned gpio);

/* Total program length loaded into a block (must be <= 32 on the chip). */
unsigned pio_sim_block_instructions(const pio_sim *sim, unsigned block);

#endif /* NDM_HOST_PIO_SIM_H */
