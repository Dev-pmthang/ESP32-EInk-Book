#include "ota_mgr.h"
#include <string.h>
#include "esp_ota_ops.h"
#include "esp_app_format.h"
#include "esp_system.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "ota_mgr";

static esp_ota_handle_t     s_ota_handle = 0;
static const esp_partition_t *s_update_part = NULL;
static ota_status_t         s_status = { 0 };
static bool                 s_header_checked = false;

esp_err_t ota_mgr_init(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running) {
        strlcpy(s_status.running_part, running->label, sizeof(s_status.running_part));
        esp_app_desc_t desc;
        if (esp_ota_get_partition_description(running, &desc) == ESP_OK) {
            snprintf(s_status.app_version, sizeof(s_status.app_version), "%s", desc.version);
        }
        esp_ota_img_states_t state;
        if (esp_ota_get_state_partition(running, &state) == ESP_OK) {
            s_status.pending_verify = (state == ESP_OTA_IMG_PENDING_VERIFY);
        }
    }
    ESP_LOGI(TAG, "Running partition=%s ver=%s pending_verify=%d",
             s_status.running_part, s_status.app_version, s_status.pending_verify);
    return ESP_OK;
}

void ota_mgr_confirm_valid(void)
{
    if (s_status.pending_verify) {
        if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
            s_status.pending_verify = false;
            ESP_LOGI(TAG, "OTA image confirmed valid; rollback cancelled.");
        }
    }
}

esp_err_t ota_mgr_begin(size_t total_bytes)
{
    if (s_status.in_progress) {
        ota_mgr_abort();
    }
    s_status.last_error[0] = '\0';
    s_update_part = esp_ota_get_next_update_partition(NULL);
    if (!s_update_part) {
        snprintf(s_status.last_error, sizeof(s_status.last_error), "No OTA partition available");
        return ESP_ERR_NOT_FOUND;
    }

    ESP_LOGI(TAG, "Starting OTA on partition '%s' (size=%u)",
             s_update_part->label, (unsigned)total_bytes);

    esp_err_t err = esp_ota_begin(s_update_part, OTA_WITH_SEQUENTIAL_WRITES, &s_ota_handle);
    if (err != ESP_OK) {
        snprintf(s_status.last_error, sizeof(s_status.last_error), "ota_begin: %s", esp_err_to_name(err));
        return err;
    }

    s_status.in_progress = true;
    s_status.bytes_written = 0;
    s_status.total_bytes = total_bytes;
    s_header_checked = false;
    return ESP_OK;
}

esp_err_t ota_mgr_write(const void *data, size_t len)
{
    if (!s_status.in_progress || !data || len == 0) return ESP_ERR_INVALID_STATE;

    if (!s_header_checked && s_status.bytes_written == 0 && len >= sizeof(esp_image_header_t)) {
        const esp_image_header_t *hdr = (const esp_image_header_t *)data;
        if (hdr->magic != ESP_IMAGE_HEADER_MAGIC) {
            snprintf(s_status.last_error, sizeof(s_status.last_error), "Invalid ESP32 image magic");
            ota_mgr_abort();
            return ESP_ERR_INVALID_ARG;
        }
        s_header_checked = true;
    }

    esp_err_t err = esp_ota_write(s_ota_handle, data, len);
    if (err != ESP_OK) {
        snprintf(s_status.last_error, sizeof(s_status.last_error), "ota_write: %s", esp_err_to_name(err));
        ota_mgr_abort();
        return err;
    }
    s_status.bytes_written += len;
    return ESP_OK;
}

static void reboot_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(800));
    esp_restart();
}

esp_err_t ota_mgr_end_and_reboot(void)
{
    if (!s_status.in_progress) return ESP_ERR_INVALID_STATE;

    esp_err_t err = esp_ota_end(s_ota_handle);
    s_status.in_progress = false;
    s_ota_handle = 0;
    if (err != ESP_OK) {
        snprintf(s_status.last_error, sizeof(s_status.last_error), "ota_end: %s", esp_err_to_name(err));
        return err;
    }

    err = esp_ota_set_boot_partition(s_update_part);
    if (err != ESP_OK) {
        snprintf(s_status.last_error, sizeof(s_status.last_error), "set_boot: %s", esp_err_to_name(err));
        return err;
    }

    ESP_LOGI(TAG, "OTA verified (%u bytes). Rebooting...", (unsigned)s_status.bytes_written);
    xTaskCreate(reboot_task, "ota_reboot", 2048, NULL, 5, NULL);
    return ESP_OK;
}

void ota_mgr_abort(void)
{
    if (s_status.in_progress && s_ota_handle) {
        esp_ota_abort(s_ota_handle);
    }
    s_ota_handle = 0;
    s_status.in_progress = false;
    ESP_LOGW(TAG, "OTA aborted: %s", s_status.last_error);
}

void ota_mgr_get_status(ota_status_t *out)
{
    if (out) *out = s_status;
}
