#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool   psram_available;
    size_t psram_total;
    size_t psram_free;
    size_t psram_min_free;
    size_t psram_largest_block;

    size_t sram_total;
    size_t sram_free;
    size_t sram_min_free;
    size_t sram_largest_block;
} mem_stats_t;

/**
 * @brief Initialize memory manager and pre-allocate reusable DMA/PSRAM pools.
 */
esp_err_t mem_mgr_init(void);

/**
 * @brief Allocate from PSRAM (falls back to internal SRAM only if PSRAM unavailable and allow_fallback is true).
 */
void *mem_alloc_psram(size_t size, bool allow_fallback);

/**
 * @brief Allocate DMA-capable, 4-byte aligned internal SRAM buffer.
 */
void *mem_alloc_dma(size_t size);

/**
 * @brief Get reusable pre-allocated DMA TX buffer for EPD (5000 bytes, internal DMA SRAM).
 */
uint8_t *mem_get_epd_dma_buf(size_t *out_size);

/**
 * @brief Get reusable 8-bit grayscale canvas (200x200 = 40,000 bytes, PSRAM).
 */
uint8_t *mem_get_gray_canvas(size_t *out_size);

/**
 * @brief Get reusable PDF decompression buffer (256 KB, PSRAM).
 */
uint8_t *mem_get_pdf_work_buf(size_t *out_size);

/**
 * @brief Get current Internal SRAM and PSRAM statistics.
 */
void mem_mgr_get_stats(mem_stats_t *stats);

#ifdef __cplusplus
}
#endif
