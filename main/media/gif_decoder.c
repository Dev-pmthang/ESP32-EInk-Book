#include "gif_decoder.h"
#include "mem_mgr.h"
#include "epd_ssd1681.h"
#include <string.h>
#include <stdlib.h>
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "gif_dec";

static inline uint8_t rgb_to_gray(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint8_t)((77U * r + 150U * g + 29U * b) >> 8);
}

static bool read_u16(FILE *fp, uint16_t *v)
{
    uint8_t b[2];
    if (fread(b, 1, 2, fp) != 2) return false;
    *v = (uint16_t)(b[0] | (b[1] << 8));
    return true;
}

static void skip_subblocks(FILE *fp)
{
    uint8_t sz = 0;
    while (fread(&sz, 1, 1, fp) == 1 && sz > 0) {
        fseek(fp, sz, SEEK_CUR);
    }
}

esp_err_t gif_dec_open(gif_decoder_t *dec, const char *path)
{
    if (!dec || !path) return ESP_ERR_INVALID_ARG;
    memset(dec, 0, sizeof(*dec));

    dec->fp = fopen(path, "rb");
    if (!dec->fp) {
        ESP_LOGE(TAG, "Cannot open GIF: %s", path);
        return ESP_ERR_NOT_FOUND;
    }

    char hdr[6];
    if (fread(hdr, 1, 6, dec->fp) != 6 ||
        (memcmp(hdr, "GIF87a", 6) != 0 && memcmp(hdr, "GIF89a", 6) != 0)) {
        gif_dec_close(dec);
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t packed = 0, aspect = 0;
    if (!read_u16(dec->fp, &dec->width) || !read_u16(dec->fp, &dec->height) ||
        fread(&packed, 1, 1, dec->fp) != 1 ||
        fread(&dec->bg_index, 1, 1, dec->fp) != 1 ||
        fread(&aspect, 1, 1, dec->fp) != 1) {
        gif_dec_close(dec);
        return ESP_FAIL;
    }

    if (dec->width == 0 || dec->height == 0 || dec->width > 2048 || dec->height > 2048) {
        ESP_LOGE(TAG, "Unsupported GIF dimensions: %ux%u", dec->width, dec->height);
        gif_dec_close(dec);
        return ESP_ERR_NOT_SUPPORTED;
    }

    dec->has_gct = (packed & 0x80) != 0;
    if (dec->has_gct) {
        dec->gct_size = (uint16_t)(1U << ((packed & 0x07) + 1));
        if (fread(dec->gct, 3, dec->gct_size, dec->fp) != dec->gct_size) {
            gif_dec_close(dec);
            return ESP_FAIL;
        }
    }

    dec->first_frame_offset = ftell(dec->fp);
    dec->canvas_gray = mem_alloc_psram((size_t)dec->width * dec->height, true);
    dec->lzw_prefix  = mem_alloc_psram(4096 * sizeof(uint16_t), true);
    dec->lzw_suffix  = mem_alloc_psram(4096, true);
    dec->lzw_stack   = mem_alloc_psram(4096, true);

    if (!dec->canvas_gray || !dec->lzw_prefix || !dec->lzw_suffix || !dec->lzw_stack) {
        gif_dec_close(dec);
        return ESP_ERR_NO_MEM;
    }

    dec->bg_gray = dec->has_gct ? rgb_to_gray(dec->gct[dec->bg_index][0],
                                              dec->gct[dec->bg_index][1],
                                              dec->gct[dec->bg_index][2]) : 255;
    memset(dec->canvas_gray, dec->bg_gray, (size_t)dec->width * dec->height);
    ESP_LOGI(TAG, "Opened GIF %s (%ux%u, gct=%u)", path, dec->width, dec->height, dec->gct_size);
    return ESP_OK;
}

void gif_dec_close(gif_decoder_t *dec)
{
    if (!dec) return;
    if (dec->fp) fclose(dec->fp);
    if (dec->canvas_gray) free(dec->canvas_gray);
    if (dec->lzw_prefix) free(dec->lzw_prefix);
    if (dec->lzw_suffix) free(dec->lzw_suffix);
    if (dec->lzw_stack) free(dec->lzw_stack);
    memset(dec, 0, sizeof(*dec));
}

esp_err_t gif_dec_rewind(gif_decoder_t *dec)
{
    if (!dec || !dec->fp) return ESP_ERR_INVALID_STATE;
    fseek(dec->fp, dec->first_frame_offset, SEEK_SET);
    dec->frame_index = 0;
    dec->prev_disposal = 0;
    memset(dec->canvas_gray, dec->bg_gray, (size_t)dec->width * dec->height);
    return ESP_OK;
}

typedef struct {
    FILE   *fp;
    uint8_t buf[256];
    uint8_t len;
    uint8_t pos;
    uint32_t bit_buf;
    int      bit_cnt;
    bool     eof;
} lzw_stream_t;

static int lzw_next_code(lzw_stream_t *s, int code_size)
{
    while (s->bit_cnt < code_size) {
        if (s->pos >= s->len) {
            uint8_t blk_len = 0;
            if (fread(&blk_len, 1, 1, s->fp) != 1 || blk_len == 0) {
                s->eof = true;
                return -1;
            }
            if (fread(s->buf, 1, blk_len, s->fp) != blk_len) {
                s->eof = true;
                return -1;
            }
            s->len = blk_len;
            s->pos = 0;
        }
        s->bit_buf |= ((uint32_t)s->buf[s->pos++]) << s->bit_cnt;
        s->bit_cnt += 8;
    }
    int mask = (1 << code_size) - 1;
    int code = (int)(s->bit_buf & mask);
    s->bit_buf >>= code_size;
    s->bit_cnt -= code_size;
    return code;
}

static void scale_to_epd(const uint8_t *src, uint16_t sw, uint16_t sh, uint8_t *dst_200x200)
{
    for (int y = 0; y < EPD_H; y++) {
        uint16_t sy = (uint16_t)((uint32_t)y * sh / EPD_H);
        const uint8_t *srow = src + (size_t)sy * sw;
        uint8_t *drow = dst_200x200 + (size_t)y * EPD_W;
        for (int x = 0; x < EPD_W; x++) {
            uint16_t sx = (uint16_t)((uint32_t)x * sw / EPD_W);
            drow[x] = srow[sx];
        }
    }
}

esp_err_t gif_dec_next_frame(gif_decoder_t *dec, uint8_t *out_gray_200x200)
{
    if (!dec || !dec->fp || !out_gray_200x200) return ESP_ERR_INVALID_ARG;

    int64_t t0 = esp_timer_get_time();
    dec->has_trans = false;
    dec->disposal = 0;
    dec->delay_ms = 100;

    uint8_t block_id = 0;
    while (fread(&block_id, 1, 1, dec->fp) == 1) {
        if (block_id == 0x3B) {
            return ESP_ERR_NOT_FOUND; /* Trailer / End of GIF */
        }
        if (block_id == 0x21) {
            uint8_t label = 0;
            if (fread(&label, 1, 1, dec->fp) != 1) return ESP_FAIL;
            if (label == 0xF9) {
                uint8_t gce[6];
                if (fread(gce, 1, 6, dec->fp) != 6) return ESP_FAIL;
                /* gce[0] = 4, gce[1] = packed, gce[2..3] = delay(10ms), gce[4] = trans, gce[5] = 0 */
                dec->disposal = (gce[1] >> 2) & 0x07;
                dec->has_trans = (gce[1] & 0x01) != 0;
                uint16_t d10 = (uint16_t)(gce[2] | (gce[3] << 8));
                dec->delay_ms = (d10 == 0) ? 100 : (uint16_t)(d10 * 10);
                dec->trans_index = gce[4];
            } else {
                skip_subblocks(dec->fp);
            }
            continue;
        }
        if (block_id != 0x2C) {
            return ESP_FAIL;
        }

        /* Image Descriptor */
        uint16_t ix = 0, iy = 0, iw = 0, ih = 0;
        uint8_t ipacked = 0;
        if (!read_u16(dec->fp, &ix) || !read_u16(dec->fp, &iy) ||
            !read_u16(dec->fp, &iw) || !read_u16(dec->fp, &ih) ||
            fread(&ipacked, 1, 1, dec->fp) != 1) {
            return ESP_FAIL;
        }

        /* Apply previous frame's disposal=2 (restore to background) before drawing new frame */
        if (dec->prev_disposal == 2) {
            for (uint16_t dy = 0; dy < dec->prev_ih; dy++) {
                uint16_t gy = dec->prev_iy + dy;
                if (gy >= dec->height) break;
                for (uint16_t dx = 0; dx < dec->prev_iw; dx++) {
                    uint16_t gx = dec->prev_ix + dx;
                    if (gx >= dec->width) break;
                    dec->canvas_gray[(size_t)gy * dec->width + gx] = dec->bg_gray;
                }
            }
        }
        dec->prev_ix = ix;
        dec->prev_iy = iy;
        dec->prev_iw = iw;
        dec->prev_ih = ih;
        dec->prev_disposal = dec->disposal;

        bool interlaced = (ipacked & 0x40) != 0;
        bool has_lct = (ipacked & 0x80) != 0;
        uint8_t lct[256][3];
        uint8_t (*pal)[3] = dec->gct;
        if (has_lct) {
            uint16_t lct_sz = (uint16_t)(1U << ((ipacked & 0x07) + 1));
            if (fread(lct, 3, lct_sz, dec->fp) != lct_sz) return ESP_FAIL;
            pal = lct;
        }

        uint8_t min_code = 0;
        if (fread(&min_code, 1, 1, dec->fp) != 1 || min_code < 2 || min_code > 8) {
            return ESP_FAIL;
        }

        int clear_code = 1 << min_code;
        int eoi_code = clear_code + 1;
        int code_size = min_code + 1;
        int next_code = eoi_code + 1;
        int first_code = -1, old_code = -1;

        for (int i = 0; i < clear_code; i++) {
            dec->lzw_prefix[i] = 0;
            dec->lzw_suffix[i] = (uint8_t)i;
        }

        lzw_stream_t st = { .fp = dec->fp };
        uint32_t px_idx = 0;
        uint32_t total_px = (uint32_t)iw * ih;

        static const uint8_t ilace_start[4] = { 0, 4, 2, 1 };
        static const uint8_t ilace_step[4]  = { 8, 8, 4, 2 };
        int pass = 0;
        int il_y = 0;

        while (px_idx < total_px) {
            int code = lzw_next_code(&st, code_size);
            if (code < 0 || code == eoi_code) break;
            if (code == clear_code) {
                code_size = min_code + 1;
                next_code = eoi_code + 1;
                old_code = -1;
                continue;
            }

            int in_code = code;
            int sp = 0;
            if (code >= next_code) {
                if (old_code < 0) break;
                dec->lzw_stack[sp++] = (uint8_t)first_code;
                code = old_code;
            }
            while (code >= clear_code && sp < 4095) {
                dec->lzw_stack[sp++] = dec->lzw_suffix[code];
                code = dec->lzw_prefix[code];
            }
            first_code = dec->lzw_suffix[code];
            dec->lzw_stack[sp++] = (uint8_t)first_code;

            if (old_code >= 0 && next_code < 4096) {
                dec->lzw_prefix[next_code] = (uint16_t)old_code;
                dec->lzw_suffix[next_code] = (uint8_t)first_code;
                next_code++;
                if (next_code == (1 << code_size) && code_size < 12) {
                    code_size++;
                }
            }
            old_code = in_code;

            while (sp > 0 && px_idx < total_px) {
                uint8_t color_idx = dec->lzw_stack[--sp];
                uint16_t lx = (uint16_t)(px_idx % iw);
                uint16_t ly;
                if (!interlaced) {
                    ly = (uint16_t)(px_idx / iw);
                } else {
                    ly = (uint16_t)il_y;
                    if (lx == iw - 1) {
                        il_y += ilace_step[pass];
                        while (il_y >= ih && pass < 3) {
                            pass++;
                            il_y = ilace_start[pass];
                        }
                    }
                }
                if (!dec->has_trans || color_idx != dec->trans_index) {
                    uint16_t gx = ix + lx;
                    uint16_t gy = iy + ly;
                    if (gx < dec->width && gy < dec->height) {
                        dec->canvas_gray[(size_t)gy * dec->width + gx] =
                            rgb_to_gray(pal[color_idx][0], pal[color_idx][1], pal[color_idx][2]);
                    }
                }
                px_idx++;
            }
            if ((px_idx & 0xFFF) == 0) vTaskDelay(1); /* Yield for watchdog */
        }

        if (!st.eof) {
            skip_subblocks(dec->fp);
        }

        scale_to_epd(dec->canvas_gray, dec->width, dec->height, out_gray_200x200);
        dec->frame_index++;
        dec->last_decode_us = (uint32_t)(esp_timer_get_time() - t0);
        return ESP_OK;
    }

    return ESP_ERR_NOT_FOUND;
}
