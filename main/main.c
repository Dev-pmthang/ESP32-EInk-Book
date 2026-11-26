#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "core/mem_mgr.h"
#include "core/storage_mgr.h"
#include "core/display_mgr.h"
#include "core/sys_monitor.h"
#include "net/wifi_mgr.h"
#include "net/ota_mgr.h"
#include "media/media_mgr.h"
#include "web/web_server.h"

static const char *TAG = "main";

void app_main(void)
{
    ESP_LOGI(TAG, "=== ESP32-S3 E-Ink Reader Boot ===");

    ESP_ERROR_CHECK(mem_mgr_init());
    ESP_ERROR_CHECK(storage_mgr_init());
    ESP_ERROR_CHECK(ota_mgr_init());
    ESP_ERROR_CHECK(display_mgr_init());

    app_settings_t cfg;
    storage_mgr_load_settings(&cfg);

    ESP_ERROR_CHECK(wifi_mgr_init(&cfg));
    ESP_ERROR_CHECK(media_mgr_init(&cfg));
    ESP_ERROR_CHECK(web_server_init());
    ESP_ERROR_CHECK(sys_monitor_init());

    /* Mark OTA firmware valid after all core subsystems initialize cleanly */
    ota_mgr_confirm_valid();

    /* Restore last opened PDF if present, otherwise show Wi-Fi status screen */
    reading_state_t rs;
    if (storage_mgr_load_reading_state(&rs) == ESP_OK && rs.book_name[0] != '\0') {
        ESP_LOGI(TAG, "Restoring last book: %s (page %lu)",
                 rs.book_name, (unsigned long)(rs.current_page + 1));
        media_mgr_open_pdf(rs.book_name, (int32_t)rs.current_page);
    } else {
        wifi_status_t ws;
        wifi_mgr_get_status(&ws);
        char l1[32], l2[32];
        snprintf(l1, sizeof(l1), "AP: %.24s", ws.ap_ssid);
        snprintf(l2, sizeof(l2), "IP: %s", ws.ap_ip);
        display_mgr_show_status("E-INK READER", l1, l2, "Upload PDF/GIF via Web", true);
    }
}
