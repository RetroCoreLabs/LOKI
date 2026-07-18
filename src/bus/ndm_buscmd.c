/**************************************************************************
** BUS COMMAND CHANNEL - see ndm_buscmd.h.                                **
**                                                                        **
** Just the transport: a pico-sdk queue_t carrying fixed 8-byte commands   **
** from core 0 to whatever executes them (the real core-1 bus loop later,  **
** the sim in ndm_dbg.c today).                                            **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include "pico/util/queue.h"

#include "ndm_buscmd.h"

#define NDM_BUSCMD_LEN 16   /* queued commands (plenty - these are user-paced) */

static queue_t g_cmdq;
static bool    g_inited = false;

void ndm_buscmd_init(void)
{
    if (g_inited)
        return;
    queue_init(&g_cmdq, sizeof(ndm_bus_cmd), NDM_BUSCMD_LEN);
    g_inited = true;
}

bool ndm_buscmd_submit(const ndm_bus_cmd *c)
{
    if (!g_inited || c == NULL)
        return false;
    return queue_try_add(&g_cmdq, c);
}

bool ndm_buscmd_try_get(ndm_bus_cmd *c)
{
    if (!g_inited || c == NULL)
        return false;
    return queue_try_remove(&g_cmdq, c);
}
