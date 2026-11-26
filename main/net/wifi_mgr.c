#include "wifi_mgr.h"
#include "display_mgr.h"
#include "media_mgr.h"
#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/timers.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_log.h"

static const char *TAG = "wifi_mgr";

static esp_netif_t   *s_sta_netif = NULL;
static esp_netif_t   *s_ap_netif  = NULL;
static TimerHandle_t  s_reconn_timer = NULL;
static wifi_status_t  s_status = { 0 };
static uint32_t       s_retry_backoff_ms = 2000;
static bool           s_has_sta_creds = false;

static void reconnect_timer_cb(TimerHandle_t t)
{
    if (s_has_sta_creds && !s_status.sta_connected) {
        ESP_LOGI(TAG, "Attempting STA reconnect (backoff=%lu ms)...", (unsigned long)s_retry_backoff_ms);
        esp_wifi_connect();
    }
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT) {
        switch (id) {
        case WIFI_EVENT_STA_START:
            if (s_has_sta_creds) {
                esp_wifi_connect();
            }
            break;
        case WIFI_EVENT_STA_DISCONNECTED:
            s_status.sta_connected = false;
            s_status.sta_ip[0] = '\0';
            s_status.sta_rssi = 0;
            if (s_has_sta_creds && s_reconn_timer) {
                xTimerChangePeriod(s_reconn_timer, pdMS_TO_TICKS(s_retry_backoff_ms), 0);
                xTimerStart(s_reconn_timer, 0);
                if (s_retry_backoff_ms < 30000) s_retry_backoff_ms *= 2;
            }
            break;
        case WIFI_EVENT_AP_STACONNECTED:
            s_status.ap_clients++;
            ESP_LOGI(TAG, "AP client connected (total=%u)", s_status.ap_clients);
            break;
        case WIFI_EVENT_AP_STADISCONNECTED:
            if (s_status.ap_clients > 0) s_status.ap_clients--;
            ESP_LOGI(TAG, "AP client disconnected (total=%u)", s_status.ap_clients);
            break;
        default:
            break;
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
        snprintf(s_status.sta_ip, sizeof(s_status.sta_ip), IPSTR, IP2STR(&ev->ip_info.ip));
        s_status.sta_connected = true;
        s_retry_backoff_ms = 2000;
        ESP_LOGI(TAG, "STA Got IP: %s", s_status.sta_ip);

        media_status_t ms;
        media_mgr_get_status(&ms);
        if (ms.mode == MEDIA_MODE_IDLE) {
            char l1[32], l2[32], l3[32];
            snprintf(l1, sizeof(l1), "STA: %.22s", s_status.sta_ssid);
            snprintf(l2, sizeof(l2), "IP: %s", s_status.sta_ip);
            snprintf(l3, sizeof(l3), "AP: %s", s_status.ap_ip);
            display_mgr_show_status("WIFI CONNECTED", l1, l2, l3, false);
        }
    }
}

static void apply_config(const app_settings_t *cfg)
{
    wifi_config_t ap_cfg = { 0 };
    strlcpy((char *)ap_cfg.ap.ssid,
            cfg->ap_ssid[0] ? cfg->ap_ssid : "ESP32S3-EInk",
            sizeof(ap_cfg.ap.ssid));
    ap_cfg.ap.ssid_len = (uint8_t)strlen((char *)ap_cfg.ap.ssid);
    ap_cfg.ap.channel = 6;
    ap_cfg.ap.max_connection = 4;
    if (strlen(cfg->ap_pass) >= 8) {
        strlcpy((char *)ap_cfg.ap.password, cfg->ap_pass, sizeof(ap_cfg.ap.password));
        ap_cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        ap_cfg.ap.authmode = WIFI_AUTH_OPEN;
    }

    strlcpy(s_status.ap_ssid, (char *)ap_cfg.ap.ssid, sizeof(s_status.ap_ssid));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));

    wifi_config_t sta_cfg = { 0 };
    s_has_sta_creds = (cfg->sta_ssid[0] != '\0');
    strlcpy(s_status.sta_ssid, cfg->sta_ssid, sizeof(s_status.sta_ssid));
    if (s_has_sta_creds) {
        strlcpy((char *)sta_cfg.sta.ssid, cfg->sta_ssid, sizeof(sta_cfg.sta.ssid));
        strlcpy((char *)sta_cfg.sta.password, cfg->sta_pass, sizeof(sta_cfg.sta.password));
        sta_cfg.sta.threshold.authmode = (cfg->sta_pass[0] != '\0') ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    }
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
}

esp_err_t wifi_mgr_init(const app_settings_t *cfg)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    s_sta_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif  = esp_netif_create_default_wifi_ap();

    esp_netif_ip_info_t ap_ip;
    if (esp_netif_get_ip_info(s_ap_netif, &ap_ip) == ESP_OK) {
        snprintf(s_status.ap_ip, sizeof(s_status.ap_ip), IPSTR, IP2STR(&ap_ip.ip));
    } else {
        snprintf(s_status.ap_ip, sizeof(s_status.ap_ip), "192.168.4.1");
    }

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init_cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    s_reconn_timer = xTimerCreate("wifi_reconn", pdMS_TO_TICKS(2000), pdFALSE, NULL, reconnect_timer_cb);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    apply_config(cfg);
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "Wi-Fi APSTA started | AP=%s (%s) | STA=%s",
             s_status.ap_ssid, s_status.ap_ip, s_has_sta_creds ? s_status.sta_ssid : "<unconfigured>");
    return ESP_OK;
}

esp_err_t wifi_mgr_reconfigure(const app_settings_t *cfg)
{
    if (!cfg) return ESP_ERR_INVALID_ARG;
    s_retry_backoff_ms = 2000;
    esp_wifi_disconnect();
    apply_config(cfg);
    if (s_has_sta_creds) {
        esp_wifi_connect();
    }
    return ESP_OK;
}

int wifi_mgr_scan(wifi_scan_item_t *out, int max_items)
{
    if (!out || max_items <= 0) return 0;

    /* Avoid ESP_ERR_WIFI_STATE if STA is currently mid-handshake */
    if (!s_status.sta_connected && s_has_sta_creds) {
        esp_wifi_disconnect();
    }

    wifi_scan_config_t scan_cfg = {
        .show_hidden = false,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
    };
    esp_err_t err = esp_wifi_scan_start(&scan_cfg, true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "esp_wifi_scan_start failed: %s", esp_err_to_name(err));
        if (!s_status.sta_connected && s_has_sta_creds) esp_wifi_connect();
        return 0;
    }

    uint16_t ap_count = 0;
    esp_wifi_scan_get_ap_num(&ap_count);
    uint16_t fetch = (ap_count > (uint16_t)max_items) ? (uint16_t)max_items : ap_count;

    int found = 0;
    if (fetch > 0) {
        wifi_ap_record_t *recs = calloc(fetch, sizeof(wifi_ap_record_t));
        if (recs) {
            if (esp_wifi_scan_get_ap_records(&fetch, recs) == ESP_OK) {
                for (uint16_t i = 0; i < fetch; i++) {
                    if (recs[i].ssid[0] == '\0') continue;
                    strlcpy(out[found].ssid, (const char *)recs[i].ssid, sizeof(out[found].ssid));
                    out[found].rssi = recs[i].rssi;
                    out[found].authmode = (uint8_t)recs[i].authmode;
                    found++;
                }
            }
            free(recs);
        }
    }

    if (!s_status.sta_connected && s_has_sta_creds) {
        esp_wifi_connect();
    }
    ESP_LOGI(TAG, "Wi-Fi scan found %d networks", found);
    return found;
}

void wifi_mgr_get_status(wifi_status_t *out)
{
    if (!out) return;
    if (s_status.sta_connected) {
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
            s_status.sta_rssi = ap.rssi;
        }
    }
    *out = s_status;
}
