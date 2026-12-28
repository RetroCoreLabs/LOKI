/**************************************************************************
** LOKI ESP32 - new firmware received over the link. See fw_update.h.     **
**                                                                        **
** Ronny Hansen                                                           **
***************************************************************************/
#include <Arduino.h>
#include <esp_ota_ops.h>
#include <esp_app_desc.h>

#include "fw_update.h"

static ndm_fw_rx              s_rx;
static const esp_partition_t *s_slot;       /* the free app slot            */
static esp_ota_handle_t       s_ota;
static bool                   s_trial;      /* this program is not kept yet */

/* Arduino's start-up code keeps a new program at once unless this says no;
 * fw_poll() decides instead, when the link has proved to work. */
extern "C" bool verifyRollbackLater(void) { return true; }

static bool slot_begin(void *ctx, uint32_t size)
{
    (void)ctx;
    (void)size;
    /* Sequential writes: each sector is erased when it is reached, so there
     * is no pause of several seconds here for the whole slot. */
    return s_slot != NULL && esp_ota_begin(s_slot, OTA_WITH_SEQUENTIAL_WRITES, &s_ota) == ESP_OK;
}

static bool slot_write(void *ctx, const uint8_t *d, uint16_t n)
{
    (void)ctx;
    return esp_ota_write(s_ota, d, n) == ESP_OK;
}

static bool slot_finish(void *ctx)
{
    (void)ctx;
    return esp_ota_end(s_ota) == ESP_OK && esp_ota_set_boot_partition(s_slot) == ESP_OK;
}

static void slot_abort(void *ctx)
{
    (void)ctx;
    (void)esp_ota_abort(s_ota);
}

static const ndm_fw_ops OPS = { slot_begin, slot_write, slot_finish, slot_abort };

void fw_begin(ndm_esp_link *l)
{
    esp_ota_img_states_t st;

    s_slot  = esp_ota_get_next_update_partition(NULL);
    s_trial = esp_ota_get_state_partition(esp_ota_get_running_partition(), &st) == ESP_OK &&
              st == ESP_OTA_IMG_PENDING_VERIFY;
    ndm_fw_rx_init(&s_rx, &OPS, NULL, (s_slot != NULL) ? s_slot->size : 0u);
    ndm_el_set_fw(l, &s_rx);
}

void fw_poll(const ndm_esp_link *l, uint32_t now_ms)
{
    if (ndm_el_fw_restart_ready(l))
    {
        Serial.println("new firmware is in place: restarting");
        Serial.flush();
        ESP.restart();
    }
    if (!s_trial)
        return;
    if (l->up)
    {
        s_trial = false;
        (void)esp_ota_mark_app_valid_cancel_rollback();
    }
    else if (now_ms > FW_TRIAL_MS)
    {
        s_trial = false;
        Serial.println("no link to LOKI: back to the old firmware");
        Serial.flush();
        (void)esp_ota_mark_app_invalid_rollback_and_reboot();
    }
}

const char *fw_build_id(void)
{
    static char id[9];
    const esp_app_desc_t *d = esp_app_get_description();

    snprintf(id, sizeof(id), "%02x%02x%02x%02x", d->app_elf_sha256[0], d->app_elf_sha256[1],
             d->app_elf_sha256[2], d->app_elf_sha256[3]);
    return id;
}

void fw_status(char *buf, unsigned cap)
{
    snprintf(buf, cap, "firmware build %s  slot %s%s\r\n", fw_build_id(),
             esp_ota_get_running_partition()->label, s_trial ? "  ON TRIAL (kept once the link is up)" : "");
}
