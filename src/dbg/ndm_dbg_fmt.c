/**************************************************************************
** BUS DEBUG EVENT BODY FORMATTER - see ndm_dbg_fmt.h.                     **
**                                                                        **
** The exact payload-decode contract documented in ndm_dbg.h ("The 32-bit **
** payload is packed by msg_type"): keep this switch in lockstep with that **
** table and with the producers that pack the payload. Octal is used for   **
** ND-100 addresses/data/ident to match the machine's native radix.       **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>   /* snprintf */

#include "ndm_dbg_fmt.h"

#if NDM_ENABLE_DEBUG

void ndm_dbg_fmt_body(const ndm_msg *m, char *b, size_t n)
{
    switch (m->msg_type)
    {
    case NDM_MSG_ADDR_LATCH:
        snprintf(b, n, "LATCH  %06o %c", (unsigned)(m->payload & 0xFFFFFFu),
                 (m->flags & NDM_F_WRITE) ? 'W' : 'R');
        break;
    case NDM_MSG_DATA_READ:
        snprintf(b, n, "READ   = %06o", (unsigned)(m->payload & 0xFFFFu));
        break;
    case NDM_MSG_DATA_WRITE:
        snprintf(b, n, "WRITE  = %06o", (unsigned)(m->payload & 0xFFFFu));
        break;
    case NDM_MSG_PIN_CHANGE:
        snprintf(b, n, "PIN    %04x (chg %04x)", (unsigned)(m->payload & 0xFFFFu),
                 (unsigned)((m->payload >> 16) & 0xFFFFu));
        break;
    case NDM_MSG_IRQ_CHANGE:
        snprintf(b, n, "IRQ    sum=%02x lvl=%u", (unsigned)(m->payload & 0xFFu),
                 (unsigned)((m->payload >> 8) & 0xFFu));
        break;
    case NDM_MSG_IDENT:
        snprintf(b, n, "IDENT  lvl=%u ident=%o",
                 (unsigned)((m->payload >> 16) & 0xFFu),
                 (unsigned)(m->payload & 0xFFFFu));
        break;
    case NDM_MSG_DEV_EVENT:
        snprintf(b, n, "DEV    code=%u (%u,%u,%u)", (unsigned)(m->payload & 0xFFu),
                 (unsigned)((m->payload >> 8) & 0xFFu),
                 (unsigned)((m->payload >> 16) & 0xFFu),
                 (unsigned)((m->payload >> 24) & 0xFFu));
        break;
    case NDM_MSG_MARK:
        snprintf(b, n, "MARK");
        break;
    case NDM_MSG_IO_OP:
        /* One resolved disk block op: direction, sector (LBA) and word count.
         * The device class + unit ("SMD /0") are already added by fmt_event, so
         * the row reads e.g. "SMD /0  IO  RD lba=1234 n=512w". LBA is decimal
         * (a linear block number, not an ND address), count is ND words. See the
         * IO_OP packing contract in ndm_dbg.h. */
        snprintf(b, n, "IO  %s lba=%lu n=%uw",
                 (m->flags & NDM_F_WRITE) ? "WR" : "RD",
                 (unsigned long)((m->payload >> 11) & 0x1FFFFFu),
                 (unsigned)(m->payload & 0x7FFu));
        break;
    default:
        snprintf(b, n, "? type=%u", m->msg_type);
        break;
    }
}

#endif /* NDM_ENABLE_DEBUG */
