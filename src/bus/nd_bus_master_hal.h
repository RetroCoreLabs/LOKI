/**************************************************************************
** DMA HAL over nd_bus_master - routes each device DMA word through the    **
** REAL ND-100 bus-master handshake                                        **
**                                                                        **
** nd_dma_engine drives an nd_bus_hal (dma_start/poll/busy) one word per   **
** tick - exactly nd_bus_master's client port. This HAL wires those two    **
** together: each word the floppy/SMD core moves runs the full            **
** request/grant/data handshake of nd_bus_master against a virtual BCU +   **
** memory model whose memory IS the nd_ndmem window (shared with the       **
** console harness). So the device DMA path exercises the verified master, **
** not a same-tick shortcut.                                               **
**                                                                        **
** This is the VIRTUAL (pin-free) master transport - the analogue of the   **
** slave's nd_bus_virtual. The gpio master (real pins) is a later backend  **
** behind the same seam. Selected by NDM_DMA_VIA_MASTER; when off, the      **
** device path keeps using nd_ndmem_dma_hal (the same-tick virtual memory). **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef ND_BUS_MASTER_HAL_H
#define ND_BUS_MASTER_HAL_H

#include "nd_bus_hal.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Init the master-backed DMA HAL. Call AFTER nd_ndmem_init() (it drives the
 *  nd_ndmem window as the DMA target memory). */
void nd_bus_master_hal_init(void);

/** The nd_bus_hal to hand to nd_dma_engine_init(). Its dma_start/poll/busy
 *  drive an internal nd_bus_master through the request/grant/data cycle. */
const nd_bus_hal *nd_bus_master_hal_get(void);

#ifdef __cplusplus
}
#endif

#endif /* ND_BUS_MASTER_HAL_H */
