#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "epd_ssd1681.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    DISP_REFRESH_FULL = 0,
    DISP_REFRESH_PARTIAL = 1,
} disp_refresh_mode_t;

typedef enum {
    DISP_DITHER_THRESHOLD = 0,
    DISP_DITHER_BAYER4X4  = 1,
} disp_dither_mode_t;

esp_err_t display_mgr_init(void);

/**
 * @brief Submit a 1-bit 200x200 framebuffer (5000 bytes, e.g. from PSRAM) to Display Manager queue.
 *        Non-blocking if wait_ms == 0; copies into internal queue slot or signals display task.
 */
esp_err_t display_mgr_submit_1bit(const uint8_t *fb_1bit, disp_refresh_mode_t mode, uint32_t wait_ms);

/**
 * @brief Convert 8-bit grayscale 200x200 image in PSRAM to 1-bit and submit to display.
 */
esp_err_t display_mgr_submit_gray8(const uint8_t *gray_200x200, disp_dither_mode_t dither,
                                   disp_refresh_mode_t mode, uint32_t wait_ms);

/**
 * @brief Request a status/splash screen render (non-blocking).
 */
esp_err_t display_mgr_show_status(const char *title, const char *line1, const char *line2,
                                  const char *line3, bool full_refresh);

/**
 * @brief Put ePaper into deep sleep asynchronously.
 */
esp_err_t display_mgr_sleep(void);

bool display_mgr_is_busy(void);
void display_mgr_get_perf(epd_perf_t *perf);

#ifdef __cplusplus
}
#endif
