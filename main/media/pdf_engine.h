#pragma once

#include <stdio.h>
#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define PDF_MAX_PAGES 512

typedef struct {
    uint32_t obj_num;
    long     offset;
} pdf_obj_loc_t;

typedef struct {
    FILE          *fp;
    long           file_size;
    pdf_obj_loc_t *xref;
    uint32_t       xref_count;
    uint32_t      *page_objs;
    uint32_t       page_count;
    uint32_t       last_render_us;
} pdf_doc_t;

esp_err_t pdf_open(pdf_doc_t *doc, const char *path);
void      pdf_close(pdf_doc_t *doc);
uint32_t  pdf_get_page_count(const pdf_doc_t *doc);

/**
 * @brief Render a single PDF page (0-based) into a 200x200 1-bit framebuffer (5000 bytes).
 */
esp_err_t pdf_render_page(pdf_doc_t *doc, uint32_t page_idx, const char *title, uint8_t *out_fb_1bit);

#ifdef __cplusplus
}
#endif
