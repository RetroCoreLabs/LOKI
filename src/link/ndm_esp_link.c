/**************************************************************************
** COMPANION LINK - the ESP32's message layer. See ndm_esp_link.h.        **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <string.h>

#include "ndm_esp_link.h"

void ndm_el_init(ndm_esp_link *l, uint8_t session, const char *build, ndm_char_client *cc)
{
    memset(l, 0, sizeof(*l));
    ndm_link_arq_init(&l->arq, session);
    l->cc        = cc;
    l->our_build = (build != NULL) ? build : "";
    l->hello_due = true;
}

bool ndm_el_add_route(ndm_esp_link *l, ndm_hdlc_route *r)
{
    if (l->n_routes >= NDM_EL_MAX_ROUTES)
        return false;
    l->route[l->n_routes++] = r;
    return true;
}

void ndm_el_set_fw(ndm_esp_link *l, ndm_fw_rx *fw)
{
    l->fw = fw;
}

void ndm_el_set_net(ndm_esp_link *l, ndm_net_srv *net)
{
    l->net = net;
}

void ndm_el_set_cfg(ndm_esp_link *l, ndm_espcfg_srv *cfg)
{
    l->cfg = cfg;
}

bool ndm_el_cfg_told(const ndm_esp_link *l)
{
    /* tx_count: frames the RP2350 has not acknowledged yet */
    return l->cfg == NULL || !l->up || (ndm_espcfg_srv_idle(l->cfg) && l->arq.tx_count == 0u);
}

void ndm_el_set_file(ndm_esp_link *l, ndm_file_cli *file)
{
    l->file = file;
}

bool ndm_el_fw_restart_ready(const ndm_esp_link *l)
{
    /* tx_count: frames the RP2350 has not acknowledged yet */
    return l->fw != NULL && ndm_fw_rx_restart_ready(l->fw) && l->arq.tx_count == 0u;
}

/* Put HELLO / PONG, then (once up) terminal bytes, then HDLC pieces. */
static void fill(ndm_esp_link *l, ndm_link_payload *p)
{
    unsigned i;

    if (l->hello_due)
    {
        uint8_t h[6u + 39u];
        size_t  b = strlen(l->our_build);
        if (b > 39u)
            b = 39u;
        h[0] = NDM_LINK_VERSION_MAJOR(NDM_LINK_VERSION);
        h[1] = (uint8_t)(NDM_LINK_VERSION & 0x0Fu);
        h[2] = NDM_LINK_ROLE_ESP32;
        h[3] = 0u;
        h[4] = (uint8_t)(NDM_LINK_MAX_PAYLOAD & 0xFFu);
        h[5] = (uint8_t)(NDM_LINK_MAX_PAYLOAD >> 8);
        memcpy(&h[6], l->our_build, b);
        if (ndm_link_msg_put(p, NDM_LINK_MSG_HELLO, 0u, h, (uint16_t)(6u + b)))
            l->hello_due = false;
    }
    if (l->pong_due && ndm_link_msg_put(p, NDM_LINK_MSG_PONG, l->pong_tag, l->pong, 4u))
        l->pong_due = false;
    if (!l->up)
        return;                            /* nothing else until the RP2350 said HELLO */
    if (l->cc != NULL)
        ndm_cc_fill(l->cc, p);
    for (i = 0u; i < l->n_routes; i++)
        ndm_hr_fill(l->route[i], p);
    if (l->fw != NULL)
        ndm_fw_rx_fill(l->fw, p);
    if (l->net != NULL)
        ndm_net_srv_fill(l->net, p);
    if (l->cfg != NULL)
        ndm_espcfg_srv_fill(l->cfg, p);
    if (l->file != NULL)                   /* last: it takes all the room that is left */
        ndm_file_cli_fill(l->file, p);
}

bool ndm_el_wants_exchange(ndm_esp_link *l)
{
    if (ndm_link_arq_can_queue(&l->arq))
    {
        static ndm_link_payload p;         /* one task: see the header */
        ndm_link_payload_clear(&p);
        fill(l, &p);
        if (p.len > 0u)
            (void)ndm_link_arq_queue(&l->arq, p.buf, p.len);
    }
    return ndm_link_arq_wants_exchange(&l->arq);
}

void ndm_el_prepare(ndm_esp_link *l, uint8_t *out)
{
    (void)ndm_el_wants_exchange(l);        /* queue whatever is waiting */
    ndm_link_arq_prepare(&l->arq, out);
}

static void peer_reset(ndm_esp_link *l)
{
    unsigned i;
    l->up        = false;
    l->hello_due = true;                   /* the frame layer dropped the old one */
    l->pong_due  = false;
    if (!l->paired)
    {
        l->paired = true;                  /* first RP2350 session: not a restart */
        return;
    }
    l->peer_resets++;
    if (l->cc != NULL)
        ndm_cc_peer_reset(l->cc);
    for (i = 0u; i < l->n_routes; i++)
        ndm_hr_peer_reset(l->route[i]);
    if (l->fw != NULL)
        ndm_fw_rx_peer_reset(l->fw);
    if (l->net != NULL)
        ndm_net_srv_peer_reset(l->net);
    if (l->cfg != NULL)
        ndm_espcfg_srv_peer_reset(l->cfg);
    if (l->file != NULL)
        ndm_file_cli_peer_reset(l->file);
}

static void dispatch(ndm_esp_link *l, const ndm_link_msg *m)
{
    unsigned i;
    switch (m->type)
    {
    case NDM_LINK_MSG_HELLO:
        if (m->len >= 6u && m->data[0] == NDM_LINK_VERSION_MAJOR(NDM_LINK_VERSION))
        {
            uint16_t n = (uint16_t)(m->len - 6u);
            if (n > sizeof(l->peer_build) - 1u)
                n = (uint16_t)(sizeof(l->peer_build) - 1u);
            memcpy(l->peer_build, &m->data[6], n);
            l->peer_build[n] = '\0';
            l->up = true;
        }
        else
            l->up = false;                 /* another major version: say nothing more */
        return;
    case NDM_LINK_MSG_PING:
        if (m->len == 4u)
        {
            memcpy(l->pong, m->data, 4u);
            l->pong_tag = m->tag;
            l->pong_due = true;
        }
        return;
    case NDM_LINK_MSG_PONG:
    case NDM_LINK_MSG_BUS_MASTER_CLEAR:
        return;                            /* nothing to do on the ESP yet */
    default:
        break;
    }
    if (!l->up)
    {
        l->unknown_msgs++;                 /* traffic before HELLO: not expected */
        return;
    }
    if (l->cc != NULL && ndm_cc_handle(l->cc, m))
        return;
    for (i = 0u; i < l->n_routes; i++)
        if (ndm_hr_handle(l->route[i], m))
            return;
    if (l->fw != NULL && ndm_fw_rx_handle(l->fw, m))
        return;
    if (l->net != NULL && ndm_net_srv_handle(l->net, m))
        return;
    if (l->cfg != NULL && ndm_espcfg_srv_handle(l->cfg, m))
        return;
    if (l->file != NULL && ndm_file_cli_handle(l->file, m))
        return;
    l->unknown_msgs++;
}

void ndm_el_receive(ndm_esp_link *l, const uint8_t *in)
{
    const uint8_t *pl = NULL;
    uint16_t len = 0u, off = 0u;
    ndm_link_msg m;
    unsigned r = ndm_link_arq_receive(&l->arq, in, &pl, &len);

    if (r & NDM_LINK_RX_BAD)
        l->frames_bad++;
    if (r & NDM_LINK_RX_PEER_RESET)
        peer_reset(l);
    if (r & NDM_LINK_RX_DATA)
    {
        l->frames_in++;
        while (ndm_link_msg_next(pl, len, &off, &m))
            dispatch(l, &m);
    }
}
