/**************************************************************************
** BUS DEBUG EVENT BODY FORMATTER - the pure payload->text decode          **
**                                                                        **
** Lifted out of ndm_dbg.c so the wire-format decode (how each ndm_msg     **
** payload is unpacked and rendered - the octal address, the IDENT         **
** level/code split, the PIN state|changed halves, ...) can be host        **
** unit-tested with NO pico-sdk, NO console, NO clock globals. This is the **
** ONLY genuinely pure piece of the ~1850-line logger: it reads only the   **
** ndm_msg struct fields and writes a caller-supplied buffer.              **
**                                                                        **
** Everything else in ndm_dbg.c (fmt_ts / fmt_event) touches the wall-     **
** clock globals, and the command/dashboard half is woven through the      **
** PIN_ / PBIT sim tables - both deliberately left in place.               **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_DBG_FMT_H
#define NDM_DBG_FMT_H

#include <stddef.h>   /* size_t */

#include "ndm_dbg.h"  /* ndm_msg + NDM_MSG_* / NDM_F_* (under NDM_ENABLE_DEBUG) */

#if NDM_ENABLE_DEBUG

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Render one event's BODY - the "LATCH 000123 W" / "IDENT lvl=3 ident=43"
 * tail - into `b` (size `n`, always NUL-terminated by snprintf). Pure: depends
 * only on `m`'s fields, never on any global or hardware state. The timestamp
 * and the DEV/unit prefix are added by the (impure) caller in ndm_dbg.c.
 *
 * @param m  the event to format (must be non-NULL)
 * @param b  destination buffer
 * @param n  size of `b` in bytes
 */
void ndm_dbg_fmt_body(const ndm_msg *m, char *b, size_t n);

#ifdef __cplusplus
}
#endif

#endif /* NDM_ENABLE_DEBUG */

#endif /* NDM_DBG_FMT_H */
