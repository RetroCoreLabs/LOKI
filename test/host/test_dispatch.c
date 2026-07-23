/**************************************************************************
** HOST TEST - nd_devices.c registry + dispatch (the integration layer)   **
**                                                                       **
** THIS is the gap the analysis flagged: the device cores are unit-tested  **
** in isolation, but nothing proved the REGISTRY wires their addresses /   **
** idents / interrupt levels correctly, nor that nd_devices_dispatch()     **
** routes a decoded bus_cycle to the right core and tags the response.     **
** That logic previously ran only on the Pico, validated by hand at the    **
** console.                                                               **
**                                                                       **
** Here the REAL nd_devices.c runs on the host (FAT/DEBUG off, watchpoint  **
** + core1-bridge stubbed - see host_stubs.c), driving the REAL            **
** NDDeviceCore line printer + terminal cores through the same transaction **
** seam (bus_cycle/bus_response) the virtual harness uses. No pins, fully  **
** deterministic.                                                         **
**                                                                       **
** Device map (nd_lineprinter.c / nd_terminal.c, thumbwheel 0/1):          **
**   line printer  base 0430 (0430-0433), ident 03, level 10               **
**   terminal ch0  base 0300 (tw 1),      ident 01, level 10/12            **
** Class tags with DEBUG off (nd_devices.c fallbacks): LP = 5, TERM = 4.   **
***************************************************************************/
#include <stdint.h>
#include <stdbool.h>
#include <string.h>

#include "td_test.h"
#include "nd_bus_transport.h"
#include "nd_devices.h"

#define LP_DEVCLASS    5u   /* mirrors nd_devices.c's DEBUG-off fallback */
#define TERM_DEVCLASS  4u
#define LP_LEVEL       10u
#define LP_IDENT       003u

/* Build a decoded cycle inline - what the transport's sample() would hand us. */
static bus_cycle make_iox(bus_op op, uint32_t addr, uint16_t wdata)
{
    bus_cycle c;
    memset(&c, 0, sizeof c);
    c.op      = op;
    c.address = addr;
    c.wdata   = wdata;
    return c;
}

/* An IOX read must route to the claiming core and tag the response class. */
static void test_read_routing(void)
{
    bus_cycle    c;
    bus_response r;

    c = make_iox(BUS_IOX_READ, 0430, 0);     /* line printer status region */
    nd_devices_dispatch(&c, &r);
    CHECK(r.drove_data, "line printer claims its base 0430");
    CHECK_EQ(r.dev_type, LP_DEVCLASS, "response tagged as line printer");

    c = make_iox(BUS_IOX_READ, 0300, 0);     /* terminal channel 0 */
    nd_devices_dispatch(&c, &r);
    CHECK(r.drove_data, "terminal claims its base 0300");
    CHECK_EQ(r.dev_type, TERM_DEVCLASS, "response tagged as terminal");
}

/* An address no device owns must produce no data (daisy chain passes on). */
static void test_unclaimed_address(void)
{
    bus_cycle    c = make_iox(BUS_IOX_READ, 0100, 0);   /* nobody's register */
    bus_response r;

    nd_devices_dispatch(&c, &r);
    CHECK(!r.drove_data, "unclaimed address drives no data");
    CHECK_EQ(r.ident_code, 0, "unclaimed read leaves ident 0");
}

/* Full interrupt flow through the registry: enabling the printer's ready
 * interrupt (it is ready after init) must raise level 10 in the aggregate,
 * and an IDENT on level 10 must be answered by the printer's ident code. */
static void test_interrupt_and_ident(void)
{
    bus_cycle    c;
    bus_response r;

    /* No interrupt is pending straight after init. */
    CHECK_EQ(nd_devices_int_bits() & (1u << LP_LEVEL), 0, "no L10 pending at init");

    /* Write the control register (base+3 = 0433) with the ready-interrupt
     * enable bit (CT_INT_ENABLE = bit 0). */
    c = make_iox(BUS_IOX_WRITE, 0433, (uint16_t)(1u << 0));
    nd_devices_dispatch(&c, &r);
    CHECK_EQ(r.dev_type, LP_DEVCLASS, "control write routed to the printer");

    nd_devices_tick();   /* advance devices, as the real bus loop does */

    CHECK((nd_devices_int_bits() & (1u << LP_LEVEL)) != 0,
          "printer raises level 10 once its ready interrupt is enabled");

    /* IDENT on level 10 - the printer has a pending interrupt, so it answers. */
    memset(&c, 0, sizeof c);
    c.op    = BUS_IDENT;
    c.level = LP_LEVEL;
    nd_devices_dispatch(&c, &r);
    CHECK_EQ(r.ident_code, LP_IDENT, "printer answers IDENT 10 with ident 03");
    CHECK_EQ(r.dev_type, LP_DEVCLASS, "IDENT answer tagged as line printer");

    /* IDENT on a level nobody has pending - no answer, chain passes on. */
    memset(&c, 0, sizeof c);
    c.op    = BUS_IDENT;
    c.level = 13u;
    nd_devices_dispatch(&c, &r);
    CHECK_EQ(r.ident_code, 0, "IDENT on an idle level is unanswered");
}

int main(void)
{
    nd_devices_init();     /* construct + register the enabled cores once */

    test_read_routing();
    test_unclaimed_address();
    test_interrupt_and_ident();

    TD_DONE();
}
