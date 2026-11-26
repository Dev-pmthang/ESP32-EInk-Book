#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_timer.h"

#include "epd_ssd1681.h"

static const char *TAG = "epd";

/* DMA-capable internal SRAM framebuffers (5000 bytes each, 4-byte aligned) */
static uint8_t             *s_fb = NULL;
static uint8_t             *s_prev_fb = NULL;
static spi_device_handle_t  s_spi = NULL;
static SemaphoreHandle_t    s_busy_sem = NULL;
static uint16_t             s_rot = 0;
static bool                 s_panel_awake = false;
static epd_perf_t           s_perf = { .spi_clock_hz = EPD_SPI_HZ };

/* 5x7 ASCII font (0x20..0x7E, column major) */
static const uint8_t kFont5x7[95][5] = {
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

static void IRAM_ATTR busy_isr_handler(void *arg)
{
    BaseType_t woken = pdFALSE;
    if (s_busy_sem) {
        xSemaphoreGiveFromISR(s_busy_sem, &woken);
        if (woken) portYIELD_FROM_ISR();
    }
}

static void write_cmd(uint8_t cmd)
{
    spi_transaction_t t = {
        .length = 8,
        .flags = SPI_TRANS_USE_TXDATA,
        .tx_data = { cmd }
    };
    gpio_set_level(EPD_PIN_DC, 0);
    spi_device_polling_transmit(s_spi, &t);
}

static void write_data(const uint8_t *data, size_t len)
{
    if (len == 0) return;
    gpio_set_level(EPD_PIN_DC, 1);

    if (len <= 4) {
        spi_transaction_t t = {
            .length = len * 8,
            .flags = SPI_TRANS_USE_TXDATA,
        };
        memcpy(t.tx_data, data, len);
        spi_device_polling_transmit(s_spi, &t);
        return;
    }

    /* Use interrupt-driven SPI DMA for bulk transfers */
    int64_t t0 = esp_timer_get_time();
    spi_transaction_t t = {
        .length = len * 8,
        .tx_buffer = data,
    };
    spi_transaction_t *ret_trans = NULL;
    esp_err_t err = spi_device_queue_trans(s_spi, &t, portMAX_DELAY);
    if (err == ESP_OK) {
        spi_device_get_trans_result(s_spi, &ret_trans, portMAX_DELAY);
    } else {
        spi_device_polling_transmit(s_spi, &t);
    }
    if (len >= 500) {
        s_perf.last_spi_us = (uint32_t)(esp_timer_get_time() - t0);
    }
}

static void write_byte(uint8_t b)
{
    write_data(&b, 1);
}

static void wait_busy(uint32_t timeout_ms)
{
    if (gpio_get_level(EPD_PIN_BUSY) == 0) return;

    if (s_busy_sem) {
        /* Drain stale semaphore */
        xSemaphoreTake(s_busy_sem, 0);
        int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
        while (gpio_get_level(EPD_PIN_BUSY) == 1) {
            int64_t rem_us = deadline - esp_timer_get_time();
            if (rem_us <= 0) {
                ESP_LOGW(TAG, "BUSY timeout (%lu ms)", (unsigned long)timeout_ms);
                break;
            }
            TickType_t ticks = pdMS_TO_TICKS((uint32_t)(rem_us / 1000) + 1);
            if (ticks > pdMS_TO_TICKS(100)) ticks = pdMS_TO_TICKS(100);
            xSemaphoreTake(s_busy_sem, ticks);
        }
        return;
    }

    int64_t deadline = esp_timer_get_time() + (int64_t)timeout_ms * 1000;
    while (gpio_get_level(EPD_PIN_BUSY) == 1) {
        if (esp_timer_get_time() > deadline) {
            ESP_LOGW(TAG, "BUSY timeout (%lu ms)", (unsigned long)timeout_ms);
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void hw_reset(void)
{
    gpio_set_level(EPD_PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(EPD_PIN_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(2));
    gpio_set_level(EPD_PIN_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(20));
    wait_busy(2000);
}

static void set_window_and_cursor_rect(int x_byte_start, int x_byte_end, int y_start, int y_end)
{
    const uint8_t x_win[2] = { (uint8_t)x_byte_start, (uint8_t)x_byte_end };
    const uint8_t y_win[4] = {
        (uint8_t)(y_start & 0xFF), (uint8_t)((y_start >> 8) & 0xFF),
        (uint8_t)(y_end & 0xFF),   (uint8_t)((y_end >> 8) & 0xFF)
    };
    const uint8_t y_cur[2] = { (uint8_t)(y_start & 0xFF), (uint8_t)((y_start >> 8) & 0xFF) };

    write_cmd(0x44);
    write_data(x_win, sizeof(x_win));
    write_cmd(0x45);
    write_data(y_win, sizeof(y_win));
    write_cmd(0x4E);
    write_byte((uint8_t)x_byte_start);
    write_cmd(0x4F);
    write_data(y_cur, sizeof(y_cur));
}

static void set_window_and_cursor(void)
{
    set_window_and_cursor_rect(0, EPD_STRIDE - 1, 0, EPD_H - 1);
}

static void init_panel(void)
{
    const uint8_t drv_out[3] = { (EPD_H - 1) & 0xFF, ((EPD_H - 1) >> 8) & 0xFF, 0x00 };
    hw_reset();
    write_cmd(0x12);
    wait_busy(2000);
    write_cmd(0x01);
    write_data(drv_out, sizeof(drv_out));
    write_cmd(0x11);
    write_byte(0x03);
    set_window_and_cursor();
    write_cmd(0x3C);
    write_byte(0x05);
    write_cmd(0x18);
    write_byte(0x80);
    wait_busy(2000);
}

esp_err_t epd_init(void)
{
    if (!s_fb) {
        s_fb = heap_caps_aligned_alloc(4, (EPD_BUF_SIZE + 3U) & ~3U, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        ESP_RETURN_ON_FALSE(s_fb != NULL, ESP_ERR_NO_MEM, TAG, "DMA framebuffer alloc failed");
    }
    if (!s_prev_fb) {
        s_prev_fb = heap_caps_aligned_alloc(4, (EPD_BUF_SIZE + 3U) & ~3U, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        ESP_RETURN_ON_FALSE(s_prev_fb != NULL, ESP_ERR_NO_MEM, TAG, "DMA prev framebuffer alloc failed");
        memset(s_prev_fb, 0xFF, EPD_BUF_SIZE);
    }

    gpio_config_t out_cfg = {
        .pin_bit_mask = (1ULL << EPD_PIN_DC) | (1ULL << EPD_PIN_RST),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&out_cfg), TAG, "DC/RST gpio_config");
    gpio_set_level(EPD_PIN_DC, 0);
    gpio_set_level(EPD_PIN_RST, 1);

    gpio_config_t busy_cfg = {
        .pin_bit_mask = (1ULL << EPD_PIN_BUSY),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&busy_cfg), TAG, "BUSY gpio_config");

    s_busy_sem = xSemaphoreCreateBinary();
    esp_err_t isr_err = gpio_install_isr_service(0);
    if (isr_err == ESP_OK || isr_err == ESP_ERR_INVALID_STATE) {
        gpio_isr_handler_add(EPD_PIN_BUSY, busy_isr_handler, NULL);
    }

    spi_bus_config_t bus = {
        .mosi_io_num = EPD_PIN_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = EPD_PIN_CLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = EPD_BUF_SIZE,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO), TAG, "spi_bus_initialize");

    spi_device_interface_config_t dev_cfg = {
        .clock_speed_hz = EPD_SPI_HZ,
        .mode = 0,
        .spics_io_num = EPD_PIN_CS,
        .queue_size = 4,
    };
    ESP_RETURN_ON_ERROR(spi_bus_add_device(SPI2_HOST, &dev_cfg, &s_spi), TAG, "spi_bus_add_device");

    epd_clear(EPD_COLOR_WHITE);
    ESP_LOGI(TAG, "SSD1681 1.54\" E-Ink ready (DMA SRAM FB @ %p, SPI=%d MHz): MOSI=%d CLK=%d CS=%d DC=%d RST=%d BUSY=%d",
             s_fb, EPD_SPI_HZ / 1000000, EPD_PIN_MOSI, EPD_PIN_CLK, EPD_PIN_CS, EPD_PIN_DC, EPD_PIN_RST, EPD_PIN_BUSY);
    return ESP_OK;
}

void epd_set_rotation(uint16_t deg)
{
    if (deg == 0 || deg == 90 || deg == 180 || deg == 270) {
        s_rot = deg;
    }
}

uint16_t epd_get_rotation(void)
{
    return s_rot;
}

void epd_clear(uint8_t color)
{
    if (s_fb) memset(s_fb, color ? 0xFF : 0x00, EPD_BUF_SIZE);
}

void epd_blit_1bit(const uint8_t *fb_1bit)
{
    if (s_fb && fb_1bit) {
        memcpy(s_fb, fb_1bit, EPD_BUF_SIZE);
    }
}

uint8_t *epd_get_framebuffer(void)
{
    return s_fb;
}

void epd_put_pixel(int x, int y, uint8_t color)
{
    if (!s_fb || x < 0 || x >= EPD_W || y < 0 || y >= EPD_H) return;
    int px, py;
    switch (s_rot) {
    case 90:  px = EPD_W - 1 - y; py = x; break;
    case 180: px = EPD_W - 1 - x; py = EPD_H - 1 - y; break;
    case 270: px = y;             py = EPD_H - 1 - x; break;
    default:  px = x;             py = y; break;
    }
    size_t idx = (size_t)py * EPD_STRIDE + (size_t)(px >> 3);
    uint8_t mask = (uint8_t)(0x80U >> (px & 7));
    if (color) s_fb[idx] |= mask;
    else       s_fb[idx] &= (uint8_t)~mask;
}

void epd_draw_line(int x0, int y0, int x1, int y1, uint8_t color)
{
    int dx = x1 - x0, dy = y1 - y0;
    int adx = dx < 0 ? -dx : dx, ady = dy < 0 ? -dy : dy;
    int steps = adx > ady ? adx : ady;
    if (steps == 0) { epd_put_pixel(x0, y0, color); return; }
    for (int i = 0; i <= steps; i++) {
        epd_put_pixel(x0 + dx * i / steps, y0 + dy * i / steps, color);
    }
}

void epd_draw_rect(int x, int y, int w, int h, uint8_t color)
{
    epd_draw_line(x, y, x + w - 1, y, color);
    epd_draw_line(x, y + h - 1, x + w - 1, y + h - 1, color);
    epd_draw_line(x, y, x, y + h - 1, color);
    epd_draw_line(x + w - 1, y, x + w - 1, y + h - 1, color);
}

void epd_fill_rect(int x, int y, int w, int h, uint8_t color)
{
    for (int dy = 0; dy < h; dy++) {
        for (int dx = 0; dx < w; dx++) epd_put_pixel(x + dx, y + dy, color);
    }
}

void epd_draw_circle(int cx, int cy, int r, uint8_t color)
{
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        epd_put_pixel(cx + x, cy + y, color); epd_put_pixel(cx + y, cy + x, color);
        epd_put_pixel(cx - y, cy + x, color); epd_put_pixel(cx - x, cy + y, color);
        epd_put_pixel(cx - x, cy - y, color); epd_put_pixel(cx - y, cy - x, color);
        epd_put_pixel(cx + y, cy - x, color); epd_put_pixel(cx + x, cy - y, color);
        y++;
        if (err < 0) err += 2 * y + 1;
        else { x--; err += 2 * (y - x + 1); }
    }
}

void epd_fill_circle(int cx, int cy, int r, uint8_t color)
{
    int r2 = r * r;
    for (int dy = -r; dy <= r; dy++) {
        for (int dx = -r; dx <= r; dx++) {
            if (dx * dx + dy * dy <= r2) epd_put_pixel(cx + dx, cy + dy, color);
        }
    }
}

void epd_draw_round_rect(int x, int y, int w, int h, int r, uint8_t color)
{
    epd_draw_line(x + r, y, x + w - r - 1, y, color);
    epd_draw_line(x + r, y + h - 1, x + w - r - 1, y + h - 1, color);
    epd_draw_line(x, y + r, x, y + h - r - 1, color);
    epd_draw_line(x + w - 1, y + r, x + w - 1, y + h - r - 1, color);
    int px = r, py = 0, err = 1 - r;
    int cx0 = x + r, cx1 = x + w - r - 1;
    int cy0 = y + r, cy1 = y + h - r - 1;
    while (px >= py) {
        epd_put_pixel(cx0 - px, cy0 - py, color); epd_put_pixel(cx0 - py, cy0 - px, color);
        epd_put_pixel(cx1 + px, cy0 - py, color); epd_put_pixel(cx1 + py, cy0 - px, color);
        epd_put_pixel(cx0 - px, cy1 + py, color); epd_put_pixel(cx0 - py, cy1 + px, color);
        epd_put_pixel(cx1 + px, cy1 + py, color); epd_put_pixel(cx1 + py, cy1 + px, color);
        py++;
        if (err < 0) err += 2 * py + 1;
        else { px--; err += 2 * (py - px + 1); }
    }
}

void epd_fill_round_rect(int x, int y, int w, int h, int r, uint8_t color)
{
    epd_fill_rect(x + r, y, w - 2 * r, h, color);
    epd_fill_rect(x, y + r, r, h - 2 * r, color);
    epd_fill_rect(x + w - r, y + r, r, h - 2 * r, color);
    epd_fill_circle(x + r, y + r, r, color);
    epd_fill_circle(x + w - r - 1, y + r, r, color);
    epd_fill_circle(x + r, y + h - r - 1, r, color);
    epd_fill_circle(x + w - r - 1, y + h - r - 1, r, color);
}

int epd_text_width(const char *s, int scale)
{
    size_t n = strlen(s);
    return n == 0 ? 0 : (int)(n * 6 * scale - scale);
}

void epd_draw_text(int x, int y, const char *s, int scale, uint8_t color)
{
    for (size_t i = 0; s[i] != '\0'; i++) {
        int cx = x + (int)i * 6 * scale;
        if (cx >= EPD_W) break;
        if (cx + 5 * scale < 0) continue;
        uint8_t ch = (uint8_t)s[i];
        if (ch < 0x20 || ch > 0x7E) ch = '?';
        const uint8_t *glyph = kFont5x7[ch - 0x20];
        for (int gx = 0; gx < 5; gx++) {
            uint8_t bits = glyph[gx];
            for (int gy = 0; gy < 7; gy++) {
                if (bits & (1U << gy)) {
                    epd_fill_rect(cx + gx * scale, y + gy * scale, scale, scale, color);
                }
            }
        }
    }
}

void epd_draw_text_centered(int y, const char *s, int scale, uint8_t color)
{
    int x = (EPD_W - epd_text_width(s, scale)) / 2;
    epd_draw_text(x < 0 ? 0 : x, y, s, scale, color);
}

void epd_draw_bitmap(int x, int y, int w, int h, const uint8_t *bmp, bool invert)
{
    int stride = (w + 7) / 8;
    for (int py = 0; py < h; py++) {
        for (int px = 0; px < w; px++) {
            uint8_t bit = (bmp[py * stride + (px >> 3)] >> (7 - (px & 7))) & 1U;
            if (invert) bit ^= 1U;
            epd_put_pixel(x + px, y + py, bit ? EPD_COLOR_WHITE : EPD_COLOR_BLACK);
        }
    }
}

void epd_display_full(void)
{
    int64_t t0 = esp_timer_get_time();
    init_panel();
    write_cmd(0x24);
    write_data(s_fb, EPD_BUF_SIZE);
    set_window_and_cursor();
    write_cmd(0x26);
    write_data(s_fb, EPD_BUF_SIZE);
    write_cmd(0x22);
    write_byte(0xF7);
    write_cmd(0x20);
    wait_busy(5000);
    memcpy(s_prev_fb, s_fb, EPD_BUF_SIZE);
    s_panel_awake = true;
    s_perf.last_refresh_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    s_perf.full_refresh_count++;
}

void epd_display_partial(void)
{
    int64_t t0 = esp_timer_get_time();
    if (!s_panel_awake) {
        init_panel();
        s_panel_awake = true;
    }
    write_cmd(0x3C);
    write_byte(0x80);
    write_cmd(0x11);
    write_byte(0x03);
    /* Write previous frame to 0x26 (OLD RAM) and new frame to 0x24 (NEW RAM) to prevent ghosting */
    set_window_and_cursor();
    write_cmd(0x26);
    write_data(s_prev_fb, EPD_BUF_SIZE);
    set_window_and_cursor();
    write_cmd(0x24);
    write_data(s_fb, EPD_BUF_SIZE);
    write_cmd(0x22);
    write_byte(0xFF);
    write_cmd(0x20);
    wait_busy(3000);
    memcpy(s_prev_fb, s_fb, EPD_BUF_SIZE);
    s_perf.last_refresh_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    s_perf.partial_refresh_count++;
}

void epd_display_partial_window(int x, int y, int w, int h)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > EPD_W) w = EPD_W - x;
    if (y + h > EPD_H) h = EPD_H - y;
    if (w <= 0 || h <= 0) return;

    int x_b0 = x >> 3;
    int x_b1 = (x + w - 1) >> 3;
    int row_bytes = x_b1 - x_b0 + 1;

    int64_t t0 = esp_timer_get_time();
    hw_reset();
    write_cmd(0x3C);
    write_byte(0x80);
    write_cmd(0x11);
    write_byte(0x03);
    set_window_and_cursor_rect(x_b0, x_b1, y, y + h - 1);
    write_cmd(0x24);

    if (row_bytes == EPD_STRIDE) {
        write_data(s_fb + (size_t)y * EPD_STRIDE, (size_t)h * EPD_STRIDE);
    } else {
        /* Pack contiguous sub-window rows into temporary stack/DMA chunk */
        for (int row = 0; row < h; row++) {
            write_data(s_fb + (size_t)(y + row) * EPD_STRIDE + x_b0, (size_t)row_bytes);
        }
    }

    write_cmd(0x22);
    write_byte(0xFF);
    write_cmd(0x20);
    wait_busy(3000);
    s_perf.last_refresh_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);
    s_perf.partial_refresh_count++;
}

void epd_sleep(void)
{
    write_cmd(0x10);
    write_byte(0x01);
    s_panel_awake = false;
    vTaskDelay(pdMS_TO_TICKS(100));
}

void epd_get_perf(epd_perf_t *perf)
{
    if (perf) *perf = s_perf;
}
