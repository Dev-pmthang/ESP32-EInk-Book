#include "mem_mgr.h"
#include "esp_heap_caps.h"
#include "esp_psram.h"
#include "esp_log.h"

static const char *TAG = "mem_mgr";

#define EPD_DMA_POOL_SIZE   (5000)
#define GRAY_CANVAS_SIZE    (200 * 200)
#define PDF_WORK_POOL_SIZE  (256 * 1024)

static uint8_t *s_epd_dma_buf  = NULL;
static uint8_t *s_gray_canvas  = NULL;
static uint8_t *s_pdf_work_buf = NULL;
static bool     s_psram_ok     = false;

esp_err_t mem_mgr_init(void)
{
    s_psram_ok = esp_psram_is_initialized();
    if (s_psram_ok) {
        ESP_LOGI(TAG, "PSRAM initialized: total=%u bytes, free=%u bytes",
                 (unsigned)esp_psram_get_size(),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    } else {
        ESP_LOGW(TAG, "PSRAM NOT initialized! Falling back to internal SRAM where possible.");
    }

    s_epd_dma_buf = mem_alloc_dma(EPD_DMA_POOL_SIZE);
    if (!s_epd_dma_buf) {
        ESP_LOGE(TAG, "Failed to allocate EPD DMA buffer (%d bytes)", EPD_DMA_POOL_SIZE);
        return ESP_ERR_NO_MEM;
    }

    s_gray_canvas = mem_alloc_psram(GRAY_CANVAS_SIZE, true);
    if (!s_gray_canvas) {
        ESP_LOGE(TAG, "Failed to allocate gray canvas (%d bytes)", GRAY_CANVAS_SIZE);
        return ESP_ERR_NO_MEM;
    }

    s_pdf_work_buf = mem_alloc_psram(PDF_WORK_POOL_SIZE, false);
    if (!s_pdf_work_buf) {
        /* Fallback to smaller 32KB buffer if PSRAM is unavailable */
        s_pdf_work_buf = heap_caps_malloc(32 * 1024, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        ESP_LOGW(TAG, "Using fallback 32KB PDF work buffer in SRAM");
    }

    mem_stats_t st;
    mem_mgr_get_stats(&st);
    ESP_LOGI(TAG, "Memory pools ready | SRAM free=%u (min=%u) | PSRAM free=%u",
             (unsigned)st.sram_free, (unsigned)st.sram_min_free, (unsigned)st.psram_free);
    return ESP_OK;
}

void *mem_alloc_psram(size_t size, bool allow_fallback)
{
    if (s_psram_ok) {
        size_t free_psram = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
        if (free_psram >= size) {
            void *p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (p) return p;
        }
        ESP_LOGW(TAG, "PSRAM alloc failed for %u bytes (largest block=%u)",
                 (unsigned)size, (unsigned)free_psram);
    }
    if (allow_fallback) {
        return heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    return NULL;
}

void *mem_alloc_dma(size_t size)
{
    size_t aligned = (size + 3U) & ~3U;
    size_t free_dma = heap_caps_get_largest_free_block(MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (free_dma < aligned) {
        ESP_LOGE(TAG, "Insufficient DMA SRAM for %u bytes (largest=%u)",
                 (unsigned)aligned, (unsigned)free_dma);
        return NULL;
    }
    return heap_caps_aligned_alloc(4, aligned, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
}

uint8_t *mem_get_epd_dma_buf(size_t *out_size)
{
    if (out_size) *out_size = EPD_DMA_POOL_SIZE;
    return s_epd_dma_buf;
}

uint8_t *mem_get_gray_canvas(size_t *out_size)
{
    if (out_size) *out_size = GRAY_CANVAS_SIZE;
    return s_gray_canvas;
}

uint8_t *mem_get_pdf_work_buf(size_t *out_size)
{
    if (out_size) *out_size = s_psram_ok ? PDF_WORK_POOL_SIZE : (32 * 1024);
    return s_pdf_work_buf;
}

void mem_mgr_get_stats(mem_stats_t *stats)
{
    if (!stats) return;
    stats->psram_available     = s_psram_ok;
    stats->psram_total         = s_psram_ok ? esp_psram_get_size() : 0;
    stats->psram_free          = s_psram_ok ? heap_caps_get_free_size(MALLOC_CAP_SPIRAM) : 0;
    stats->psram_min_free      = s_psram_ok ? heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM) : 0;
    stats->psram_largest_block = s_psram_ok ? heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) : 0;

    stats->sram_total         = heap_caps_get_total_size(MALLOC_CAP_INTERNAL);
    stats->sram_free          = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    stats->sram_min_free      = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL);
    stats->sram_largest_block = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
}
