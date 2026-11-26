#include "sys_monitor.h"
#include "mem_mgr.h"
#include "display_mgr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_log.h"

static const char *TAG = "sys_mon";

static void monitor_task(void *arg)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(15000));
        sys_health_t h;
        sys_monitor_get_health(&h);
        ESP_LOGI(TAG, "up=%lus | SRAM=%luB (min=%luB) | PSRAM=%lu/%luB | SPI=%luus Ref=%lums (%luF/%luP) | tasks=%lu",
                 (unsigned long)h.uptime_sec,
                 (unsigned long)h.sram_free, (unsigned long)h.sram_min_free,
                 (unsigned long)h.psram_free, (unsigned long)h.psram_total,
                 (unsigned long)h.last_spi_us, (unsigned long)h.last_refresh_ms,
                 (unsigned long)h.full_refreshes, (unsigned long)h.partial_refreshes,
                 (unsigned long)h.task_count);
    }
}

esp_err_t sys_monitor_init(void)
{
    BaseType_t ok = xTaskCreatePinnedToCore(
        monitor_task, "sys_mon", 3072, NULL, 2, NULL, 0);
    return (ok == pdPASS) ? ESP_OK : ESP_FAIL;
}

void sys_monitor_get_health(sys_health_t *out)
{
    if (!out) return;
    mem_stats_t ms;
    epd_perf_t ep;
    mem_mgr_get_stats(&ms);
    display_mgr_get_perf(&ep);

    out->uptime_sec        = (uint32_t)(esp_timer_get_time() / 1000000ULL);
    out->sram_free         = (uint32_t)ms.sram_free;
    out->sram_min_free     = (uint32_t)ms.sram_min_free;
    out->sram_largest      = (uint32_t)ms.sram_largest_block;
    out->psram_free        = (uint32_t)ms.psram_free;
    out->psram_total       = (uint32_t)ms.psram_total;
    out->psram_min_free    = (uint32_t)ms.psram_min_free;
    out->spi_clock_hz      = ep.spi_clock_hz;
    out->last_spi_us       = ep.last_spi_us;
    out->last_refresh_ms   = ep.last_refresh_ms;
    out->full_refreshes    = ep.full_refresh_count;
    out->partial_refreshes = ep.partial_refresh_count;
    out->task_count        = (uint32_t)uxTaskGetNumberOfTasks();
}
