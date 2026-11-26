#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "storage_mgr.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MEDIA_MODE_IDLE = 0,
    MEDIA_MODE_PDF  = 1,
    MEDIA_MODE_GIF  = 2,
} media_mode_t;

typedef struct {
    media_mode_t mode;
    char         active_file[STORAGE_MAX_NAME];
    uint32_t     pdf_page;
    uint32_t     pdf_total_pages;
    uint32_t     pdf_render_us;
    bool         gif_playing;
    uint32_t     gif_frame;
    uint32_t     gif_decode_us;
} media_status_t;

esp_err_t media_mgr_init(const app_settings_t *cfg);
void      media_mgr_update_settings(const app_settings_t *cfg);

esp_err_t media_mgr_open_pdf(const char *filename, int32_t page_opt);
esp_err_t media_mgr_pdf_next(void);
esp_err_t media_mgr_pdf_prev(void);
esp_err_t media_mgr_pdf_goto(uint32_t page_1based);

esp_err_t media_mgr_open_gif(const char *filename);
esp_err_t media_mgr_gif_play(void);
esp_err_t media_mgr_gif_pause(void);
esp_err_t media_mgr_gif_restart(void);
esp_err_t media_mgr_stop(void);

void media_mgr_get_status(media_status_t *out);

#ifdef __cplusplus
}
#endif
