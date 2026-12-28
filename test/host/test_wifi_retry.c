/**************************************************************************
** HOST TEST - when the ESP32 joins the Wi-Fi, and its light              **
** (ndm_wifi_retry.c).                                                    **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include "td_test.h"
#include "ndm_wifi_retry.h"

static ndm_wifi_retry R;
static uint32_t       T;
static unsigned       g_starts, g_gave_up;

/* Runs `ms`, a poll every 10 ms. @return how often the light changed. */
static unsigned run(uint32_t ms, bool wanted, bool up, bool link)
{
    uint32_t end = T + ms;
    unsigned changes = 0u;
    bool     was = ndm_wr_light(&R, T, link);

    while (T != end)
    {
        ndm_wr_action a = ndm_wr_poll(&R, T, wanted, up);
        bool          on = ndm_wr_light(&R, T, link);

        g_starts  += (a == NDM_WR_START) ? 1u : 0u;
        g_gave_up += (a == NDM_WR_GIVE_UP) ? 1u : 0u;
        changes   += (on != was) ? 1u : 0u;
        was = on;
        T += 10u;
    }
    return changes;
}

int main(void)
{
    unsigned i;

    T = 0xFFFFF000u;                    /* the clock wraps during the test */
    R.since = T;

    printf("1. no network stored\n");
    CHECK(run(3000u, false, false, false) == 0u && !ndm_wr_light(&R, T, false), "off: LOKI not heard yet");
    CHECK(run(3000u, false, false, true) == 0u && ndm_wr_light(&R, T, true), "on: LOKI and the ESP talk");
    CHECK_EQ(g_starts, 0u, "nothing joined");

    printf("2. joining, refused, once a minute\n");
    for (i = 1u; i <= 3u; i++)
    {
        unsigned slow = run(NDM_WR_JOIN_MS, true, false, true), fast;

        CHECK_EQ(g_starts, i, "one join");
        CHECK(slow >= 28u && slow <= 31u, "slow blink");
        fast = run(NDM_WR_RETRY_MS, true, false, true);
        CHECK_EQ(g_gave_up, i, "given up");
        CHECK(fast >= 595u && fast <= 601u, "fast blink");
        CHECK_EQ(g_starts, i, "not again before the minute is over");
    }

    printf("3. joined, lost\n");
    run(4000u, true, false, true);
    CHECK_EQ(g_starts, 4u, "the next join");
    (void)run(10u, true, true, true);
    CHECK(run(100000u, true, true, true) == 0u && ndm_wr_light(&R, T, false), "light on, no blink");
    CHECK(run(4000u, true, false, true) >= 6u && g_starts == 5u, "lost: joined again at once, slow blink");

    printf("4. a new network\n");
    ndm_wr_trying(&R, T);
    CHECK(ndm_wr_light(&R, T, false) && !ndm_wr_light(&R, T + NDM_WR_SLOW_MS, false), "slow blink");
    ndm_wr_tried(&R, T, false, true);
    (void)run(10u, true, false, true);
    CHECK_EQ(g_starts, 6u, "refused: the stored one at once");
    ndm_wr_trying(&R, T);
    ndm_wr_tried(&R, T, false, false);
    CHECK(run(50000u, false, false, true) >= 490u, "refused, none stored: fast blink");
    (void)run(11000u, false, false, true);
    CHECK(run(5000u, false, false, true) == 0u && ndm_wr_light(&R, T, true), "then as with no network");
    ndm_wr_trying(&R, T);
    ndm_wr_tried(&R, T, true, true);
    CHECK(run(5000u, true, true, true) == 0u && g_starts == 6u, "joined: light on");
    (void)run(10u, false, false, true);
    CHECK(R.state == NDM_WR_NONE, "forgotten");

    TD_DONE();
}
