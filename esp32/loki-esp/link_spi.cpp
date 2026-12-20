/**************************************************************************
** LOKI ESP32 - SPI slave end of the companion link. See link_spi.h.      **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <Arduino.h>
#include <string.h>
#include <driver/spi_slave.h>
#include <driver/gpio.h>
#include <esp_heap_caps.h>

#include "link_spi.h"

static uint8_t *s_tx;                 /* DMA-capable, word aligned, one frame each */
static uint8_t *s_rx;
static spi_slave_transaction_t s_t;
static bool     s_queued;
static uint32_t s_count;

/* Called by the driver in interrupt context: keep them in IRAM. */
static void IRAM_ATTR rdy_high(spi_slave_transaction_t *t)
{
    (void)t;
    gpio_set_level((gpio_num_t)LOKI_PIN_RDY, 1);
}

static void IRAM_ATTR rdy_low(spi_slave_transaction_t *t)
{
    (void)t;
    gpio_set_level((gpio_num_t)LOKI_PIN_RDY, 0);
}

bool link_spi_begin(void)
{
    spi_bus_config_t bus;
    spi_slave_interface_config_t sl;

    pinMode(LOKI_PIN_RDY, OUTPUT);
    digitalWrite(LOKI_PIN_RDY, LOW);
    pinMode(LOKI_PIN_REQ, INPUT);          /* LOKI has a 4.7 k pull-down */

    s_tx = (uint8_t *)heap_caps_aligned_alloc(4, NDM_LINK_FRAME_SIZE, MALLOC_CAP_DMA);
    s_rx = (uint8_t *)heap_caps_aligned_alloc(4, NDM_LINK_FRAME_SIZE, MALLOC_CAP_DMA);
    if (s_tx == NULL || s_rx == NULL)
        return false;

    memset(&bus, 0, sizeof(bus));
    bus.mosi_io_num     = LOKI_PIN_MOSI;
    bus.miso_io_num     = LOKI_PIN_MISO;
    bus.sclk_io_num     = LOKI_PIN_SCLK;
    bus.quadwp_io_num   = -1;
    bus.quadhd_io_num   = -1;
    bus.max_transfer_sz = NDM_LINK_FRAME_SIZE;

    memset(&sl, 0, sizeof(sl));
    sl.spics_io_num  = LOKI_PIN_CS;
    sl.mode          = 0;
    sl.queue_size    = 2;
    sl.post_setup_cb = rdy_high;
    sl.post_trans_cb = rdy_low;

    return spi_slave_initialize(SPI2_HOST, &bus, &sl, SPI_DMA_CH_AUTO) == ESP_OK;
}

void link_spi_poll(ndm_esp_link *l)
{
    if (s_queued)
    {
        spi_slave_transaction_t *done = NULL;
        if (spi_slave_get_trans_result(SPI2_HOST, &done, 0) != ESP_OK)
            return;                          /* still waiting for the RP2350 to clock */
        s_queued = false;
        s_count++;
        ndm_el_receive(l, s_rx);
    }
    /* REQ high: the RP2350 has a frame for us or owes us an ACK. */
    if (ndm_el_wants_exchange(l) || digitalRead(LOKI_PIN_REQ) == HIGH)
    {
        ndm_el_prepare(l, s_tx);
        memset(&s_t, 0, sizeof(s_t));
        s_t.length    = NDM_LINK_FRAME_SIZE * 8u;
        s_t.tx_buffer = s_tx;
        s_t.rx_buffer = s_rx;
        if (spi_slave_queue_trans(SPI2_HOST, &s_t, 0) == ESP_OK)
            s_queued = true;
    }
}

uint32_t link_spi_count(void) { return s_count; }
