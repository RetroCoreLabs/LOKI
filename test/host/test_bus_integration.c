/**************************************************************************
** HOST TEST - the full slave->registry->core path                       **
**                                                                       **
** Drives the ND-100 bus handshake (nd_bus_slave) through the REAL device **
** registry adapter (nd_devices_bus_slave_dev) into REAL NDDeviceCore     **
** cores - the exact wiring the gpio backend will use on hardware, minus  **
** the pins. Proves that a scripted IOX/IDENT bus sequence reaches the     **
** line-printer core, mutates it, and reads back correctly. host_dispatch **
** proves the registry with decoded cycles; THIS proves it end-to-end     **
** from raw bus edges through the verified handshake.                     **
**                                                                       **
** Line printer (thumbwheel 0): base 0430, status +2, control +3,         **
** ident 03, level 10.                                                    **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "td_test.h"
#include "bus_master_sim.h"     /* scripted CPU-side bus master (bms_*) */
#include "nd_devices.h"         /* the registry + its nd_bus_slave_dev adapter */

#define LP_BASE     0430u
#define LP_STATUS  (LP_BASE + 2u)   /* read  */
#define LP_CONTROL (LP_BASE + 3u)   /* write */
#define LP_IDENT    003u
#define LP_LEVEL    10u

/* Line-printer status/control bit positions (nd_lineprinter.c). */
#define ST_READY_BIT       3u   /* ready for transfer   */
#define ST_INT_ENABLED_BIT 0u   /* ready interrupt on   */
#define CT_INT_ENABLE_BIT  0u   /* enable ready int     */

int main(void)
{
    bms_sim  S;
    uint16_t v, code;
    bool     hit;

    memset(&S, 0, sizeof S);
    nd_devices_init();                       /* build + register the real cores */
    bms_init(&S, nd_devices_bus_slave_dev()); /* handshake over the registry     */

    /* 1: read the printer status over the real bus handshake. Ready after init. */
    v = bms_iox_read(&S, LP_STATUS, /*expect_claimed=*/true);
    CHECK((v & (1u << ST_READY_BIT)) != 0, "printer READY after init");
    CHECK((v & (1u << ST_INT_ENABLED_BIT)) == 0, "int not enabled yet");

    /* 2: an address no registered core owns answers nothing (reads 0). */
    v = bms_iox_read(&S, 0500u, /*expect_claimed=*/false);
    CHECK_EQ(v, 0u, "unclaimed address reads 0");

    /* 3: WRITE the control register to enable the ready interrupt. Direction is
     *    the address LSB (0433 odd), routed through the registry to the core. */
    bms_iox_write(&S, LP_CONTROL, (uint16_t)(1u << CT_INT_ENABLE_BIT));

    /* 4: status now shows the interrupt-enabled bit (the write reached the core). */
    v = bms_iox_read(&S, LP_STATUS, true);
    CHECK((v & (1u << ST_INT_ENABLED_BIT)) != 0, "int enabled after control write");

    /* Advance the devices as the real bus loop does, then the printer (ready +
     * int enabled) asserts level 10. */
    nd_devices_tick();
    CHECK((nd_devices_int_bits() & (1u << LP_LEVEL)) != 0, "level 10 asserted");

    /* 5: IDENT level 10 (code 004) -> the printer answers with ident 03. Proves
     *    the encoded-level decode reaches the core's ident() through the adapter. */
    code = 0;
    hit  = bms_ident(&S, 0004u, &code);
    CHECK(hit, "IDENT level 10 hits the line printer");
    CHECK_EQ(code, LP_IDENT, "IDENT returns the printer's ident code 03");

    /* 5b: the printer dropped its request when it answered (as the real card
     *     clears its interrupt enable on IDENT). The registry reports that at
     *     once, through the same seam the real-pins backend uses to release
     *     the BINT line with the answer. */
    CHECK(nd_devices_bus_slave_dev()->int_bits != NULL,
          "the registry tells the backend what is still pending");
    CHECK((nd_devices_bus_slave_dev()->int_bits(NULL) & (1u << LP_LEVEL)) == 0,
          "level 10 no longer wanted right after the IDENT answer");
    CHECK((nd_devices_int_bits() & (1u << LP_LEVEL)) == 0,
          "level 10 released by the answering device");

    /* 5c: a second IDENT on level 10 finds nobody. */
    code = 0xFFFFu;
    hit  = bms_ident(&S, 0004u, &code);
    CHECK(!hit, "IDENT level 10 again: nobody answers");

    /* 6: IDENT level 13 (code 043) -> nobody there. */
    code = 0xFFFFu;
    hit  = bms_ident(&S, 0043u, &code);
    CHECK(!hit, "IDENT level 13 misses");
    CHECK_EQ(code, 0u, "IDENT miss leaves code 0");

    TD_DONE();
}
