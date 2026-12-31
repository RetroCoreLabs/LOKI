/**************************************************************************
** COMPANION LINK - the ESP32-S3's Wi-Fi, set from LOKI's console         **
**                                                                        **
** NET_* messages (docs/COMPANION-LINK.md section 6.8), both ends:        **
**                                                                        **
**   RP2350 (ndm_net_cli)               ESP32 (ndm_net_srv)               **
**   NET_GET                     ->                                       **
**                               <-     NET_STATE                         **
**   NET_SCAN                    ->     listens on every channel          **
**                               <-     NET_FOUND, one per network        **
**                               <-     NET_RESULT                        **
**   NET_JOIN name, password     ->     tries it, stores it once joined   **
**                               <-     NET_RESULT                        **
**   NET_FORGET                  ->     drops the stored network          **
**                               <-     NET_RESULT                        **
**   NET_PING name or address    ->     looks it up, pings it             **
**                               <-     NET_PONG, one per ping, at once   **
**                               <-     NET_RESULT                        **
**   NET_FETCH address, file     ->     fetches it onto the SD card       **
**                               <-     NET_PROGRESS, now and then        **
**   NET_STOP                    ->     gives up (only a fetch)           **
**                               <-     NET_RESULT                        **
**                                                                        **
** One request at a time; the TAG ties the answers to it. The password    **
** goes one way only: no message carries it back, and neither end keeps   **
** a copy here (the ESP's settings store does, once the network joined).  **
**                                                                        **
** Plain C11, no SDK, no ESP-IDF; tested on the PC (test_net_ctl.c).      **
** Not locked: each end is used by one task, or under its owner's lock.   **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#ifndef NDM_NET_CTL_H
#define NDM_NET_CTL_H

#include <stdint.h>
#include <stdbool.h>

#include "ndm_link_proto.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NDM_NET_SSID_MAX   32u    /* IEEE 802.11                              */
#define NDM_NET_PASS_MAX   64u    /* 8..63 characters, or 64 hex digits       */
#define NDM_NET_FOUND_MAX  24u    /* the strongest ones are kept              */
#define NDM_NET_HOST_MAX   63u    /* name or address to ping                  */
#define NDM_NET_PINGS       4u    /* echo requests per NET_PING               */
#define NDM_NET_URL_MAX   200u    /* address to fetch from, https:// only     */
#define NDM_NET_FILE_MAX  100u    /* ... and the file on the SD card          */

/* NET_RESULT status, and the reason a request ended. */
typedef enum
{
    NDM_NET_OK = 0,
    NDM_NET_BAD_DATA,       /* no name, or name or password too long          */
    NDM_NET_BUSY,           /* the ESP is still doing something else          */
    NDM_NET_FAILED,         /* radio or settings store did not do it          */
    NDM_NET_NOT_JOINED,     /* the network did not let us in; see `reason`     */
    NDM_NET_LINK_LOST,      /* the ESP restarted                              */
    NDM_NET_CANCELLED,      /* ended here                                     */
    NDM_NET_NO_HOST,        /* ping: no address known for that name           */
    /* NET_FETCH: */
    NDM_NET_NO_SERVER,      /* no connection, or its certificate is not right */
    NDM_NET_NO_FILE,        /* the server has no such file (HTTP 404)         */
    NDM_NET_REFUSED,        /* another HTTP answer; reason = its code - 300    */
    NDM_NET_BROKEN,         /* ended before the whole file was here           */
    NDM_NET_CARD            /* SD card; reason = ndm_link_err_code            */
} ndm_net_status;

typedef enum { NDM_NET_ST_OFF = 0, NDM_NET_ST_JOINING, NDM_NET_ST_UP } ndm_net_link_state;

/* NET_STATE. `ssid` is the network joined, being joined, or "". */
typedef struct
{
    uint8_t state;          /* ndm_net_link_state                             */
    uint8_t reason;         /* why the last join failed (ESP-IDF code), 0 none */
    int8_t  rssi;           /* dBm, when up                                   */
    uint8_t ip[4];          /* when up                                        */
    char    ssid[NDM_NET_SSID_MAX + 1u];
} ndm_net_state;

/* NET_FOUND */
typedef struct
{
    int8_t  rssi;
    bool    secured;        /* asks for a password                            */
    char    ssid[NDM_NET_SSID_MAX + 1u];
} ndm_net_found;

/* NET_PONG: how one ping went. */
typedef struct
{
    bool     ok;            /* answered in time                               */
    uint16_t ms;            /* ... after so long; 0 = under 1 ms              */
    uint8_t  ip[4];         /* the address pinged                             */
} ndm_net_pong;

/* ---- RP2350 end ----------------------------------------------------------- */
typedef enum { NDM_NET_CLI_IDLE = 0, NDM_NET_CLI_RUNNING, NDM_NET_CLI_ENDED } ndm_net_cli_state;

typedef struct
{
    ndm_net_cli_state state;
    uint8_t           status;   /* ndm_net_status, valid when ENDED           */
    uint8_t           reason;   /* with NOT_JOINED: the ESP-IDF code          */
    uint8_t           tag;
    uint8_t           type;     /* the request                                */
    bool              due;      /* still to be sent                           */
    uint8_t           req[1u + NDM_NET_URL_MAX + NDM_NET_FILE_MAX];
    uint16_t          req_len;
    ndm_net_state     net;      /* from the last NET_STATE                    */
    ndm_net_found     found[NDM_NET_FOUND_MAX];
    unsigned          n_found;
    ndm_net_pong      pong[NDM_NET_PINGS];
    unsigned          n_pong;   /* grows while the ping runs                  */
    uint32_t          done;     /* fetch: bytes on the card                   */
    uint32_t          total;    /* ... of so many; 0 = not known              */
    bool              stop_due;
} ndm_net_cli;

void ndm_net_cli_init(ndm_net_cli *c);

/** Start a request. @return false if one is running. */
bool ndm_net_cli_get(ndm_net_cli *c);
bool ndm_net_cli_scan(ndm_net_cli *c);
bool ndm_net_cli_forget(ndm_net_cli *c);
/** @return false also when the name is empty or either text is too long. */
bool ndm_net_cli_join(ndm_net_cli *c, const char *ssid, const char *pass);
bool ndm_net_cli_ping(ndm_net_cli *c, const char *host);
/** Fetch `url` (https://) into `file` on the SD card. The file appears under
 *  its name only when all of it has arrived. */
bool ndm_net_cli_fetch(ndm_net_cli *c, const char *url, const char *file);

/** Ask the ESP to give up the running fetch; its NET_RESULT still comes. */
void ndm_net_cli_stop(ndm_net_cli *c);

/** Stop waiting; a late answer is ignored. */
void ndm_net_cli_cancel(ndm_net_cli *c);

void ndm_net_cli_fill(ndm_net_cli *c, ndm_link_payload *p);
bool ndm_net_cli_handle(ndm_net_cli *c, const ndm_link_msg *m);
void ndm_net_cli_peer_reset(ndm_net_cli *c);

/* ---- ESP32 end ------------------------------------------------------------ */
typedef struct
{
    void (*state)(void *ctx, ndm_net_state *out);
    /* These start the work and return at once; the sketch calls
     * ndm_net_srv_end() when it is over. false = could not start. */
    bool (*scan)(void *ctx);
    bool (*join)(void *ctx, const char *ssid, const char *pass);
    bool (*ping)(void *ctx, const char *host);
    /* Done when it returns. */
    bool (*forget)(void *ctx);
    /* Starts like the ones above. @return NDM_NET_OK, or why not. */
    uint8_t (*fetch)(void *ctx, const char *url, const char *file);
    void (*stop)(void *ctx);        /* the fetch: end it soon                 */
} ndm_net_ops;

typedef struct
{
    const ndm_net_ops *ops;
    void              *ctx;
    bool               working;     /* scan, join, ping or fetch in the sketch */
    bool               wanted;      /* ... and the RP2350 waits for it        */
    uint8_t            tag;
    bool               state_due;
    uint8_t            state_tag;
    bool               refuse_due;  /* a request that came while busy or bad  */
    uint8_t            refuse_tag;
    uint8_t            refuse_status;
    bool               result_due;
    uint8_t            result[2];   /* status, reason                         */
    ndm_net_found      found[NDM_NET_FOUND_MAX];
    unsigned           n_found, n_sent;
    ndm_net_pong       pong[NDM_NET_PINGS];
    unsigned           n_pong, n_pong_sent;
    bool               fetching;    /* what is working is a fetch             */
    bool               progress_due;
    uint32_t           done, total;
} ndm_net_srv;

void ndm_net_srv_init(ndm_net_srv *s, const ndm_net_ops *ops, void *ctx);

/** One network the scan saw. The same name twice (several access points) is
 *  listed once with its strongest signal; the list is kept strongest first. */
void ndm_net_srv_found(ndm_net_srv *s, const char *ssid, int rssi, bool secured);

/** One ping of the running NET_PING is over; goes out at once. */
void ndm_net_srv_pong(ndm_net_srv *s, const uint8_t ip[4], bool ok, uint32_t ms);

/** How far the fetch is; total 0 = not known. Only the newest is sent. */
void ndm_net_srv_progress(ndm_net_srv *s, uint32_t done, uint32_t total);

/** The scan, the join, the ping or the fetch is over. */
void ndm_net_srv_end(ndm_net_srv *s, uint8_t status, uint8_t reason);

void ndm_net_srv_fill(ndm_net_srv *s, ndm_link_payload *p);
bool ndm_net_srv_handle(ndm_net_srv *s, const ndm_link_msg *m);
void ndm_net_srv_peer_reset(ndm_net_srv *s);

#ifdef __cplusplus
}
#endif

#endif /* NDM_NET_CTL_H */
