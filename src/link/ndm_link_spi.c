/**************************************************************************
** COMPANION LINK - RP2350 SPI0 master (stub)                            **
**                                                                        **
** Pins (src/hal/rp2350-card/nd_bus_pins.h, "Companion link"):            **
**   GPIO0 REQ  out  1 = we want a transfer        (board pull-down R21)  **
**   GPIO1 RDY  in   1 = ESP has a transaction armed (pull-down R22)      **
**   GPIO2 ESP_RESET_n  drive LOW to reset, release (input) to run        **
**   GPIO4 MISO, GPIO6 SCK, GPIO7 MOSI = SPI0;  GPIO5 CSn = plain GPIO    **
**                                                                        **
** The rule that matters (docs/COMPANION-LINK.md sec 3): clock a frame    **
** ONLY while RDY is 1, and after each frame see RDY go back to 0 before  **
** looking at it again. The ESP-IDF slave must have its transaction       **
** queued before the first clock; RDY says it has.                        **
**                                                                        **
** DMA: two channels, claimed at start. TX streams the frame into the   **
** PL022 FIFO paced by its TX DREQ, RX streams the incoming frame out     **
** paced by its RX DREQ. RX finishes last (every byte sent is also a byte **
** received), so its completion interrupt (DMA_IRQ_1, shared handler)     **
** marks the end of the frame; the link task sleeps on a semaphore        **
** meanwhile instead of spinning ~410 us per 512-byte frame at 10 MHz.    **
**                                                                        **
** STUB - what is NOT here yet:                                            **
**   - media messages (handed to the rx handler; none is installed yet,   **
**     so requests get ERROR "unknown type")                              **
**   - hardware CRC (DMA sniffer) - software CRC until both ends work     **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/

#include <string.h>
#include <time.h>

#include "pico/stdlib.h"
#include "pico/rand.h"
#include "hardware/spi.h"
#include "hardware/gpio.h"
#include "hardware/irq.h"
#include "hardware/dma.h"
#include "hardware/sync.h"

#include "FreeRTOS.h"
#include "task.h"
#include "semphr.h"

#include "nd_bus_pins.h"
#include "ndm_build_info.h"
#include "timekeep.h"
#include "ndm_link_proto.h"
#include "ndm_link_spi.h"
#include "ndm_link_char.h"
#include "ndm_char_ports.h"
#include "ndm_file_fat.h"
#if NDM_ENABLE_BUSSIM
#include "nd_terminal_backend.h"  /* console hook: USB `connect` vs network sessions */
#endif

#if NDM_ENABLE_BUSSIM
#include "nd_master_clear.h"
#endif

#if NDB_LINK_SPI_INDEX != 0
#error "the companion link is wired to SPI0 (GPIO4-7)"
#endif
#define LINK_SPI            spi0

#define LINK_TASK_STACK     2048
#define LINK_TASK_PRIO      (tskIDLE_PRIORITY + 2)
#define LINK_CORE0_MASK     (1u << 0)
#define LINK_IDLE_WAIT_MS   20u          /* wake at least this often (keep-alive)  */
#define LINK_PEER_BUILD_MAX 39u
#define LINK_DMA_IRQ        DMA_IRQ_1    /* DMA_IRQ_0 left free for the bus side */
#define LINK_DMA_TIMEOUT_MS 10u          /* a 512-byte frame needs 0.41 ms at 10 MHz */

/* ---- state ---------------------------------------------------------------- *
 * s_arq and the frame buffers belong to the link task alone. s_out (messages
 * waiting for the next data frame) is shared with ndm_link_send() callers and
 * guarded by s_lock. */
static ndm_link_arq      s_arq;
static ndm_link_payload  s_out;
static SemaphoreHandle_t s_lock;
static TaskHandle_t      s_task;
static ndm_link_rx_handler s_rx_handler;
static ndm_char_link       s_char;     /* character ports; under s_lock */
static ndm_fw_tx           s_fw;       /* new firmware for the ESP; under s_lock */
#if NDM_ENABLE_BUSSIM && NDM_ENABLE_FAT
#define LINK_HDLC 1                    /* the HDLC controllers are built in (nd_devices.c) */
static ndm_link_hdlc       s_hdlc;     /* HDLC frames; under s_lock */
#else
#define LINK_HDLC 0
#endif
static ndm_net_cli         s_net;      /* the ESP's Wi-Fi settings; under s_lock */
static ndm_espcfg_cli         s_cfg;      /* ... and its other settings; under s_lock */

static uint8_t s_tx_frame[NDM_LINK_FRAME_SIZE] __attribute__((aligned(4)));
static uint8_t s_rx_frame[NDM_LINK_FRAME_SIZE] __attribute__((aligned(4)));

static int               s_dma_tx = -1;
static int               s_dma_rx = -1;
static SemaphoreHandle_t s_dma_done;    /* given by the RX channel's completion IRQ */

static volatile bool s_up;
static ndm_link_status s_status;          /* counters outside s_arq.stats */
static TickType_t s_last_tx_tick;

/* ---- RDY interrupt: wake the link task ------------------------------------ *
 * A RAW handler for one pin, so it coexists with anyone else's GPIO handler.
 * Note: the BMCL~ and BERROR~ edge latches (nd_master_clear, nd_bus_gpio)
 * read the raw INTR register without enabling an interrupt; enabling ours
 * on GPIO1 does not touch their bits. */
static void link_rdy_isr(void)
{
    if (gpio_get_irq_event_mask(NDB_PIN_LINK_RDY) & GPIO_IRQ_EDGE_RISE)
    {
        BaseType_t woken = pdFALSE;

        gpio_acknowledge_irq(NDB_PIN_LINK_RDY, GPIO_IRQ_EDGE_RISE);
        if (s_task != NULL)
        {
            vTaskNotifyGiveFromISR(s_task, &woken);
        }
        portYIELD_FROM_ISR(woken);
    }
}

/* ---- DMA completion: the RX channel has stored the last byte -------------- *
 * Shared handler on DMA_IRQ_1: it only looks at, and acknowledges, our own
 * RX channel's bit, so other users of the same IRQ line are unaffected. */
static void link_dma_isr(void)
{
    if (s_dma_rx >= 0 && dma_channel_get_irq1_status((uint)s_dma_rx))
    {
        BaseType_t woken = pdFALSE;

        dma_channel_acknowledge_irq1((uint)s_dma_rx);
        xSemaphoreGiveFromISR(s_dma_done, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

static void link_dma_setup(void)
{
    dma_channel_config c;

    s_dma_tx = dma_claim_unused_channel(true);
    s_dma_rx = dma_claim_unused_channel(true);

    /* TX: memory (incrementing) -> SPI0 data register, paced by its TX DREQ. */
    c = dma_channel_get_default_config((uint)s_dma_tx);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_read_increment(&c, true);
    channel_config_set_write_increment(&c, false);
    channel_config_set_dreq(&c, spi_get_dreq(LINK_SPI, true));
    dma_channel_configure((uint)s_dma_tx, &c, &spi_get_hw(LINK_SPI)->dr,
                          s_tx_frame, NDM_LINK_FRAME_SIZE, false);

    /* RX: SPI0 data register -> memory (incrementing), paced by its RX DREQ. */
    c = dma_channel_get_default_config((uint)s_dma_rx);
    channel_config_set_transfer_data_size(&c, DMA_SIZE_8);
    channel_config_set_read_increment(&c, false);
    channel_config_set_write_increment(&c, true);
    channel_config_set_dreq(&c, spi_get_dreq(LINK_SPI, false));
    dma_channel_configure((uint)s_dma_rx, &c, s_rx_frame,
                          &spi_get_hw(LINK_SPI)->dr, NDM_LINK_FRAME_SIZE, false);

    s_dma_done = xSemaphoreCreateBinary();
    dma_channel_set_irq1_enabled((uint)s_dma_rx, true);
    irq_add_shared_handler(LINK_DMA_IRQ, link_dma_isr, PICO_SHARED_IRQ_HANDLER_DEFAULT_ORDER_PRIORITY);
    irq_set_enabled(LINK_DMA_IRQ, true);
}

/* Clock one frame out of s_tx_frame and into s_rx_frame by DMA.
 * @return false on a DMA timeout (both channels aborted, frame discarded). */
static bool link_dma_transfer(void)
{
    /* Nothing stale in the RX FIFO, no completion left over. */
    while (spi_is_readable(LINK_SPI))
    {
        (void)spi_get_hw(LINK_SPI)->dr;
    }
    (void)xSemaphoreTake(s_dma_done, 0);

    dma_channel_set_read_addr((uint)s_dma_tx, s_tx_frame, false);
    dma_channel_set_trans_count((uint)s_dma_tx, NDM_LINK_FRAME_SIZE, false);
    dma_channel_set_write_addr((uint)s_dma_rx, s_rx_frame, false);
    dma_channel_set_trans_count((uint)s_dma_rx, NDM_LINK_FRAME_SIZE, false);

    /* Start RX and TX in the same cycle. */
    dma_start_channel_mask((1u << (uint)s_dma_rx) | (1u << (uint)s_dma_tx));

    if (xSemaphoreTake(s_dma_done, pdMS_TO_TICKS(LINK_DMA_TIMEOUT_MS)) != pdTRUE)
    {
        dma_channel_abort((uint)s_dma_tx);
        dma_channel_abort((uint)s_dma_rx);
        dma_channel_acknowledge_irq1((uint)s_dma_rx);
        s_status.dma_timeouts++;
        return false;
    }
    return true;
}

/* ---- helpers --------------------------------------------------------------- */

static void put_u32le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint32_t get_u32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void queue_hello(void)
{
    uint8_t hello[6 + sizeof(NDM_VERSION_STR " " NDM_GIT_REV)];
    const char build[] = NDM_VERSION_STR " " NDM_GIT_REV;
    uint16_t build_len = (uint16_t)(sizeof(build) - 1u);

    hello[0] = NDM_LINK_VERSION_MAJOR(NDM_LINK_VERSION);
    hello[1] = (uint8_t)(NDM_LINK_VERSION & 0x0Fu);
    hello[2] = NDM_LINK_ROLE_RP2350;
    hello[3] = 0u;
    hello[4] = (uint8_t)(NDM_LINK_MAX_PAYLOAD & 0xFFu);
    hello[5] = (uint8_t)(NDM_LINK_MAX_PAYLOAD >> 8);
    if (build_len > NDM_LINK_MSG_MAX_DATA - 6u)
    {
        build_len = NDM_LINK_MSG_MAX_DATA - 6u;
    }
    memcpy(&hello[6], build, build_len);
    ndm_link_send(NDM_LINK_MSG_HELLO, 0, hello, (uint16_t)(6u + build_len));
}

/* Move waiting messages into the ARQ as the next data frame, add a PING if
 * the link has been quiet, and set REQ to "this end wants an exchange". */
static void refill_and_set_req(void)
{
    if (ndm_link_arq_can_queue(&s_arq))
    {
        if (s_out.len == 0u && s_up
            && (xTaskGetTickCount() - s_last_tx_tick) >= pdMS_TO_TICKS(NDM_LINK_KEEPALIVE_MS))
        {
            uint8_t cookie[4];

            put_u32le(cookie, (uint32_t)xTaskGetTickCount());
            ndm_link_send(NDM_LINK_MSG_PING, 0, cookie, 4);
        }
        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE)
        {
            /* Character traffic first (typing echo must not wait behind a
             * bulk transfer), only once the ESP has said HELLO. */
            if (s_up)
            {
                ndm_char_fill(&s_char, &s_out);
                ndm_fw_tx_fill(&s_fw, &s_out);
                ndm_net_cli_fill(&s_net, &s_out);
                ndm_espcfg_cli_fill(&s_cfg, &s_out);
#if LINK_HDLC
                ndm_link_hdlc_fill(&s_hdlc, &s_out);
#endif
                ndm_file_fat_fill(&s_out);  /* last: takes the room that is left */
            }
            if (s_out.len > 0u && ndm_link_arq_queue(&s_arq, s_out.buf, s_out.len))
            {
                ndm_link_payload_clear(&s_out);
                s_last_tx_tick = xTaskGetTickCount();
            }
            xSemaphoreGive(s_lock);
        }
    }
    gpio_put(NDB_PIN_LINK_REQ, ndm_link_arq_wants_exchange(&s_arq) ? 1 : 0);
}

/* ---- messages the link handles itself ------------------------------------- */

static void handle_clock_set(const ndm_link_msg *m)
{
    int64_t secs = 0;
    time_t t;
    struct tm tm;
    unsigned i;

    if (m->len < 9u)
    {
        if (m->tag != 0u)
        {
            uint8_t code = NDM_LINK_ERR_BAD_DATA;
            ndm_link_send(NDM_LINK_MSG_ERROR, m->tag, &code, 1);
        }
        return;
    }
    for (i = 0u; i < 8u; i++)
    {
        secs |= (int64_t)m->data[i] << (8u * i);
    }
    t = (time_t)secs;
    if (gmtime_r(&t, &tm) == NULL
        || !tk_set_calendar(tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday,
                            tm.tm_hour, tm.tm_min, tm.tm_sec))
    {
        uint8_t code = NDM_LINK_ERR_FAILED;
        ndm_link_send(NDM_LINK_MSG_ERROR, m->tag, &code, 1);
    }
}

static void dispatch(const uint8_t *payload, uint16_t len)
{
    uint16_t off = 0u;
    ndm_link_msg m;

    while (ndm_link_msg_next(payload, len, &off, &m))
    {
        switch (m.type)
        {
        case NDM_LINK_MSG_HELLO:
            if (m.len >= 6u && m.data[0] == NDM_LINK_VERSION_MAJOR(NDM_LINK_VERSION))
            {
                uint16_t n = (uint16_t)(m.len - 6u);

                if (n > LINK_PEER_BUILD_MAX)
                {
                    n = LINK_PEER_BUILD_MAX;
                }
                memcpy(s_status.peer_build, &m.data[6], n);
                s_status.peer_build[n] = '\0';
                s_status.peer_minor = m.data[1];
                s_up = true;
            }
            else
            {
                s_up = false;   /* other major version: stay down, say nothing more */
            }
            break;

        case NDM_LINK_MSG_PING:
            ndm_link_send(NDM_LINK_MSG_PONG, m.tag, m.data, m.len);
            break;

        case NDM_LINK_MSG_PONG:
        case NDM_LINK_MSG_ERROR:
            break;              /* TODO: match against outstanding requests */

        case NDM_LINK_MSG_CLOCK_SET:
            handle_clock_set(&m);
            break;

        default:
            if ((m.type & 0xF0u) == 0x40u)
            {
                /* CHAR_*: character ports (ndm_link_char.c) */
                if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE)
                {
                    (void)ndm_char_handle(&s_char, &m);
                    xSemaphoreGive(s_lock);
                }
            }
#if LINK_HDLC
            else if ((m.type & 0xF0u) == 0x50u)
            {
                /* HDLC_*: frames, credit, line up or down (ndm_link_hdlc.c) */
                if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE)
                {
                    (void)ndm_link_hdlc_handle(&s_hdlc, &m);
                    xSemaphoreGive(s_lock);
                }
            }
#endif
            else if ((m.type & 0xF0u) == 0x90u)
            {
                /* FW_*: the ESP asks for a piece of its new firmware, or
                 * says how it ended (ndm_fw_update.c) */
                if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE)
                {
                    (void)ndm_fw_tx_handle(&s_fw, &m);
                    xSemaphoreGive(s_lock);
                }
            }
            else if ((m.type & 0xF0u) == 0xA0u)
            {
                /* NET_*: the ESP's Wi-Fi state and answers (ndm_net_ctl.c) */
                if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE)
                {
                    (void)ndm_net_cli_handle(&s_net, &m);
                    xSemaphoreGive(s_lock);
                }
            }
            else if ((m.type & 0xF0u) == 0xB0u)
            {
                /* CFG_*: the answer to a settings command (ndm_espcfg.c) */
                if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE)
                {
                    (void)ndm_espcfg_cli_handle(&s_cfg, &m);
                    xSemaphoreGive(s_lock);
                }
            }
            else if ((m.type & 0xF0u) == 0x70u)
            {
                /* FILE_*: files on the SD card; the work itself is done by a
                 * task of the lowest priority (ndm_file_fat.c) */
                if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE)
                {
                    ndm_file_fat_handle(&m);
                    xSemaphoreGive(s_lock);
                }
            }
            else if (s_rx_handler != NULL)
            {
                s_rx_handler(&m);
            }
            else if (m.tag != 0u)
            {
                uint8_t code = NDM_LINK_ERR_UNKNOWN_TYPE;
                ndm_link_send(NDM_LINK_MSG_ERROR, m.tag, &code, 1);
            }
            break;
        }
    }
}

#if NDM_ENABLE_BUSSIM
/* The USB console's `connect n` / Ctrl-\ (console task, core 0): the line it
 * leaves goes back to free, the line it takes is taken from a network
 * session if one has it (that session gets CHAR_CLOSE, reason console). */
static void link_console_hook(int prev, int next)
{
    if (xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return;
    if (prev >= 0)
        ndm_char_console_release(&s_char, ndm_char_ports_terminal((uint8_t)prev));
    if (next >= 0)
        (void)ndm_char_console_take(&s_char, ndm_char_ports_terminal((uint8_t)next), true);
    xSemaphoreGive(s_lock);
    if (s_task != NULL)
        xTaskNotifyGive(s_task);   /* send the CHAR_CLOSE soon */
}
#endif

/* ---- one exchange: a frame out and a frame in, full duplex ---------------- */

static void exchange(void)
{
    const uint8_t *payload = NULL;
    uint16_t len = 0u;
    unsigned r;
    bool ok;

    ndm_link_arq_prepare(&s_arq, s_tx_frame);

    gpio_put(NDB_PIN_LINK_CSN, 0);
    busy_wait_us_32(NDM_LINK_CS_SETUP_US);
    ok = link_dma_transfer();
    busy_wait_us_32(NDM_LINK_CS_HOLD_US);
    gpio_put(NDB_PIN_LINK_CSN, 1);

    if (!ok)
    {
        /* The frame we prepared counts as sent and lost: the go-back rule
         * sends it again. Nothing usable was received. */
        return;
    }

    r = ndm_link_arq_receive(&s_arq, s_rx_frame, &payload, &len);
    if (r & NDM_LINK_RX_PEER_RESET)
    {
        /* The ESP (re)booted: everything queued is gone, start with HELLO. */
        s_up = false;
        if (xSemaphoreTake(s_lock, portMAX_DELAY) == pdTRUE)
        {
            ndm_char_peer_reset(&s_char);   /* its sessions are gone */
            ndm_fw_tx_peer_reset(&s_fw);
#if LINK_HDLC
            ndm_link_hdlc_peer_reset(&s_hdlc);
#endif
            ndm_net_cli_peer_reset(&s_net);
            ndm_espcfg_cli_peer_reset(&s_cfg);
            ndm_file_fat_peer_reset();
            ndm_link_payload_clear(&s_out);
            xSemaphoreGive(s_lock);
        }
        queue_hello();
    }
    if (r & NDM_LINK_RX_DATA)
    {
        dispatch(payload, len);
    }
}

/* RDY must go low once the ESP's transaction has ended (post_trans_cb). */
static bool wait_rdy_low(void)
{
    absolute_time_t until = make_timeout_time_us(NDM_LINK_RDY_LOW_TIMEOUT_US);

    while (gpio_get(NDB_PIN_LINK_RDY))
    {
        if (time_reached(until))
        {
            return false;
        }
        tight_loop_contents();
    }
    return true;
}

static void link_wake(void)
{
    if (s_task != NULL)
        xTaskNotifyGive(s_task);
}

static void link_task(void *arg)
{
    (void)arg;

    queue_hello();
    for (;;)
    {
        refill_and_set_req();
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(LINK_IDLE_WAIT_MS));

        /* Clock frames for as long as the ESP keeps a transaction armed. */
        while (gpio_get(NDB_PIN_LINK_RDY))
        {
            exchange();
            if (!wait_rdy_low())
            {
                s_status.hs_timeouts++;
                vTaskDelay(1);          /* let the ESP sort itself out */
                break;
            }
            refill_and_set_req();
        }
    }
}

#if NDM_ENABLE_BUSSIM
/* Master clear on the ND bus: tell the ESP (core 0, must not block). */
static void link_on_master_clear(uint32_t count)
{
    uint8_t data[4];

    put_u32le(data, count);
    (void)ndm_link_send(NDM_LINK_MSG_BUS_MASTER_CLEAR, 0, data, 4);
}
#endif

/* ---- public ---------------------------------------------------------------- */

void ndm_link_start(void)
{
    uint8_t session;

    /* REQ: output, low = nothing to do. */
    gpio_init(NDB_PIN_LINK_REQ);
    gpio_set_dir(NDB_PIN_LINK_REQ, GPIO_OUT);
    gpio_put(NDB_PIN_LINK_REQ, 0);

    /* RDY: input. The board has R22 4.7k to GND; no internal pull (RP2350-E9
     * concerns the internal pull-down). gpio_init also enables the input. */
    gpio_init(NDB_PIN_LINK_RDY);
    gpio_set_dir(NDB_PIN_LINK_RDY, GPIO_IN);
    gpio_disable_pulls(NDB_PIN_LINK_RDY);

    /* ESP_RESET_n: left as an input = released; the Olimex 2.2k pull-up and the
     * S3 mini's EN RC keep the ESP running. ndm_link_esp_reset() pulls it low. */
    gpio_init(NDB_PIN_ESP_RESET_N);
    gpio_set_dir(NDB_PIN_ESP_RESET_N, GPIO_IN);
    gpio_disable_pulls(NDB_PIN_ESP_RESET_N);

    /* CS as a plain GPIO, high = idle. */
    gpio_init(NDB_PIN_LINK_CSN);
    gpio_set_dir(NDB_PIN_LINK_CSN, GPIO_OUT);
    gpio_put(NDB_PIN_LINK_CSN, 1);

    s_status.spi_hz = spi_init(LINK_SPI, NDM_LINK_SPI_HZ);
    spi_set_format(LINK_SPI, 8, SPI_CPOL_0, SPI_CPHA_0, SPI_MSB_FIRST);
    gpio_set_function(NDB_PIN_LINK_SCK,  GPIO_FUNC_SPI);
    gpio_set_function(NDB_PIN_LINK_MOSI, GPIO_FUNC_SPI);
    gpio_set_function(NDB_PIN_LINK_MISO, GPIO_FUNC_SPI);
    link_dma_setup();

    /* A fresh random session id per boot (never 0). */
    do
    {
        session = (uint8_t)(get_rand_32() & 0xFFu);
    } while (session == 0u);
    ndm_link_arq_init(&s_arq, session);
    ndm_link_payload_clear(&s_out);
    s_lock = xSemaphoreCreateMutex();
    s_last_tx_tick = 0;
    ndm_char_ports_init(&s_char);
    ndm_fw_tx_init(&s_fw);
    ndm_net_cli_init(&s_net);
    ndm_espcfg_cli_init(&s_cfg);
#if LINK_HDLC
    ndm_link_hdlc_init(&s_hdlc);
    nd_hdlc_backend_set_hook(link_wake);
#endif
#if NDM_ENABLE_BUSSIM
    nd_terminal_backend_set_console_hook(link_console_hook);
#endif

    xTaskCreateAffinitySet(link_task, "link",
                           LINK_TASK_STACK / sizeof(StackType_t),
                           NULL, LINK_TASK_PRIO, LINK_CORE0_MASK, &s_task);

    ndm_file_fat_start(s_lock, s_task);

    gpio_add_raw_irq_handler(NDB_PIN_LINK_RDY, link_rdy_isr);
    gpio_set_irq_enabled(NDB_PIN_LINK_RDY, GPIO_IRQ_EDGE_RISE, true);
    irq_set_enabled(IO_IRQ_BANK0, true);

#if NDM_ENABLE_BUSSIM
    (void)nd_mcl_listen(link_on_master_clear);
#endif
}

void ndm_link_set_rx_handler(ndm_link_rx_handler fn)
{
    s_rx_handler = fn;
}

bool ndm_link_send(uint8_t type, uint8_t tag, const void *data, uint16_t len)
{
    bool ok = false;

    if (s_lock == NULL || xSemaphoreTake(s_lock, 0) != pdTRUE)
    {
        s_status.tx_dropped++;
        return false;
    }
    ok = ndm_link_msg_put(&s_out, type, tag, data, len);
    xSemaphoreGive(s_lock);
    if (!ok)
    {
        s_status.tx_dropped++;
        return false;
    }
    if (s_task != NULL && xTaskGetCurrentTaskHandle() != s_task)
    {
        xTaskNotifyGive(s_task);
    }
    return true;
}

bool ndm_link_up(void)
{
    return s_up;
}

void ndm_link_esp_reset(void)
{
    gpio_put(NDB_PIN_ESP_RESET_N, 0);
    gpio_set_dir(NDB_PIN_ESP_RESET_N, GPIO_OUT);
    vTaskDelay(pdMS_TO_TICKS(NDM_LINK_ESP_RESET_MS));
    gpio_set_dir(NDB_PIN_ESP_RESET_N, GPIO_IN);   /* release: never drive it high */
    s_status.esp_resets++;
    s_up = false;
}

void ndm_link_get_status(ndm_link_status *out)
{
    *out = s_status;
    out->proto = s_arq.stats;
    out->up = s_up;
}

#if LINK_HDLC
void ndm_link_hdlc_get(uint8_t ch, ndm_link_hdlc_ch *out)
{
    memset(out, 0, sizeof(*out));
    if (ch >= NDM_HDLC_CHANNELS || s_lock == NULL ||
        xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return;
    *out = s_hdlc.ch[ch];
    xSemaphoreGive(s_lock);
}
#endif

/* ---- new firmware for the ESP: the console task's side of s_fw ------------ */

bool ndm_link_fw_begin(uint32_t size, uint32_t crc)
{
    bool ok;

    if (s_lock == NULL || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return false;
    ok = ndm_fw_tx_begin(&s_fw, size, crc);
    xSemaphoreGive(s_lock);
    link_wake();
    return ok;
}

bool ndm_link_fw_supply(uint32_t offset, const uint8_t *data, uint32_t len)
{
    bool ok;

    if (s_lock == NULL || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return false;
    /* An update that ended a moment ago needs nothing any more: no error. */
    ok = s_fw.state != NDM_FW_TX_RUNNING || ndm_fw_tx_supply(&s_fw, offset, data, len);
    xSemaphoreGive(s_lock);
    link_wake();
    return ok;
}

void ndm_link_fw_cancel(void)
{
    if (s_lock == NULL || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return;
    ndm_fw_tx_cancel(&s_fw);
    xSemaphoreGive(s_lock);
    link_wake();
}

void ndm_link_fw_get(ndm_fw_tx *out)
{
    memset(out, 0, sizeof(*out));
    if (s_lock == NULL || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return;
    *out = s_fw;
    xSemaphoreGive(s_lock);
}

/* ---- the ESP's Wi-Fi: the console task's side of s_net -------------------- */

bool ndm_link_net_state(void)
{
    bool ok;

    if (s_lock == NULL || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return false;
    ok = ndm_net_cli_get(&s_net);
    xSemaphoreGive(s_lock);
    link_wake();
    return ok;
}

bool ndm_link_net_scan(void)
{
    bool ok;

    if (s_lock == NULL || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return false;
    ok = ndm_net_cli_scan(&s_net);
    xSemaphoreGive(s_lock);
    link_wake();
    return ok;
}

bool ndm_link_net_join(const char *ssid, const char *pass)
{
    bool ok;

    if (s_lock == NULL || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return false;
    ok = ndm_net_cli_join(&s_net, ssid, pass);
    xSemaphoreGive(s_lock);
    link_wake();
    return ok;
}

bool ndm_link_net_forget(void)
{
    bool ok;

    if (s_lock == NULL || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return false;
    ok = ndm_net_cli_forget(&s_net);
    xSemaphoreGive(s_lock);
    link_wake();
    return ok;
}

bool ndm_link_net_ping(const char *host)
{
    bool ok;

    if (s_lock == NULL || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return false;
    ok = ndm_net_cli_ping(&s_net, host);
    xSemaphoreGive(s_lock);
    link_wake();
    return ok;
}

bool ndm_link_net_fetch(const char *url, const char *file)
{
    bool ok;

    if (s_lock == NULL || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return false;
    ok = ndm_net_cli_fetch(&s_net, url, file);
    xSemaphoreGive(s_lock);
    link_wake();
    return ok;
}

void ndm_link_net_stop(void)
{
    if (s_lock == NULL || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return;
    ndm_net_cli_stop(&s_net);
    xSemaphoreGive(s_lock);
    link_wake();
}

void ndm_link_net_cancel(void)
{
    if (s_lock == NULL || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return;
    ndm_net_cli_cancel(&s_net);
    xSemaphoreGive(s_lock);
}

void ndm_link_net_get(ndm_net_cli *out)
{
    memset(out, 0, sizeof(*out));
    if (s_lock == NULL || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return;
    *out = s_net;
    xSemaphoreGive(s_lock);
}

/* ---- the ESP's other settings: the console task's side of s_cfg ------------ */

bool ndm_link_cfg_run(unsigned n, const char *const *words)
{
    bool ok;

    if (s_lock == NULL || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return false;
    ok = ndm_espcfg_cli_run(&s_cfg, n, words);
    xSemaphoreGive(s_lock);
    link_wake();
    return ok;
}

void ndm_link_cfg_cancel(void)
{
    if (s_lock == NULL || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return;
    ndm_espcfg_cli_cancel(&s_cfg);
    xSemaphoreGive(s_lock);
}

void ndm_link_cfg_get(ndm_espcfg_cli *out)
{
    memset(out, 0, sizeof(*out));
    if (s_lock == NULL || xSemaphoreTake(s_lock, portMAX_DELAY) != pdTRUE)
        return;
    *out = s_cfg;
    xSemaphoreGive(s_lock);
}
