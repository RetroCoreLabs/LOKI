/**************************************************************************
** BUS COMMAND CHANNEL - core 0 → bus interface (reverse of the debug pipe)**
**                                                                        **
** The debug logger streams events core1→core0. THIS is the other          **
** direction: the console (core 0) submits commands for the bus interface  **
** to execute - force a pin, force an interrupt level, run a test DMA. When **
** the real core-1 bus loop exists it drains this queue and drives actual   **
** GPIO/PIO. Until then a SIMULATED consumer (in ndm_dbg.c) turns each      **
** command into the same event stream the dashboard shows, so the API is    **
** real now and only the executor changes later.                          **
**                                                                        **
** A pico-sdk queue_t (core-safe) carries the fixed 8-byte command.        **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef NDM_BUSCMD_H
#define NDM_BUSCMD_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum
{
    NDM_CMD_SET_PIN = 1, /* arg8 = pin index, arg16 bit0 = level (0/1)     */
    NDM_CMD_PULSE_INT,   /* arg8 = level 10-13, arg16 bit0 = on/off        */
    NDM_CMD_FORCE_DMA,   /* addr = start addr, arg16 = words, arg8 bit0 = write */
    NDM_CMD_CLEAR        /* clear all forced pins/interrupts               */
} ndm_cmd_type;

typedef struct
{
    uint8_t  type;   /* ndm_cmd_type */
    uint8_t  arg8;
    uint16_t arg16;
    uint32_t addr;
} ndm_bus_cmd;       /* 8 bytes */

/** Create the command queue. Call once. */
void ndm_buscmd_init(void);

/** Submit a command (core 0 / console). @return false if the queue is full. */
bool ndm_buscmd_submit(const ndm_bus_cmd *c);

/** Fetch one command (the executor: real core-1 loop, or the sim). */
bool ndm_buscmd_try_get(ndm_bus_cmd *c);

#ifdef __cplusplus
}
#endif

#endif /* NDM_BUSCMD_H */
