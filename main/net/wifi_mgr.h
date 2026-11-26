#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "storage_mgr.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool   sta_connected;
    char   sta_ssid[33];
    char   sta_ip[16];
    int8_t sta_rssi;
    char   ap_ssid[33];
    char   ap_ip[16];
    uint8_t ap_clients;
} wifi_status_t;

typedef struct {
    char   ssid[33];
    int8_t rssi;
    uint8_t authmode;
} wifi_scan_item_t;

esp_err_t wifi_mgr_init(const app_settings_t *cfg);
esp_err_t wifi_mgr_reconfigure(const app_settings_t *cfg);
int       wifi_mgr_scan(wifi_scan_item_t *out, int max_items);
void      wifi_mgr_get_status(wifi_status_t *out);

#ifdef __cplusplus
}
#endif
