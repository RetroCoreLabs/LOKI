/**************************************************************************
** COMPANION LINK - the RP2350's character port table. See                **
** ndm_char_ports.h.                                                      **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <stdio.h>
#include <string.h>

#include "pico/stdlib.h"
#include "pico/stdio/driver.h"
#include "pico/sync.h"

#include "ndm_char_ports.h"

#if NDM_ENABLE_BUSSIM
#include "nd_terminal_backend.h"
#include "nd_devices.h"           /* which lines carry a terminal */
#endif

/* ====================================================================== *
 *  Terminal lines: straight onto nd_terminal_backend's per-line rings    *
 * ====================================================================== */
#if NDM_ENABLE_BUSSIM
static uint8_t s_term_port[NDM_TERM_LINES];

static bool term_rx_put(void *ctx, uint8_t line, uint8_t b)
{
    (void)ctx;
    return nd_terminal_backend_rx_push(line, b);
}

static uint16_t term_rx_level(void *ctx, uint8_t line)
{
    (void)ctx;
    return nd_terminal_backend_rx_level(line);
}

static uint16_t term_tx_get(void *ctx, uint8_t line, uint8_t *buf, uint16_t max)
{
    (void)ctx;
    return nd_terminal_backend_tx_get(line, buf, max);
}

static void term_owner(void *ctx, uint8_t line, bool to_link)
{
    (void)ctx;
    nd_terminal_backend_set_link(line, to_link);
}

static const ndm_char_ops s_term_ops = {
    term_rx_put, term_rx_level, term_tx_get, term_owner,
    NULL   /* BREAK: the terminal core has no BREAK input yet */
};
#endif

uint8_t ndm_char_ports_terminal(uint8_t channel)
{
#if NDM_ENABLE_BUSSIM
    if (channel < NDM_TERM_LINES)
        return s_term_port[channel];
#else
    (void)channel;
#endif
    return 0u;
}

/* ====================================================================== *
 *  LOKI console: a second stdio channel beside USB                       *
 * ====================================================================== */
static uint8_t  s_con_tx[NDM_CON_TX_DEPTH];
static uint32_t s_con_tx_head, s_con_tx_count;     /* under s_con_cs              */
static uint8_t  s_con_rx[NDM_CON_RX_DEPTH];
static uint32_t s_con_rx_head, s_con_rx_count;     /* under s_con_cs              */
static volatile bool s_con_open;                   /* a network session has it    */
static uint32_t s_con_dropped;
static critical_section_t s_con_cs;                /* printf may run on any task   */

/* stdio: called by printf/putchar from any task. Never blocks. */
static void con_out_chars(const char *buf, int len)
{
    int i;

    if (!s_con_open)
        return;
    critical_section_enter_blocking(&s_con_cs);
    for (i = 0; i < len; i++)
    {
        if (s_con_tx_count >= NDM_CON_TX_DEPTH)
        {
            s_con_dropped++;
            continue;
        }
        s_con_tx[(s_con_tx_head + s_con_tx_count) % NDM_CON_TX_DEPTH] = (uint8_t)buf[i];
        s_con_tx_count++;
    }
    critical_section_exit(&s_con_cs);
}

/* stdio: getchar_timeout_us() polls this beside USB. */
static int con_in_chars(char *buf, int len)
{
    int n = 0;

    critical_section_enter_blocking(&s_con_cs);
    while (n < len && s_con_rx_count > 0u)
    {
        buf[n++] = (char)s_con_rx[s_con_rx_head];
        s_con_rx_head = (s_con_rx_head + 1u) % NDM_CON_RX_DEPTH;
        s_con_rx_count--;
    }
    critical_section_exit(&s_con_cs);
    return (n > 0) ? n : PICO_ERROR_NO_DATA;
}

static stdio_driver_t s_con_stdio = {
    .out_chars = con_out_chars,
    .out_flush = NULL,
    .in_chars  = con_in_chars,
#if PICO_STDIO_ENABLE_CRLF_SUPPORT
    .crlf_enabled = PICO_STDIO_DEFAULT_CRLF,
#endif
};

static bool con_rx_put(void *ctx, uint8_t line, uint8_t b)
{
    bool ok = false;
    (void)ctx; (void)line;
    critical_section_enter_blocking(&s_con_cs);
    if (s_con_rx_count < NDM_CON_RX_DEPTH)
    {
        s_con_rx[(s_con_rx_head + s_con_rx_count) % NDM_CON_RX_DEPTH] = b;
        s_con_rx_count++;
        ok = true;
    }
    critical_section_exit(&s_con_cs);
    return ok;
}

static uint16_t con_rx_level(void *ctx, uint8_t line)
{
    uint16_t n;
    (void)ctx; (void)line;
    critical_section_enter_blocking(&s_con_cs);
    n = (uint16_t)s_con_rx_count;
    critical_section_exit(&s_con_cs);
    return n;
}

static uint16_t con_tx_get(void *ctx, uint8_t line, uint8_t *buf, uint16_t max)
{
    uint16_t n = 0u;
    (void)ctx; (void)line;
    critical_section_enter_blocking(&s_con_cs);
    while (n < max && s_con_tx_count > 0u)
    {
        buf[n++] = s_con_tx[s_con_tx_head];
        s_con_tx_head = (s_con_tx_head + 1u) % NDM_CON_TX_DEPTH;
        s_con_tx_count--;
    }
    critical_section_exit(&s_con_cs);
    return n;
}

static void con_owner(void *ctx, uint8_t line, bool to_link)
{
    (void)ctx; (void)line;
    critical_section_enter_blocking(&s_con_cs);
    s_con_tx_head  = 0u;
    s_con_tx_count = 0u;
    s_con_open     = to_link;
    critical_section_exit(&s_con_cs);
    if (to_link)
        printf("\r\n-- LOKI console: a network session joined --\r\n");
}

static const ndm_char_ops s_con_ops = {
    con_rx_put, con_rx_level, con_tx_get, con_owner, NULL
};

uint32_t ndm_char_ports_console_dropped(void)
{
    return s_con_dropped;
}

/* ====================================================================== */

void ndm_char_ports_init(ndm_char_link *l)
{
    ndm_char_port_cfg c;

    ndm_char_init(l);

#if NDM_ENABLE_BUSSIM
    {
        uint8_t i;
        for (i = 0u; i < NDM_TERM_LINES; i++)
        {
            /* Only the lines the configuration put a terminal on. */
            int tw = nd_devices_term_tw(i);
            if (tw < 0)
                continue;
            memset(&c, 0, sizeof(c));
            c.cls       = NDM_CHAR_CLASS_TERMINAL;
            c.unit      = (uint8_t)tw;                /* thumbwheel */
            c.line      = i;
            c.caps      = NDM_CHAR_CAP_INPUT | NDM_CHAR_CAP_OUTPUT;
            c.rx_window = ND_TERM_RX_DEPTH;
            c.iox_base  = nd_devices_term_iox(i);
            snprintf(c.name, sizeof(c.name), "TERM %u", (unsigned)(i + 1u));
            c.ops       = &s_term_ops;
            s_term_port[i] = ndm_char_add_port(l, &c);
        }
    }
#endif

    critical_section_init(&s_con_cs);
    memset(&c, 0, sizeof(c));
    c.cls       = NDM_CHAR_CLASS_LOKI_CONSOLE;
    c.caps      = NDM_CHAR_CAP_INPUT | NDM_CHAR_CAP_OUTPUT;
    c.rx_window = NDM_CON_RX_DEPTH;
    strcpy(c.name, "LOKI CONSOLE");
    c.ops       = &s_con_ops;
    (void)ndm_char_add_port(l, &c);
    stdio_set_driver_enabled(&s_con_stdio, true);
}
