/**************************************************************************
** ND SPSC RING - lock-free single-producer / single-consumer queue      **
**                                                                        **
** The ONE cross-core transport for the whole harness. FreeRTOSConfig.h    **
** is explicit: "Core 0 <-> core 1 uses a lock-free SPSC ring buffer, NOT  **
** a FreeRTOS queue." It must ALSO not be a pico-sdk queue_t: queue_t takes **
** a hardware spinlock and does save_and_disable_interrupts() on every      **
** add/remove, which on the core-1 bus task would serialise the two cores   **
** and stall the hot bus loop - and on core 1 must never be taken (it       **
** deadlocks against core 0's spinlocks; see FreeRTOSConfig.h).             **
**                                                                        **
** WHY A PLAIN VOLATILE RING IS NOT ENOUGH ACROSS CORES:                   **
** ndm_dbglog.c has a volatile SPSC ring, but its writer and reader are     **
** both FreeRTOS tasks on core 0, so `volatile` (a compiler barrier) is all  **
** it needs. Here the producer and consumer are on DIFFERENT physical M33    **
** cores. The Armv8-M memory model lets the core reorder the payload store   **
** after the index store as seen by the other core, so the consumer could    **
** observe head++ while the slot it points at is still stale. We therefore   **
** issue __dmb() (data memory barrier) between the payload copy and the      **
** index publish on the producer, and between observing the index and        **
** reading the payload on the consumer. The RP2350 has no data cache, so a    **
** DMB is sufficient (no clean/invalidate needed).                          **
**                                                                        **
** CONTRACT: exactly ONE producer core calls nd_spsc_try_add(), exactly ONE **
** consumer core calls nd_spsc_try_remove(). nd_spsc_level() is safe from    **
** either. capacity MUST be a power of two; storage MUST be capacity*        **
** elem_size bytes in SRAM (not PSRAM/flash) so both cores reach it fast.    **
**                                                                        **
** head/tail are FREE-RUNNING 32-bit counters (never masked in storage);    **
** the slot index is (counter & (capacity-1)). Because they only ever wrap   **
** at 2^32, head==tail is unambiguously "empty" and (head-tail)==capacity is **
** unambiguously "full" - no sacrificial slot, unlike the byte ring in       **
** ndm_dbglog.c. 32-bit aligned loads/stores are single-copy atomic on the   **
** M33, so a torn index can never be observed.                             **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#ifndef ND_SPSC_H
#define ND_SPSC_H

#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "hardware/sync.h"   /* __dmb() - the cross-core ordering barrier */

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    uint8_t          *buf;        /* storage: capacity * elem_size bytes (SRAM) */
    uint16_t          elem_size;  /* bytes per element                          */
    uint16_t          capacity;   /* number of slots - MUST be a power of two   */
    volatile uint32_t head;       /* producer writes; free-running slot counter */
    volatile uint32_t tail;       /* consumer writes; free-running slot counter */
} nd_spsc;

/** One-time init (call on either core BEFORE the consumer core is launched).
 *  storage must be capacity*elem_size bytes; capacity must be a power of two. */
static inline void nd_spsc_init(nd_spsc *q, void *storage,
                                uint16_t elem_size, uint16_t capacity_pow2)
{
    q->buf       = (uint8_t *)storage;
    q->elem_size = elem_size;
    q->capacity  = capacity_pow2;
    q->head      = 0;
    q->tail      = 0;
}

/** PRODUCER side only. Copies one element in. @return false if full (dropped). */
/* always_inline: a caller in SRAM must not call a copy of it in the flash. */
__attribute__((always_inline)) static inline bool nd_spsc_try_add(nd_spsc *q, const void *elem)
{
    uint32_t head = q->head;          /* our own index - no other writer         */
    uint32_t tail = q->tail;          /* the other core's index (single load)     */
    uint32_t idx;

    if ((uint32_t)(head - tail) >= (uint32_t)q->capacity)
        return false;                 /* full                                     */

    idx = head & (uint32_t)(q->capacity - 1u);
    memcpy(&q->buf[(size_t)idx * q->elem_size], elem, q->elem_size);

    __dmb();                          /* payload lands BEFORE head++ is visible    */
    q->head = head + 1u;              /* publish - consumer may now take this slot  */
    return true;
}

/** CONSUMER side only. Copies one element out. @return false if empty. */
static inline bool nd_spsc_try_remove(nd_spsc *q, void *out)
{
    uint32_t tail = q->tail;          /* our own index - no other writer          */
    uint32_t head = q->head;          /* the other core's index (single load)      */
    uint32_t idx;

    if (head == tail)
        return false;                 /* empty                                    */

    __dmb();                          /* observe head BEFORE reading the payload    */
    idx = tail & (uint32_t)(q->capacity - 1u);
    memcpy(out, &q->buf[(size_t)idx * q->elem_size], q->elem_size);

    __dmb();                          /* payload read BEFORE we free the slot        */
    q->tail = tail + 1u;              /* publish - producer may now reuse this slot  */
    return true;
}

/** Elements currently queued. Safe from either core (a snapshot; may be stale). */
static inline uint32_t nd_spsc_level(const nd_spsc *q)
{
    return (uint32_t)(q->head - q->tail);
}

#ifdef __cplusplus
}
#endif

#endif /* ND_SPSC_H */
