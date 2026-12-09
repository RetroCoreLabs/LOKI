/**************************************************************************
** ND BUS TRANSPORT - the sample/drive seam                              **
**                                                                        **
** The bus loop talks to the outside world through THIS, never through    **
** GPIO directly. Two backends implement it (see docs/design/             **
** TESTING.md (was VIRTUAL-BUS-HARNESS.md)):                                               **
**                                                                        **
**   virtual (nd_bus_virtual.c) - sample() pops an injected cycle from the **
**       console reverse channel; drive() folds the response into the      **
**       debug logger. Validates the whole architecture with NO pins.      **
**   gpio    (later)            - sample() decodes real ND-bus pins;        **
**       drive() drives them. Nothing above this seam changes.             **
**                                                                        **
** sample() presents an ALREADY-DECODED cycle (transaction-level), so the  **
** device-dispatch layer is identical for both backends. A signal-accurate **
** virtual mode can be added later under the same seam.                    **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef ND_BUS_TRANSPORT_H
#define ND_BUS_TRANSPORT_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/** One decoded bus cycle handed to the device layer. */
typedef enum
{
    BUS_NONE = 0,    /* bus idle - sample() returns false                    */
    BUS_IOX_READ,    /* CPU reads an IOX register this device claims          */
    BUS_IOX_WRITE,   /* CPU writes an IOX register                            */
    BUS_IDENT,       /* OUTIDENT on a level - who answers?                    */
    BUS_DMA          /* block transfer (device is DMA master)                 */
} bus_op;

typedef struct
{
    bus_op   op;
    uint32_t address;   /* IOX absolute address / DMA start address           */
    uint16_t wdata;     /* IOX write data                                     */
    uint16_t level;     /* IDENT level (10-13)                                */
    uint16_t words;     /* DMA length (words)                                 */
    bool     is_write;  /* DMA direction (true = memory write)                */
} bus_cycle;

typedef struct
{
    bool     drove_data;  /* IOX read produced data (assert BDRY + data)      */
    uint16_t rdata;       /* the read data                                    */
    uint16_t ident_code;  /* IDENT answer (0 = nobody / pass daisy chain)     */
    bool     error;       /* a device flagged an error                        */
    uint8_t  dev_type;    /* ndm_dev_class of the answering device (for logs) */
    uint8_t  dev_unit;    /* its unit / thumbwheel                            */
} bus_response;

/** The transport a bus loop drives.
 *
 * TIMING [core-1 requirement, see docs/TESTING.md (was VIRTUAL-BUS-HARNESS.md) §6a]: the
 * gpio backend's sample()/drive() run every bus cycle on the core-1 bus task
 * (pinned, high-priority, never blocks), so they MUST be placed in SRAM - define them with
 * `__time_critical_func(name)` (or `__not_in_flash_func`) so they never stall on
 * a flash-XIP miss, and keep their hot state in SRAM / `__scratch_x` - NEVER in
 * PSRAM. The virtual backend (core 0, non-critical) does not need this. */
typedef struct nd_bus_transport
{
    /** Fetch the next decoded cycle. @return false when the bus is idle. */
    bool (*sample)(void *ctx, bus_cycle *out);

    /** Publish the device layer's response (drive pins / log it). */
    void (*drive)(void *ctx, const bus_cycle *c, const bus_response *r);

    void *ctx;
} nd_bus_transport;

#ifdef __cplusplus
}
#endif

#endif /* ND_BUS_TRANSPORT_H */
