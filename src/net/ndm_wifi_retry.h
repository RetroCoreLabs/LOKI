/**************************************************************************
** COMPANION ESP32 - when to join the Wi-Fi network, and what the light   **
** shows meanwhile                                                        **
**                                                                        **
**   no network stored   light on once LOKI and the ESP talk, else off    **
**   joining             slow blink                                       **
**   not joined          fast blink; tried again a minute later           **
**   on the network      light on                                         **
**   network lost        joined again at once: slow blink                 **
**                                                                        **
** Plain C11, no ESP-IDF; tested on the PC (test_wifi_retry.c). The       **
** sketch does what ndm_wr_poll() returns and drives the light.           **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_WIFI_RETRY_H
#define NDM_WIFI_RETRY_H

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/* A WPA2 join can take 5..8 s, and starting again in the middle tears it
 * down (HDLCGW, bench 2026-11-08): long on purpose. */
#define NDM_WR_JOIN_MS   15000u
#define NDM_WR_RETRY_MS  60000u     /* from a failed join to the next one    */
#define NDM_WR_SLOW_MS     500u     /* half a period of the slow blink       */
#define NDM_WR_FAST_MS     100u     /* ... and of the fast one               */

typedef enum { NDM_WR_NONE = 0, NDM_WR_JOINING, NDM_WR_FAILED, NDM_WR_UP } ndm_wr_state;
typedef enum { NDM_WR_NOTHING = 0, NDM_WR_START, NDM_WR_GIVE_UP } ndm_wr_action;

typedef struct
{
    ndm_wr_state state;
    uint32_t     since;             /* ms: when `state` began                */
} ndm_wifi_retry;

/** @param wanted  a network is stored
 *  @param up      the radio is on it
 *  @return START: begin a join now. GIVE_UP: stop the one that runs. */
ndm_wr_action ndm_wr_poll(ndm_wifi_retry *r, uint32_t now, bool wanted, bool up);

/** A new network is being tried outside ndm_wr_poll() ... */
void ndm_wr_trying(ndm_wifi_retry *r, uint32_t now);
/** ... and this is how it ended. @param wanted  an older network is stored:
 *  it is joined again at once. */
void ndm_wr_tried(ndm_wifi_retry *r, uint32_t now, bool ok, bool wanted);

/** Is the light on at this moment? */
bool ndm_wr_light(const ndm_wifi_retry *r, uint32_t now, bool link_up);

#ifdef __cplusplus
}
#endif

#endif /* NDM_WIFI_RETRY_H */
