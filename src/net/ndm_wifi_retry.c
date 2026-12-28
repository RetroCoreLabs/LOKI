/**************************************************************************
** COMPANION ESP32 - Wi-Fi joining and its light. See ndm_wifi_retry.h.   **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include "ndm_wifi_retry.h"

static void enter(ndm_wifi_retry *r, ndm_wr_state s, uint32_t now)
{
    r->state = s;
    r->since = now;
}

ndm_wr_action ndm_wr_poll(ndm_wifi_retry *r, uint32_t now, bool wanted, bool up)
{
    uint32_t in_state = now - r->since;

    if (!wanted)
    {
        /* A new network that was refused: say so for the same minute. */
        if (r->state != NDM_WR_NONE && (r->state != NDM_WR_FAILED || in_state >= NDM_WR_RETRY_MS))
            enter(r, NDM_WR_NONE, now);
        return NDM_WR_NOTHING;
    }
    if (up)
    {
        if (r->state != NDM_WR_UP)
            enter(r, NDM_WR_UP, now);
        return NDM_WR_NOTHING;
    }
    switch (r->state)
    {
    case NDM_WR_JOINING:
        if (in_state < NDM_WR_JOIN_MS)
            return NDM_WR_NOTHING;
        enter(r, NDM_WR_FAILED, now);
        return NDM_WR_GIVE_UP;
    case NDM_WR_FAILED:
        if (in_state < NDM_WR_RETRY_MS)
            return NDM_WR_NOTHING;
        break;
    default:                                    /* first time, or just lost */
        break;
    }
    enter(r, NDM_WR_JOINING, now);
    return NDM_WR_START;
}

void ndm_wr_trying(ndm_wifi_retry *r, uint32_t now)
{
    enter(r, NDM_WR_JOINING, now);
}

void ndm_wr_tried(ndm_wifi_retry *r, uint32_t now, bool ok, bool wanted)
{
    enter(r, ok ? NDM_WR_UP : wanted ? NDM_WR_NONE : NDM_WR_FAILED, now);
}

bool ndm_wr_light(const ndm_wifi_retry *r, uint32_t now, bool link_up)
{
    uint32_t t = now - r->since;

    switch (r->state)
    {
    case NDM_WR_UP:      return true;
    case NDM_WR_JOINING: return (t / NDM_WR_SLOW_MS) % 2u == 0u;
    case NDM_WR_FAILED:  return (t / NDM_WR_FAST_MS) % 2u == 0u;
    default:             return link_up;
    }
}
