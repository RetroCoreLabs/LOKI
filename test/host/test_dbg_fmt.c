/**************************************************************************
** HOST TEST - ndm_dbg_fmt.c: the bus-debug event BODY decode             **
**                                                                        **
** Pins the wire-format rendering of every ndm_msg_type: the octal        **
** address/data radix, the W/R direction char, and the packed-payload     **
** field splits (PIN state|changed, IRQ sum|level, IDENT code|level, the  **
** four DEV bytes). This is the ONE genuinely pure piece of the ~1850-line **
** logger; extracting it lets us lock the format the console + /log.txt    **
** sink both render, with no pico-sdk/clock/console in the loop.           **
**                                                                        **
** The payload packing under test is the contract documented in ndm_dbg.h **
** ("The 32-bit payload is packed by msg_type").                          **
***************************************************************************/
#include <string.h>

#include "td_test.h"
#include "ndm_dbg_fmt.h"

/* Build one message with the packed payload for a given type. */
static ndm_msg mk(uint8_t type, uint8_t flags, uint32_t payload)
{
    ndm_msg m;
    memset(&m, 0, sizeof m);
    m.msg_type = type;
    m.flags    = flags;
    m.payload  = payload;
    return m;
}

int main(void)
{
    char b[64];
    ndm_msg m;

    /* 1: ADDR_LATCH - 24-bit address in octal + direction char from NDM_F_WRITE.
     *    0x01234 = 0o11064; read (no WRITE flag) -> 'R'. */
    m = mk(NDM_MSG_ADDR_LATCH, 0, 0x1234u);
    ndm_dbg_fmt_body(&m, b, sizeof b);
    CHECK_STR_EQ(b, "LATCH  011064 R", "ADDR_LATCH read: octal addr + R");

    /* write flag flips the direction char and nothing else. */
    m = mk(NDM_MSG_ADDR_LATCH, NDM_F_WRITE, 0x1234u);
    ndm_dbg_fmt_body(&m, b, sizeof b);
    CHECK_STR_EQ(b, "LATCH  011064 W", "ADDR_LATCH write: octal addr + W");

    /* the 24-bit mask: high byte of the payload must NOT leak into the address. */
    m = mk(NDM_MSG_ADDR_LATCH, 0, 0xFF000001u);
    ndm_dbg_fmt_body(&m, b, sizeof b);
    CHECK_STR_EQ(b, "LATCH  000001 R", "ADDR_LATCH masks to 24 bits");

    /* 2: DATA_READ / DATA_WRITE - 16-bit data in octal. 0o777 = 0x1FF. */
    m = mk(NDM_MSG_DATA_READ, 0, 0x01FFu);
    ndm_dbg_fmt_body(&m, b, sizeof b);
    CHECK_STR_EQ(b, "READ   = 000777", "DATA_READ: octal 16-bit");

    m = mk(NDM_MSG_DATA_WRITE, 0, 0xFFFFu);
    ndm_dbg_fmt_body(&m, b, sizeof b);
    CHECK_STR_EQ(b, "WRITE  = 177777", "DATA_WRITE: octal 16-bit (all ones)");

    /* The 16-bit mask on DATA: junk in the high half of the payload must NOT
     * leak into the rendered word (parallel to the ADDR_LATCH mask check). */
    m = mk(NDM_MSG_DATA_READ, 0, 0xDEAD0001u);
    ndm_dbg_fmt_body(&m, b, sizeof b);
    CHECK_STR_EQ(b, "READ   = 000001", "DATA_READ masks to 16 bits");

    /* 3: PIN_CHANGE - state in low 16, changed-mask in high 16, both hex. */
    m = mk(NDM_MSG_PIN_CHANGE, 0, (0x00A5u << 16) | 0x1234u);
    ndm_dbg_fmt_body(&m, b, sizeof b);
    CHECK_STR_EQ(b, "PIN    1234 (chg 00a5)", "PIN_CHANGE: state|changed split");

    /* 4: IRQ_CHANGE - sum in low 8, level in bits 8-15, both hex. */
    m = mk(NDM_MSG_IRQ_CHANGE, 0, (0x0Cu << 8) | 0x03u);
    ndm_dbg_fmt_body(&m, b, sizeof b);
    CHECK_STR_EQ(b, "IRQ    sum=03 lvl=12", "IRQ_CHANGE: sum|level split");

    /* 5: IDENT - code in low 16 (octal), level in bits 16-23 (decimal).
     *    level 13, code 0o43 = 0x23. */
    m = mk(NDM_MSG_IDENT, 0, (13u << 16) | 0x0023u);
    ndm_dbg_fmt_body(&m, b, sizeof b);
    CHECK_STR_EQ(b, "IDENT  lvl=13 ident=43", "IDENT: level dec + code octal");

    /* IDENT field masks: the level reads bits 16-23 (&0xFF) and the code the low
     * 16, so bits 24-31 must not bleed into the level. Set the top byte to 0xFF
     * and level 13: level must still render 13, code still octal. */
    m = mk(NDM_MSG_IDENT, 0, (0xFFu << 24) | (13u << 16) | 0x0023u);
    ndm_dbg_fmt_body(&m, b, sizeof b);
    CHECK_STR_EQ(b, "IDENT  lvl=13 ident=43", "IDENT: level masks off bits 24-31");

    /* 6: DEV_EVENT - four packed bytes code|a<<8|b<<16|c<<24, all decimal. */
    m = mk(NDM_MSG_DEV_EVENT, 0, (4u << 24) | (3u << 16) | (2u << 8) | 1u);
    ndm_dbg_fmt_body(&m, b, sizeof b);
    CHECK_STR_EQ(b, "DEV    code=1 (2,3,4)", "DEV_EVENT: four packed bytes");

    /* 7: MARK - no payload rendered. */
    m = mk(NDM_MSG_MARK, 0, 0xDEADBEEFu);
    ndm_dbg_fmt_body(&m, b, sizeof b);
    CHECK_STR_EQ(b, "MARK", "MARK: fixed text, payload ignored");

    /* 8: IO_OP - disk block op. payload = lba(bits 11-31) | words(bits 0-10);
     *    direction from NDM_F_WRITE. lba 1234, 512 words, READ. */
    m = mk(NDM_MSG_IO_OP, 0, (1234u << 11) | (512u & 0x7FFu));
    ndm_dbg_fmt_body(&m, b, sizeof b);
    CHECK_STR_EQ(b, "IO  RD lba=1234 n=512w", "IO_OP read: lba + word count");

    /* write flag flips the direction to WR; unpack the same fields. */
    m = mk(NDM_MSG_IO_OP, NDM_F_WRITE, (1234u << 11) | (512u & 0x7FFu));
    ndm_dbg_fmt_body(&m, b, sizeof b);
    CHECK_STR_EQ(b, "IO  WR lba=1234 n=512w", "IO_OP write: direction char");

    /* field split: the 11-bit word count and 21-bit LBA must not bleed into each
     *  other. Max count 2047 (0x7FF) with a large LBA (0xCE000 ~ the 825 MB SMD
     *  top sector) - both must decode exactly. */
    m = mk(NDM_MSG_IO_OP, 0, (0xCE000u << 11) | 0x7FFu);
    ndm_dbg_fmt_body(&m, b, sizeof b);
    CHECK_STR_EQ(b, "IO  RD lba=843776 n=2047w", "IO_OP: lba|words field split");

    /* 9: unknown type -> the diagnostic fallback (proves default arm). */
    m = mk(99, 0, 0);
    ndm_dbg_fmt_body(&m, b, sizeof b);
    CHECK_STR_EQ(b, "? type=99", "unknown type: fallback string");

    TD_DONE();
}
