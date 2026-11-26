#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    uint32_t uptime_sec;
    uint32_t sram_free;
    uint32_t sram_min_free;
    uint32_t sram_largest;
    uint32_t psram_free;
    uint32_t psram_total;
    uint32_t psram_min_free;
    uint32_t spi_clock_hz;
    uint32_t last_spi_us;
    uint32_t last_refresh_ms;
    uint32_t full_refreshes;
    uint32_t partial_refreshes;
    uint32_t task_count;
} sys_health_t;

esp_err_t sys_monitor_init(void);
void      sys_monitor_get_health(sys_health_t *out);

#ifdef __cplusplus
}
#endif
