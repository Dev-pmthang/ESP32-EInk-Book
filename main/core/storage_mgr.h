#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define STORAGE_BASE_PATH   "/storage"
#define STORAGE_BOOKS_DIR   "/storage"
#define STORAGE_GIFS_DIR    "/storage"
#define STORAGE_MAX_PATH    192
#define STORAGE_MAX_NAME    96

typedef enum {
    FILE_TYPE_UNKNOWN = 0,
    FILE_TYPE_PDF     = 1,
    FILE_TYPE_GIF     = 2,
} storage_file_type_t;

typedef struct {
    char                name[STORAGE_MAX_NAME];
    storage_file_type_t type;
    size_t              size;
} storage_file_info_t;

typedef struct {
    char     sta_ssid[33];
    char     sta_pass[65];
    char     ap_ssid[33];
    char     ap_pass[65];
    uint16_t gif_interval_ms;
    uint8_t  gif_full_refresh_every;
} app_settings_t;

typedef struct {
    char     book_name[STORAGE_MAX_NAME];
    uint32_t current_page;
    uint32_t total_pages;
} reading_state_t;

esp_err_t storage_mgr_init(void);
esp_err_t storage_mgr_get_space(uint64_t *total_bytes, uint64_t *free_bytes);

int       storage_mgr_list_files(storage_file_type_t filter, storage_file_info_t *out, int max_items);
esp_err_t storage_mgr_delete_file(storage_file_type_t type, const char *name);
bool      storage_mgr_build_path(storage_file_type_t type, const char *name, char *out_path, size_t out_len);
storage_file_type_t storage_mgr_detect_type(const char *filename);

/* NVS Persistent Settings & Reading Position */
esp_err_t storage_mgr_load_settings(app_settings_t *cfg);
esp_err_t storage_mgr_save_settings(const app_settings_t *cfg);
esp_err_t storage_mgr_load_reading_state(reading_state_t *st);
esp_err_t storage_mgr_save_reading_state(const reading_state_t *st);

#ifdef __cplusplus
}
#endif
