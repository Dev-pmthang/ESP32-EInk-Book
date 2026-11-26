#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"
#include "driver/gpio.h"

#define EPD_W           200
#define EPD_H           200
#define EPD_STRIDE      (EPD_W / 8)
#define EPD_BUF_SIZE    (EPD_STRIDE * EPD_H)
#define EPD_COLOR_WHITE 1
#define EPD_COLOR_BLACK 0

/* Pinout mặc định cho ESP32-S3 + Waveshare 1.54" e-Paper (SSD1681) */
#define EPD_PIN_MOSI    GPIO_NUM_11
#define EPD_PIN_CLK     GPIO_NUM_12
#define EPD_PIN_CS      GPIO_NUM_10
#define EPD_PIN_DC      GPIO_NUM_9
#define EPD_PIN_RST     GPIO_NUM_8
#define EPD_PIN_BUSY    GPIO_NUM_16
#define EPD_SPI_HZ      (20 * 1000 * 1000)  /* 20 MHz (SSD1681 max write clock) */

typedef struct {
    uint32_t spi_clock_hz;
    uint32_t last_spi_us;
    uint32_t last_refresh_ms;
    uint32_t full_refresh_count;
    uint32_t partial_refresh_count;
} epd_perf_t;

esp_err_t epd_init(void);
void      epd_set_rotation(uint16_t deg);   /* 0, 90, 180, 270 */
uint16_t  epd_get_rotation(void);

void epd_clear(uint8_t color);
void epd_put_pixel(int x, int y, uint8_t color);
void epd_draw_line(int x0, int y0, int x1, int y1, uint8_t color);
void epd_draw_rect(int x, int y, int w, int h, uint8_t color);
void epd_fill_rect(int x, int y, int w, int h, uint8_t color);
void epd_draw_round_rect(int x, int y, int w, int h, int r, uint8_t color);
void epd_fill_round_rect(int x, int y, int w, int h, int r, uint8_t color);
void epd_draw_circle(int cx, int cy, int r, uint8_t color);
void epd_fill_circle(int cx, int cy, int r, uint8_t color);

int  epd_text_width(const char *s, int scale);
void epd_draw_text(int x, int y, const char *s, int scale, uint8_t color);
void epd_draw_text_centered(int y, const char *s, int scale, uint8_t color);
void epd_draw_bitmap(int x, int y, int w, int h, const uint8_t *bmp, bool invert);

/* Fast direct 1-bit framebuffer blit (5000 bytes) into DMA-capable buffer */
void epd_blit_1bit(const uint8_t *fb_1bit);
uint8_t *epd_get_framebuffer(void);

void epd_display_full(void);
void epd_display_partial(void);
void epd_display_partial_window(int x, int y, int w, int h);
void epd_sleep(void);

void epd_get_perf(epd_perf_t *perf);
