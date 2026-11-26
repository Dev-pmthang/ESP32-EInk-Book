#pragma once

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    FILE    *fp;
    uint16_t width;
    uint16_t height;
    uint8_t  bg_index;
    bool     has_gct;
    uint16_t gct_size;
    uint8_t  gct[256][3];

    /* Per-frame state */
    bool     has_trans;
    uint8_t  trans_index;
    uint8_t  disposal;
    uint8_t  bg_gray;
    uint16_t prev_ix, prev_iy, prev_iw, prev_ih;
    uint8_t  prev_disposal;
    uint16_t delay_ms;
    uint32_t frame_index;
    long     first_frame_offset;

    /* PSRAM buffers */
    uint8_t *canvas_gray;   /* width * height (or scaled directly) */
    uint16_t *lzw_prefix;   /* 4096 entries */
    uint8_t  *lzw_suffix;   /* 4096 entries */
    uint8_t  *lzw_stack;    /* 4096 entries */
    uint32_t last_decode_us;
} gif_decoder_t;

esp_err_t gif_dec_open(gif_decoder_t *dec, const char *path);
void      gif_dec_close(gif_decoder_t *dec);
esp_err_t gif_dec_rewind(gif_decoder_t *dec);

/**
 * @brief Decode next GIF frame and scale/convert into 200x200 8-bit grayscale output buffer.
 * @return ESP_OK on frame decoded, ESP_ERR_NOT_FOUND on end-of-GIF (caller can rewind).
 */
esp_err_t gif_dec_next_frame(gif_decoder_t *dec, uint8_t *out_gray_200x200);

#ifdef __cplusplus
}
#endif
