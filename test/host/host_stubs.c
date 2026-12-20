/**************************************************************************
** HOST TEST STUBS - the thin RP2350-only seams nd_devices.c calls        **
**                                                                       **
** nd_devices.c (the registry under test) references two firmware helpers  **
** that are inherently silicon/cross-core and have no host meaning:        **
**                                                                       **
**   nd_watchpoint.*   - Cortex-M33 DWT write-watchpoints (task #4 hunt).  **
**                       On the host there is no DWT; the self-test just    **
**                       "passes" and arming is a no-op.                    **
**   nd_core1_bridge.* - core-1 -> core-0 char/storage marshalling over a  **
**                       pico queue_t. On the host a printed byte has       **
**                       nowhere to go; drop it. (FAT is OFF in this test    **
**                       build, so the storage half is not compiled.)       **
**                                                                       **
** These are the ONLY host substitutes needed to lift the real dispatch    **
** path onto the host - everything else (the registry, the NDDeviceCore    **
** cores, the terminal backend) is the genuine firmware code. See          **
** docs/TESTING.md (was HOST-TESTABILITY.md).                            **
***************************************************************************/
#include <stdint.h>
#include <stddef.h>   /* NULL */

#include "nd_watchpoint.h"
#include "nd_core1_bridge.h"

/* --- nd_watchpoint (DWT) - no-op on the host --------------------------- */
void nd_wp_arm_write(unsigned comp, volatile void *addr)
{
    (void)comp;
    (void)addr;
}

int nd_wp_selftest(void)
{
    return 1;   /* "mechanism proven" - trivially true with no DWT to gate it */
}

const nd_wp_capture *nd_wp_get(unsigned core, unsigned comp)
{
    (void)core;
    (void)comp;
    return NULL;
}

void nd_wp_print_status(void)
{
}

/* --- nd_core1_bridge - char sink is a no-op on the host ---------------- */
void nd_core1_bridge_init(void)
{
}

void nd_core1_bridge_char_out(uint8_t dev_type, uint8_t unit, uint8_t byte)
{
    (void)dev_type;
    (void)unit;
    (void)byte;
}

void nd_core1_bridge_service(void)
{
}

/* ---- configuration ----------------------------------------------------- *
 * nd_devices_init() builds what the running configuration lists. On the
 * board that comes from flash (ndm_config_fw.c, which needs the pico-sdk);
 * here it is the factory set: line printer 0, terminals 1-4, floppy 0,
 * SMD 0, no memory card - the set these tests were written against. */
#include "ndm_config.h"
#include "ndm_config_fw.h"

static ndm_config g_host_cfg;
static int        g_host_cfg_set = 0;

const ndm_config *ndm_config_running(void)
{
    if (!g_host_cfg_set)
    {
        ndm_config_defaults(&g_host_cfg);
        g_host_cfg_set = 1;
    }
    return &g_host_cfg;
}

/* Tests: run the next nd_devices_init() with this configuration. */
void host_config_set(const ndm_config *c)
{
    g_host_cfg     = *c;
    g_host_cfg_set = 1;
}
