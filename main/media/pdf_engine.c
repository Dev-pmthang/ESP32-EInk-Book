#include "pdf_engine.h"
#include "mem_mgr.h"
#include "epd_ssd1681.h"
#include <string.h>
#include <stdlib.h>
#include <ctype.h>
#include "miniz.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "pdf_engine";

/* Compact 5x7 font subset referenced via epd_ssd1681-compatible pixel drawing into 1-bit FB */
static const uint8_t kPdfFont5x7[95][5] = {
    {0x00,0x00,0x00,0x00,0x00}, {0x00,0x00,0x5F,0x00,0x00}, {0x00,0x07,0x00,0x07,0x00},
    {0x14,0x7F,0x14,0x7F,0x14}, {0x24,0x2A,0x7F,0x2A,0x12}, {0x23,0x13,0x08,0x64,0x62},
    {0x36,0x49,0x55,0x22,0x50}, {0x00,0x05,0x03,0x00,0x00}, {0x00,0x1C,0x22,0x41,0x00},
    {0x00,0x41,0x22,0x1C,0x00}, {0x14,0x08,0x3E,0x08,0x14}, {0x08,0x08,0x3E,0x08,0x08},
    {0x00,0x50,0x30,0x00,0x00}, {0x08,0x08,0x08,0x08,0x08}, {0x00,0x60,0x60,0x00,0x00},
    {0x20,0x10,0x08,0x04,0x02}, {0x3E,0x51,0x49,0x45,0x3E}, {0x00,0x42,0x7F,0x40,0x00},
    {0x42,0x61,0x51,0x49,0x46}, {0x21,0x41,0x45,0x4B,0x31}, {0x18,0x14,0x12,0x7F,0x10},
    {0x27,0x45,0x45,0x45,0x39}, {0x3C,0x4A,0x49,0x49,0x30}, {0x01,0x71,0x09,0x05,0x03},
    {0x36,0x49,0x49,0x49,0x36}, {0x06,0x49,0x49,0x29,0x1E}, {0x00,0x36,0x36,0x00,0x00},
    {0x00,0x56,0x36,0x00,0x00}, {0x08,0x14,0x22,0x41,0x00}, {0x14,0x14,0x14,0x14,0x14},
    {0x00,0x41,0x22,0x14,0x08}, {0x02,0x01,0x51,0x09,0x06}, {0x32,0x49,0x79,0x41,0x3E},
    {0x7E,0x11,0x11,0x11,0x7E}, {0x7F,0x49,0x49,0x49,0x36}, {0x3E,0x41,0x41,0x41,0x22},
    {0x7F,0x41,0x41,0x22,0x1C}, {0x7F,0x49,0x49,0x49,0x41}, {0x7F,0x09,0x09,0x09,0x01},
    {0x3E,0x41,0x49,0x49,0x7A}, {0x7F,0x08,0x08,0x08,0x7F}, {0x00,0x41,0x7F,0x41,0x00},
    {0x20,0x40,0x41,0x3F,0x01}, {0x7F,0x08,0x14,0x22,0x41}, {0x7F,0x40,0x40,0x40,0x40},
    {0x7F,0x02,0x0C,0x02,0x7F}, {0x7F,0x04,0x08,0x10,0x7F}, {0x3E,0x41,0x41,0x41,0x3E},
    {0x7F,0x09,0x09,0x09,0x06}, {0x3E,0x41,0x51,0x21,0x5E}, {0x7F,0x09,0x19,0x29,0x46},
    {0x46,0x49,0x49,0x49,0x31}, {0x01,0x01,0x7F,0x01,0x01}, {0x3F,0x40,0x40,0x40,0x3F},
    {0x1F,0x20,0x40,0x20,0x1F}, {0x3F,0x40,0x38,0x40,0x3F}, {0x63,0x14,0x08,0x14,0x63},
    {0x07,0x08,0x70,0x08,0x07}, {0x61,0x51,0x49,0x45,0x43}, {0x00,0x7F,0x41,0x41,0x00},
    {0x02,0x04,0x08,0x10,0x20}, {0x00,0x41,0x41,0x7F,0x00}, {0x04,0x02,0x01,0x02,0x04},
    {0x40,0x40,0x40,0x40,0x40}, {0x00,0x01,0x02,0x04,0x00}, {0x20,0x54,0x54,0x54,0x78},
    {0x7F,0x48,0x44,0x44,0x38}, {0x38,0x44,0x44,0x44,0x20}, {0x38,0x44,0x44,0x48,0x7F},
    {0x38,0x54,0x54,0x54,0x18}, {0x08,0x7E,0x09,0x01,0x02}, {0x0C,0x52,0x52,0x52,0x3E},
    {0x7F,0x08,0x04,0x04,0x78}, {0x00,0x44,0x7D,0x40,0x00}, {0x20,0x40,0x44,0x3D,0x00},
    {0x7F,0x10,0x28,0x44,0x00}, {0x00,0x41,0x7F,0x40,0x00}, {0x7C,0x04,0x18,0x04,0x78},
    {0x7C,0x08,0x04,0x04,0x78}, {0x38,0x44,0x44,0x44,0x38}, {0x7C,0x14,0x14,0x14,0x08},
    {0x08,0x14,0x14,0x18,0x7C}, {0x7C,0x08,0x04,0x04,0x08}, {0x48,0x54,0x54,0x54,0x20},
    {0x04,0x3F,0x44,0x40,0x20}, {0x3C,0x40,0x40,0x20,0x7C}, {0x1C,0x20,0x40,0x20,0x1C},
    {0x3C,0x40,0x30,0x40,0x3C}, {0x44,0x28,0x10,0x28,0x44}, {0x0C,0x50,0x50,0x50,0x3C},
    {0x44,0x64,0x54,0x4C,0x44}, {0x00,0x08,0x36,0x41,0x00}, {0x00,0x00,0x7F,0x00,0x00},
    {0x00,0x41,0x36,0x08,0x00}, {0x08,0x04,0x08,0x10,0x08}
};

static inline void fb_put_px(uint8_t *fb, int x, int y, bool white)
{
    if (x < 0 || x >= EPD_W || y < 0 || y >= EPD_H) return;
    size_t idx = (size_t)y * EPD_STRIDE + (size_t)(x >> 3);
    uint8_t mask = (uint8_t)(0x80U >> (x & 7));
    if (white) fb[idx] |= mask;
    else       fb[idx] &= (uint8_t)~mask;
}

static void fb_fill_rect(uint8_t *fb, int x, int y, int w, int h, bool white)
{
    for (int dy = 0; dy < h; dy++) {
        for (int dx = 0; dx < w; dx++) fb_put_px(fb, x + dx, y + dy, white);
    }
}

static void fb_draw_char(uint8_t *fb, int x, int y, char c, bool white)
{
    uint8_t ch = (uint8_t)c;
    if (ch < 0x20 || ch > 0x7E) ch = '?';
    const uint8_t *g = kPdfFont5x7[ch - 0x20];
    for (int gx = 0; gx < 5; gx++) {
        uint8_t bits = g[gx];
        for (int gy = 0; gy < 7; gy++) {
            if (bits & (1U << gy)) fb_put_px(fb, x + gx, y + gy, white);
        }
    }
}

static void fb_draw_str(uint8_t *fb, int x, int y, const char *s, bool white)
{
    for (int i = 0; s[i] != '\0' && x + i * 6 < EPD_W - 4; i++) {
        fb_draw_char(fb, x + i * 6, y, s[i], white);
    }
}

static long find_obj_offset(const pdf_doc_t *doc, uint32_t obj_num)
{
    for (uint32_t i = 0; i < doc->xref_count; i++) {
        if (doc->xref[i].obj_num == obj_num) return doc->xref[i].offset;
    }
    return -1;
}

/* Helper to match "/Type" followed by optional whitespace and "/Page" (not "/Pages") */
static char *find_type_page(char *buf)
{
    char *p = buf;
    while ((p = strstr(p, "/Type")) != NULL) {
        char *q = p + 5;
        while (*q == ' ' || *q == '\t' || *q == '\r' || *q == '\n') q++;
        if (strncmp(q, "/Page", 5) == 0 && q[5] != 's' && !isalnum((unsigned char)q[5])) {
            return p;
        }
        p += 5;
    }
    return NULL;
}

/* Scan file in 4KB chunks to index "N 0 obj" and "/Type /Page" (works for all PDFs without full-file RAM) */
static esp_err_t index_pdf_objects(pdf_doc_t *doc)
{
    doc->xref = mem_alloc_psram(4096 * sizeof(pdf_obj_loc_t), true);
    doc->page_objs = mem_alloc_psram(PDF_MAX_PAGES * sizeof(uint32_t), true);
    if (!doc->xref || !doc->page_objs) return ESP_ERR_NO_MEM;

    const size_t CHUNK = 4096;
    const size_t OVERLAP = 64;
    uint8_t *buf = mem_alloc_psram(CHUNK + OVERLAP + 1, true);
    if (!buf) return ESP_ERR_NO_MEM;

    fseek(doc->fp, 0, SEEK_SET);
    long pos = 0;
    size_t carry = 0;
    uint32_t current_obj = 0;

    while (pos < doc->file_size) {
        size_t n = fread(buf + carry, 1, CHUNK, doc->fp);
        if (n == 0) break;
        size_t total = carry + n;
        buf[total] = '\0';

        char *p = (char *)buf;
        char *end = (char *)buf + total;

        while (p < end) {
            char *obj_kw = strstr(p, " obj");
            char *page_kw = find_type_page(p);

            if (obj_kw && (!page_kw || obj_kw < page_kw)) {
                char *q = obj_kw;
                while (q > (char *)buf && (isdigit((unsigned char)q[-1]) || q[-1] == ' ')) q--;
                uint32_t onum = 0, ogen = 0;
                if (sscanf(q, "%lu %lu obj", (unsigned long *)&onum, (unsigned long *)&ogen) == 2 && onum > 0) {
                    long abs_off = pos - (long)carry + (long)(q - (char *)buf);
                    if (doc->xref_count < 4096) {
                        doc->xref[doc->xref_count].obj_num = onum;
                        doc->xref[doc->xref_count].offset = abs_off;
                        doc->xref_count++;
                    }
                    current_obj = onum;
                }
                p = obj_kw + 4;
            } else if (page_kw) {
                if (current_obj > 0 && doc->page_count < PDF_MAX_PAGES) {
                    if (doc->page_count == 0 || doc->page_objs[doc->page_count - 1] != current_obj) {
                        doc->page_objs[doc->page_count++] = current_obj;
                    }
                }
                p = page_kw + 10;
            } else {
                break;
            }
        }

        pos += (long)n;
        if (total > OVERLAP) {
            memmove(buf, buf + total - OVERLAP, OVERLAP);
            carry = OVERLAP;
        } else {
            carry = total;
        }
        vTaskDelay(1);
    }

    free(buf);
    ESP_LOGI(TAG, "Indexed %lu objects, %lu pages (size=%ld)",
             (unsigned long)doc->xref_count, (unsigned long)doc->page_count, doc->file_size);

    /* Fallback for PDF 1.5+ with compressed /ObjStm: allow opening as 1-page info view if valid %PDF- */
    if (doc->page_count == 0) {
        ESP_LOGW(TAG, "No uncompressed /Type /Page found (likely PDF 1.5+ /ObjStm); using 1-page fallback");
        doc->page_objs[0] = 0;
        doc->page_count = 1;
    }
    return ESP_OK;
}

esp_err_t pdf_open(pdf_doc_t *doc, const char *path)
{
    if (!doc || !path) return ESP_ERR_INVALID_ARG;
    memset(doc, 0, sizeof(*doc));

    doc->fp = fopen(path, "rb");
    if (!doc->fp) return ESP_ERR_NOT_FOUND;

    fseek(doc->fp, 0, SEEK_END);
    doc->file_size = ftell(doc->fp);
    fseek(doc->fp, 0, SEEK_SET);

    char hdr[8] = {0};
    if (fread(hdr, 1, 5, doc->fp) != 5 || memcmp(hdr, "%PDF-", 5) != 0) {
        pdf_close(doc);
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t err = index_pdf_objects(doc);
    if (err != ESP_OK) {
        pdf_close(doc);
        return err;
    }
    return ESP_OK;
}

void pdf_close(pdf_doc_t *doc)
{
    if (!doc) return;
    if (doc->fp) fclose(doc->fp);
    if (doc->xref) free(doc->xref);
    if (doc->page_objs) free(doc->page_objs);
    memset(doc, 0, sizeof(*doc));
}

uint32_t pdf_get_page_count(const pdf_doc_t *doc)
{
    return doc ? doc->page_count : 0;
}

/* Extract readable ASCII text from decompressed PDF content stream */
static size_t extract_pdf_text(const char *stream, size_t slen, char *out_txt, size_t max_out)
{
    size_t out_i = 0;
    bool in_str = false;
    bool escape = false;
    int paren_depth = 0;

    for (size_t i = 0; i < slen && out_i + 2 < max_out; i++) {
        char c = stream[i];
        if (!in_str) {
            if (c == '(') {
                in_str = true;
                paren_depth = 1;
            } else if (c == 'T' && i + 1 < slen && (stream[i + 1] == 'd' || stream[i + 1] == 'D' || stream[i + 1] == '*')) {
                if (out_i > 0 && out_txt[out_i - 1] != '\n') out_txt[out_i++] = '\n';
            }
        } else {
            if (escape) {
                if (c == 'n') out_txt[out_i++] = '\n';
                else if (c == 'r') {}
                else if (c == 't') out_txt[out_i++] = ' ';
                else if (c >= 0x20 && c <= 0x7E) out_txt[out_i++] = c;
                escape = false;
            } else if (c == '\\') {
                escape = true;
            } else if (c == '(') {
                paren_depth++;
                out_txt[out_i++] = c;
            } else if (c == ')') {
                paren_depth--;
                if (paren_depth <= 0) {
                    in_str = false;
                    if (out_i > 0 && out_txt[out_i - 1] != ' ' && out_txt[out_i - 1] != '\n') {
                        out_txt[out_i++] = ' ';
                    }
                } else {
                    out_txt[out_i++] = c;
                }
            } else if (c >= 0x20 && c <= 0x7E) {
                out_txt[out_i++] = c;
            }
        }
    }
    out_txt[out_i] = '\0';
    return out_i;
}

esp_err_t pdf_render_page(pdf_doc_t *doc, uint32_t page_idx, const char *title, uint8_t *out_fb_1bit)
{
    if (!doc || !doc->fp || !out_fb_1bit || page_idx >= doc->page_count) {
        return ESP_ERR_INVALID_ARG;
    }

    int64_t t0 = esp_timer_get_time();
    memset(out_fb_1bit, 0xFF, EPD_BUF_SIZE);

    /* Header bar */
    fb_fill_rect(out_fb_1bit, 0, 0, EPD_W, 14, false);
    char hdr[36];
    snprintf(hdr, sizeof(hdr), "%.20s %lu/%lu",
             title ? title : "PDF",
             (unsigned long)(page_idx + 1),
             (unsigned long)doc->page_count);
    fb_draw_str(out_fb_1bit, 4, 3, hdr, true);

    /* Read Page object to find /Contents */
    long page_off = (doc->page_objs[page_idx] > 0) ? find_obj_offset(doc, doc->page_objs[page_idx]) : -1;
    uint32_t content_obj = 0;
    if (page_off >= 0) {
        char pbuf[1024] = {0};
        fseek(doc->fp, page_off, SEEK_SET);
        fread(pbuf, 1, sizeof(pbuf) - 1, doc->fp);
        char *cp = strstr(pbuf, "/Contents");
        if (cp) {
            cp += 9;
            while (*cp && !isdigit((unsigned char)*cp)) cp++;
            content_obj = (uint32_t)strtoul(cp, NULL, 10);
        }
    }

    size_t work_sz = 0;
    uint8_t *work = mem_get_pdf_work_buf(&work_sz);
    char *text_out = (char *)work;
    size_t text_cap = (work_sz >= 64 * 1024) ? 16384 : 4096;
    text_out[0] = '\0';

    if (content_obj > 0) {
        long coff = find_obj_offset(doc, content_obj);
        if (coff >= 0 && work_sz >= 32 * 1024) {
            fseek(doc->fp, coff, SEEK_SET);
            char obj_hdr[512] = {0};
            size_t hn = fread(obj_hdr, 1, sizeof(obj_hdr) - 1, doc->fp);
            char *stream_kw = strstr(obj_hdr, "stream");
            if (stream_kw && hn > 0) {
                bool is_flate = (strstr(obj_hdr, "/FlateDecode") != NULL);
                long data_off = coff + (long)(stream_kw - obj_hdr) + 6;
                if (stream_kw[6] == '\r' && stream_kw[7] == '\n') data_off += 2;
                else if (stream_kw[6] == '\n' || stream_kw[6] == '\r') data_off += 1;

                uint8_t *in_buf = work + text_cap;
                size_t in_cap = (work_sz - text_cap) / 2;
                uint8_t *decomp_buf = in_buf + in_cap;
                size_t decomp_cap = work_sz - text_cap - in_cap;

                fseek(doc->fp, data_off, SEEK_SET);
                size_t rn = fread(in_buf, 1, in_cap - 1, doc->fp);
                in_buf[rn] = '\0';
                char *endstream = strstr((char *)in_buf, "endstream");
                size_t slen = endstream ? (size_t)(endstream - (char *)in_buf) : rn;

                if (is_flate && slen > 2) {
                    size_t out_len = tinfl_decompress_mem_to_mem(
                        decomp_buf, decomp_cap, in_buf, slen, TINFL_FLAG_PARSE_ZLIB_HEADER);
                    if (out_len != TINFL_DECOMPRESS_MEM_TO_MEM_FAILED) {
                        extract_pdf_text((const char *)decomp_buf, out_len, text_out, text_cap);
                    } else {
                        snprintf(text_out, text_cap, "[Stream decode error on page %lu]",
                                 (unsigned long)(page_idx + 1));
                    }
                } else {
                    extract_pdf_text((const char *)in_buf, slen, text_out, text_cap);
                }
            }
        }
    }

    if (text_out[0] == '\0') {
        snprintf(text_out, text_cap,
                 "Page %lu of %lu\n\n(No plain ASCII text stream found; image/CID-font PDF)",
                 (unsigned long)(page_idx + 1), (unsigned long)doc->page_count);
    }

    /* Word-wrap & draw onto 200x200 (32 chars/line, ~18 lines) */
    int col = 0, row_y = 20;
    const int max_cols = 31;
    const int line_h = 10;
    for (size_t i = 0; text_out[i] != '\0' && row_y <= EPD_H - 10; i++) {
        char c = text_out[i];
        if (c == '\n') {
            col = 0;
            row_y += line_h;
            continue;
        }
        if (col >= max_cols) {
            col = 0;
            row_y += line_h;
            if (row_y > EPD_H - 10) break;
            if (c == ' ') continue;
        }
        fb_draw_char(out_fb_1bit, 4 + col * 6, row_y, c, false);
        col++;
    }

    doc->last_render_us = (uint32_t)(esp_timer_get_time() - t0);
    ESP_LOGI(TAG, "Rendered page %lu/%lu in %lu us",
             (unsigned long)(page_idx + 1), (unsigned long)doc->page_count,
             (unsigned long)doc->last_render_us);
    return ESP_OK;
}
