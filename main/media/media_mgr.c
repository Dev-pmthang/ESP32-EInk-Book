#include "media_mgr.h"
#include "pdf_engine.h"
#include "gif_decoder.h"
#include "display_mgr.h"
#include "mem_mgr.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *TAG = "media_mgr";

typedef enum {
    MCMD_OPEN_PDF = 0,
    MCMD_PDF_NEXT,
    MCMD_PDF_PREV,
    MCMD_PDF_GOTO,
    MCMD_OPEN_GIF,
    MCMD_GIF_PLAY,
    MCMD_GIF_PAUSE,
    MCMD_GIF_RESTART,
    MCMD_STOP,
} media_cmd_type_t;

typedef struct {
    media_cmd_type_t type;
    char             filename[STORAGE_MAX_NAME];
    int32_t          arg;
} media_cmd_t;

static QueueHandle_t  s_cmd_q = NULL;
static media_status_t s_st = { 0 };
static app_settings_t s_cfg = { 0 };
static pdf_doc_t      s_pdf = { 0 };
static gif_decoder_t  s_gif = { 0 };
static uint8_t       *s_pdf_fb = NULL;
static int64_t        s_gif_last_us = 0;
static uint32_t       s_gif_displayed = 0;

static void close_all_media(void)
{
    pdf_close(&s_pdf);
    gif_dec_close(&s_gif);
    s_st.mode = MEDIA_MODE_IDLE;
    s_st.gif_playing = false;
}

static void render_current_pdf_page(bool full_refresh)
{
    if (!s_pdf_fb || s_st.mode != MEDIA_MODE_PDF) return;
    if (pdf_render_page(&s_pdf, s_st.pdf_page, s_st.active_file, s_pdf_fb) == ESP_OK) {
        s_st.pdf_render_us = s_pdf.last_render_us;
        display_mgr_submit_1bit(s_pdf_fb,
                                full_refresh ? DISP_REFRESH_FULL : DISP_REFRESH_PARTIAL,
                                5000);
        reading_state_t rs = {
            .current_page = s_st.pdf_page,
            .total_pages = s_st.pdf_total_pages,
        };
        snprintf(rs.book_name, sizeof(rs.book_name), "%s", s_st.active_file);
        storage_mgr_save_reading_state(&rs);
    }
}

static void media_worker_task(void *arg)
{
    ESP_LOGI(TAG, "Media worker task started on core %d", xPortGetCoreID());
    media_cmd_t cmd;

    for (;;) {
        TickType_t wait_ticks = (s_st.mode == MEDIA_MODE_GIF && s_st.gif_playing)
                                ? pdMS_TO_TICKS(20)
                                : portMAX_DELAY;

        if (xQueueReceive(s_cmd_q, &cmd, wait_ticks) == pdTRUE) {
            switch (cmd.type) {
            case MCMD_OPEN_PDF: {
                close_all_media();
                char path[STORAGE_MAX_PATH];
                if (!storage_mgr_build_path(FILE_TYPE_PDF, cmd.filename, path, sizeof(path))) {
                    ESP_LOGE(TAG, "Invalid PDF filename: %s", cmd.filename);
                    display_mgr_show_status("PDF ERROR", "Invalid filename", cmd.filename, "", true);
                    break;
                }
                esp_err_t err = pdf_open(&s_pdf, path);
                if (err == ESP_OK) {
                    s_st.mode = MEDIA_MODE_PDF;
                    snprintf(s_st.active_file, sizeof(s_st.active_file), "%s", cmd.filename);
                    s_st.pdf_total_pages = pdf_get_page_count(&s_pdf);
                    uint32_t p = (cmd.arg >= 0 && (uint32_t)cmd.arg < s_st.pdf_total_pages)
                                 ? (uint32_t)cmd.arg : 0;
                    s_st.pdf_page = p;
                    render_current_pdf_page(true);
                } else {
                    ESP_LOGE(TAG, "pdf_open(%s) failed: %s", path, esp_err_to_name(err));
                    display_mgr_show_status("PDF ERROR", esp_err_to_name(err), cmd.filename, "", true);
                }
                break;
            }
            case MCMD_PDF_NEXT:
                if (s_st.mode == MEDIA_MODE_PDF && s_st.pdf_page + 1 < s_st.pdf_total_pages) {
                    s_st.pdf_page++;
                    render_current_pdf_page((s_st.pdf_page % 10) == 0);
                }
                break;
            case MCMD_PDF_PREV:
                if (s_st.mode == MEDIA_MODE_PDF && s_st.pdf_page > 0) {
                    s_st.pdf_page--;
                    render_current_pdf_page((s_st.pdf_page % 10) == 0);
                }
                break;
            case MCMD_PDF_GOTO:
                if (s_st.mode == MEDIA_MODE_PDF && s_st.pdf_total_pages > 0) {
                    uint32_t target = (uint32_t)cmd.arg;
                    if (target >= s_st.pdf_total_pages) target = s_st.pdf_total_pages - 1;
                    s_st.pdf_page = target;
                    render_current_pdf_page(true);
                }
                break;
            case MCMD_OPEN_GIF: {
                close_all_media();
                char path[STORAGE_MAX_PATH];
                if (!storage_mgr_build_path(FILE_TYPE_GIF, cmd.filename, path, sizeof(path))) {
                    ESP_LOGE(TAG, "Invalid GIF filename: %s", cmd.filename);
                    display_mgr_show_status("GIF ERROR", "Invalid filename", cmd.filename, "", true);
                    break;
                }
                esp_err_t err = gif_dec_open(&s_gif, path);
                if (err == ESP_OK) {
                    s_st.mode = MEDIA_MODE_GIF;
                    snprintf(s_st.active_file, sizeof(s_st.active_file), "%s", cmd.filename);
                    s_st.gif_playing = true;
                    s_st.gif_frame = 0;
                    s_gif_displayed = 0;
                    s_gif_last_us = 0;
                } else {
                    ESP_LOGE(TAG, "gif_dec_open(%s) failed: %s", path, esp_err_to_name(err));
                    display_mgr_show_status("GIF ERROR", esp_err_to_name(err), cmd.filename, "", true);
                }
                break;
            }
            case MCMD_GIF_PLAY:
                if (s_st.mode == MEDIA_MODE_GIF) s_st.gif_playing = true;
                break;
            case MCMD_GIF_PAUSE:
                if (s_st.mode == MEDIA_MODE_GIF) s_st.gif_playing = false;
                break;
            case MCMD_GIF_RESTART:
                if (s_st.mode == MEDIA_MODE_GIF) {
                    gif_dec_rewind(&s_gif);
                    s_st.gif_frame = 0;
                    s_st.gif_playing = true;
                }
                break;
            case MCMD_STOP:
                close_all_media();
                break;
            }
            continue;
        }

        /* Real-time GIF frame-sync: decode as soon as display is idle, skipping frames if behind */
        if (s_st.mode == MEDIA_MODE_GIF && s_st.gif_playing && !display_mgr_is_busy()) {
            size_t gray_sz = 0;
            uint8_t *gray = mem_get_gray_canvas(&gray_sz);
            if (gray) {
                int64_t now_us = esp_timer_get_time();
                int64_t elapsed_ms = (s_gif_last_us > 0) ? ((now_us - s_gif_last_us) / 1000) : 0;

                esp_err_t r = gif_dec_next_frame(&s_gif, gray);
                if (r == ESP_ERR_NOT_FOUND) {
                    gif_dec_rewind(&s_gif);
                    r = gif_dec_next_frame(&s_gif, gray);
                }

                /* Skip intermediate frames to match real-time GIF speed on ePaper */
                int64_t acc_ms = s_gif.delay_ms;
                int skips = 0;
                while (r == ESP_OK && s_gif_displayed > 0 && acc_ms + 40 < elapsed_ms && skips < 6) {
                    esp_err_t nr = gif_dec_next_frame(&s_gif, gray);
                    if (nr == ESP_ERR_NOT_FOUND) {
                        gif_dec_rewind(&s_gif);
                        nr = gif_dec_next_frame(&s_gif, gray);
                    }
                    if (nr != ESP_OK) break;
                    r = nr;
                    acc_ms += s_gif.delay_ms;
                    skips++;
                }

                if (r == ESP_OK) {
                    s_gif_last_us = esp_timer_get_time();
                    s_gif_displayed++;
                    s_st.gif_frame = s_gif.frame_index;
                    s_st.gif_decode_us = s_gif.last_decode_us;
                    uint8_t every = s_cfg.gif_full_refresh_every > 0 ? s_cfg.gif_full_refresh_every : 15;
                    disp_refresh_mode_t rm = (s_gif_displayed == 1 || (s_gif_displayed % every) == 0)
                                             ? DISP_REFRESH_FULL : DISP_REFRESH_PARTIAL;
                    display_mgr_submit_gray8(gray, DISP_DITHER_BAYER4X4, rm, 2000);
                } else {
                    ESP_LOGW(TAG, "GIF decode error, pausing");
                    s_st.gif_playing = false;
                }
            }
        }
    }
}

esp_err_t media_mgr_init(const app_settings_t *cfg)
{
    if (cfg) s_cfg = *cfg;
    s_pdf_fb = mem_alloc_psram(EPD_BUF_SIZE, true);
    s_cmd_q = xQueueCreate(8, sizeof(media_cmd_t));
    if (!s_pdf_fb || !s_cmd_q) return ESP_ERR_NO_MEM;

    BaseType_t ok = xTaskCreatePinnedToCore(
        media_worker_task, "media_worker", 8192, NULL, 3, NULL, 1);
    return (ok == pdPASS) ? ESP_OK : ESP_FAIL;
}

void media_mgr_update_settings(const app_settings_t *cfg)
{
    if (cfg) s_cfg = *cfg;
}

static esp_err_t send_cmd(media_cmd_type_t type, const char *fn, int32_t arg)
{
    if (!s_cmd_q) return ESP_ERR_INVALID_STATE;
    media_cmd_t cmd = { .type = type, .arg = arg };
    if (fn) snprintf(cmd.filename, sizeof(cmd.filename), "%s", fn);
    return (xQueueSend(s_cmd_q, &cmd, pdMS_TO_TICKS(200)) == pdTRUE) ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t media_mgr_open_pdf(const char *filename, int32_t page_opt) { return send_cmd(MCMD_OPEN_PDF, filename, page_opt); }
esp_err_t media_mgr_pdf_next(void) { return send_cmd(MCMD_PDF_NEXT, NULL, 0); }
esp_err_t media_mgr_pdf_prev(void) { return send_cmd(MCMD_PDF_PREV, NULL, 0); }
esp_err_t media_mgr_pdf_goto(uint32_t p1) { return send_cmd(MCMD_PDF_GOTO, NULL, p1 > 0 ? (int32_t)(p1 - 1) : 0); }
esp_err_t media_mgr_open_gif(const char *filename) { return send_cmd(MCMD_OPEN_GIF, filename, 0); }
esp_err_t media_mgr_gif_play(void) { return send_cmd(MCMD_GIF_PLAY, NULL, 0); }
esp_err_t media_mgr_gif_pause(void) { return send_cmd(MCMD_GIF_PAUSE, NULL, 0); }
esp_err_t media_mgr_gif_restart(void) { return send_cmd(MCMD_GIF_RESTART, NULL, 0); }
esp_err_t media_mgr_stop(void) { return send_cmd(MCMD_STOP, NULL, 0); }

void media_mgr_get_status(media_status_t *out)
{
    if (out) *out = s_st;
}
