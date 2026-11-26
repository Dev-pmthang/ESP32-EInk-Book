#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool     in_progress;
    size_t   bytes_written;
    size_t   total_bytes;
    char     running_part[16];
    char     app_version[32];
    bool     pending_verify;
    char     last_error[64];
} ota_status_t;

esp_err_t ota_mgr_init(void);
esp_err_t ota_mgr_begin(size_t total_bytes);
esp_err_t ota_mgr_write(const void *data, size_t len);
esp_err_t ota_mgr_end_and_reboot(void);
void      ota_mgr_abort(void);
void      ota_mgr_confirm_valid(void);
void      ota_mgr_get_status(ota_status_t *out);

#ifdef __cplusplus
}
#endif
