#include "display_mgr.h"
#include "mem_mgr.h"
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "esp_log.h"

static const char *TAG = "display_mgr";

typedef enum {
    MSG_FRAME_1BIT = 0,
    MSG_STATUS_TEXT,
    MSG_SLEEP,
} disp_msg_type_t;

typedef struct {
    disp_msg_type_t     type;
    disp_refresh_mode_t mode;
    uint8_t            *fb_psram;  /* PSRAM-backed 5000-byte staging copy */
    char                title[28];
    char                line1[32];
    char                line2[32];
    char                line3[32];
} disp_msg_t;

/* 4x4 Bayer ordered dithering matrix scaled to 0..255 */
static const uint8_t kBayer4x4[4][4] = {
    {  15, 135,  45, 165 },
    { 195,  75, 225, 105 },
    {  60, 180,  30, 150 },
    { 240, 120, 210,  90 }
};

static QueueHandle_t     s_queue = NULL;
static SemaphoreHandle_t s_render_lock = NULL;
static volatile bool     s_busy = false;
static uint8_t          *s_1bit_staging = NULL;

static void display_task(void *arg)
{
    ESP_LOGI(TAG, "Display Manager task started on core %d", xPortGetCoreID());
    disp_msg_t msg;

    for (;;) {
        if (xQueueReceive(s_queue, &msg, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        s_busy = true;
        xSemaphoreTake(s_render_lock, portMAX_DELAY);

        if (msg.type == MSG_FRAME_1BIT && msg.fb_psram) {
            epd_blit_1bit(msg.fb_psram);
            if (msg.mode == DISP_REFRESH_FULL) {
                epd_display_full();
            } else {
                epd_display_partial();
            }
        } else if (msg.type == MSG_STATUS_TEXT) {
            epd_clear(EPD_COLOR_WHITE);
            epd_draw_round_rect(6, 6, 188, 188, 8, EPD_COLOR_BLACK);
            epd_fill_round_rect(12, 12, 176, 28, 6, EPD_COLOR_BLACK);
            epd_draw_text_centered(19, msg.title, 2, EPD_COLOR_WHITE);
            epd_draw_text_centered(64, msg.line1, 1, EPD_COLOR_BLACK);
            epd_draw_text_centered(94, msg.line2, 1, EPD_COLOR_BLACK);
            epd_draw_text_centered(124, msg.line3, 1, EPD_COLOR_BLACK);
            if (msg.mode == DISP_REFRESH_FULL) {
                epd_display_full();
            } else {
                epd_display_partial();
            }
        } else if (msg.type == MSG_SLEEP) {
            epd_sleep();
        }

        xSemaphoreGive(s_render_lock);
        s_busy = false;
    }
}

esp_err_t display_mgr_init(void)
{
    ESP_ERROR_CHECK(epd_init());
    epd_set_rotation(0);

    s_1bit_staging = mem_alloc_psram(EPD_BUF_SIZE, true);
    if (!s_1bit_staging) {
        return ESP_ERR_NO_MEM;
    }

    s_queue = xQueueCreate(4, sizeof(disp_msg_t));
    s_render_lock = xSemaphoreCreateMutex();
    if (!s_queue || !s_render_lock) {
        return ESP_ERR_NO_MEM;
    }

    BaseType_t ok = xTaskCreatePinnedToCore(
        display_task, "display_mgr", 4096, NULL, 5, NULL, 1);
    return (ok == pdPASS) ? ESP_OK : ESP_FAIL;
}

esp_err_t display_mgr_submit_1bit(const uint8_t *fb_1bit, disp_refresh_mode_t mode, uint32_t wait_ms)
{
    if (!fb_1bit || !s_queue) return ESP_ERR_INVALID_ARG;
    xSemaphoreTake(s_render_lock, pdMS_TO_TICKS(wait_ms));
    memcpy(s_1bit_staging, fb_1bit, EPD_BUF_SIZE);
    xSemaphoreGive(s_render_lock);

    disp_msg_t msg = {
        .type = MSG_FRAME_1BIT,
        .mode = mode,
        .fb_psram = s_1bit_staging,
    };
    if (xQueueSend(s_queue, &msg, pdMS_TO_TICKS(wait_ms)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t display_mgr_submit_gray8(const uint8_t *gray_200x200, disp_dither_mode_t dither,
                                   disp_refresh_mode_t mode, uint32_t wait_ms)
{
    if (!gray_200x200 || !s_1bit_staging) return ESP_ERR_INVALID_ARG;

    xSemaphoreTake(s_render_lock, portMAX_DELAY);
    memset(s_1bit_staging, 0xFF, EPD_BUF_SIZE);

    for (int y = 0; y < EPD_H; y++) {
        const uint8_t *src = gray_200x200 + y * EPD_W;
        uint8_t *dst = s_1bit_staging + y * EPD_STRIDE;
        for (int x = 0; x < EPD_W; x++) {
            uint8_t val = src[x];
            uint8_t thresh = (dither == DISP_DITHER_BAYER4X4) ? kBayer4x4[y & 3][x & 3] : 128;
            if (val < thresh) {
                dst[x >> 3] &= (uint8_t)~(0x80U >> (x & 7)); /* Black = 0 */
            }
        }
    }
    xSemaphoreGive(s_render_lock);

    disp_msg_t msg = {
        .type = MSG_FRAME_1BIT,
        .mode = mode,
        .fb_psram = s_1bit_staging,
    };
    if (xQueueSend(s_queue, &msg, pdMS_TO_TICKS(wait_ms)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t display_mgr_show_status(const char *title, const char *line1, const char *line2,
                                  const char *line3, bool full_refresh)
{
    if (!s_queue) return ESP_ERR_INVALID_STATE;
    disp_msg_t msg = {
        .type = MSG_STATUS_TEXT,
        .mode = full_refresh ? DISP_REFRESH_FULL : DISP_REFRESH_PARTIAL,
    };
    if (title) snprintf(msg.title, sizeof(msg.title), "%s", title);
    if (line1) snprintf(msg.line1, sizeof(msg.line1), "%s", line1);
    if (line2) snprintf(msg.line2, sizeof(msg.line2), "%s", line2);
    if (line3) snprintf(msg.line3, sizeof(msg.line3), "%s", line3);
    return (xQueueSend(s_queue, &msg, pdMS_TO_TICKS(200)) == pdTRUE) ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t display_mgr_sleep(void)
{
    if (!s_queue) return ESP_ERR_INVALID_STATE;
    disp_msg_t msg = { .type = MSG_SLEEP };
    return (xQueueSend(s_queue, &msg, pdMS_TO_TICKS(100)) == pdTRUE) ? ESP_OK : ESP_ERR_TIMEOUT;
}

bool display_mgr_is_busy(void)
{
    return s_busy;
}

void display_mgr_get_perf(epd_perf_t *perf)
{
    epd_get_perf(perf);
}
