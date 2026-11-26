#include "storage_mgr.h"
#include "mem_mgr.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_vfs_fat.h"
#include "diskio_impl.h"
#include "esp_partition.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"

static const char *TAG = "storage_mgr";

#define NVS_NS_CFG   "app_cfg"
#define NVS_NS_READ  "read_pos"

#define FLASH_SECTOR_SZ  4096U
#define FLASH_BLK_SZ     65536U
#define SECTORS_PER_BLK  (FLASH_BLK_SZ / FLASH_SECTOR_SZ)

static const esp_partition_t *s_part = NULL;
static uint8_t *s_blk_cache = NULL;
static int32_t  s_cached_blk = -1;
static bool     s_blk_dirty = false;
static FATFS   *s_fatfs = NULL;

static esp_err_t flush_blk_cache(void)
{
    if (s_cached_blk < 0 || !s_blk_dirty) return ESP_OK;
    size_t off = (size_t)s_cached_blk * FLASH_BLK_SZ;
    esp_err_t err = esp_partition_erase_range(s_part, off, FLASH_BLK_SZ);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "erase_range(0x%x) failed: %s", (unsigned)off, esp_err_to_name(err));
        return err;
    }
    err = esp_partition_write(s_part, off, s_blk_cache, FLASH_BLK_SZ);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "partition_write(0x%x) failed: %s", (unsigned)off, esp_err_to_name(err));
        return err;
    }
    s_blk_dirty = false;
    return ESP_OK;
}

static esp_err_t load_blk_cache(int32_t blk)
{
    if (s_cached_blk == blk) return ESP_OK;
    esp_err_t err = flush_blk_cache();
    if (err != ESP_OK) return err;
    err = esp_partition_read(s_part, (size_t)blk * FLASH_BLK_SZ, s_blk_cache, FLASH_BLK_SZ);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "partition_read(blk=%ld) failed: %s", (long)blk, esp_err_to_name(err));
        return err;
    }
    s_cached_blk = blk;
    return ESP_OK;
}

static DSTATUS blk_disk_init(BYTE pdrv)   { return 0; }
static DSTATUS blk_disk_status(BYTE pdrv) { return 0; }

static DRESULT blk_disk_read(BYTE pdrv, BYTE *buff, LBA_t sector, UINT count)
{
    for (UINT i = 0; i < count; i++) {
        uint32_t sec = (uint32_t)sector + i;
        if (load_blk_cache((int32_t)(sec / SECTORS_PER_BLK)) != ESP_OK) return RES_ERROR;
        memcpy(buff + i * FLASH_SECTOR_SZ,
               s_blk_cache + (sec % SECTORS_PER_BLK) * FLASH_SECTOR_SZ,
               FLASH_SECTOR_SZ);
    }
    return RES_OK;
}

static DRESULT blk_disk_write(BYTE pdrv, const BYTE *buff, LBA_t sector, UINT count)
{
    for (UINT i = 0; i < count; i++) {
        uint32_t sec = (uint32_t)sector + i;
        if (load_blk_cache((int32_t)(sec / SECTORS_PER_BLK)) != ESP_OK) return RES_ERROR;
        memcpy(s_blk_cache + (sec % SECTORS_PER_BLK) * FLASH_SECTOR_SZ,
               buff + i * FLASH_SECTOR_SZ,
               FLASH_SECTOR_SZ);
        s_blk_dirty = true;
    }
    return RES_OK;
}

static DRESULT blk_disk_ioctl(BYTE pdrv, BYTE cmd, void *buff)
{
    switch (cmd) {
    case CTRL_SYNC:
        return (flush_blk_cache() == ESP_OK) ? RES_OK : RES_ERROR;
    case GET_SECTOR_COUNT:
        *(LBA_t *)buff = (LBA_t)(s_part->size / FLASH_SECTOR_SZ);
        return RES_OK;
    case GET_SECTOR_SIZE:
        *(WORD *)buff = FLASH_SECTOR_SZ;
        return RES_OK;
    case GET_BLOCK_SIZE:
        *(DWORD *)buff = SECTORS_PER_BLK;
        return RES_OK;
    default:
        return RES_PARERR;
    }
}

esp_err_t storage_mgr_init(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "Erasing NVS due to %s", esp_err_to_name(err));
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_flash_init failed: %s", esp_err_to_name(err));
        return err;
    }

    s_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_FAT, "storage");
    if (!s_part) {
        ESP_LOGE(TAG, "Partition 'storage' not found");
        return ESP_ERR_NOT_FOUND;
    }

    s_blk_cache = mem_alloc_psram(FLASH_BLK_SZ, true);
    if (!s_blk_cache) return ESP_ERR_NO_MEM;

    BYTE pdrv = FF_DRV_NOT_USED;
    if (ff_diskio_get_drive(&pdrv) != ESP_OK) return ESP_ERR_NO_MEM;

    static const ff_diskio_impl_t impl = {
        .init   = blk_disk_init,
        .status = blk_disk_status,
        .read   = blk_disk_read,
        .write  = blk_disk_write,
        .ioctl  = blk_disk_ioctl,
    };
    ff_diskio_register(pdrv, &impl);

    char drv[4] = { (char)('0' + pdrv), ':', '\0', '\0' };
    const esp_vfs_fat_conf_t vfs_conf = {
        .base_path = STORAGE_BASE_PATH,
        .fat_drive = drv,
        .max_files = 8,
    };
    err = esp_vfs_fat_register(&vfs_conf, &s_fatfs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_vfs_fat_register failed: %s", esp_err_to_name(err));
        return err;
    }

    FRESULT fr = f_mount(s_fatfs, drv, 1);
    if (fr != FR_OK) {
        ESP_LOGW(TAG, "f_mount failed (%d), formatting FATFS on 64KB-block flash...", fr);
        const MKFS_PARM opt = { .fmt = FM_ANY | FM_SFD, .n_fat = 1, .align = 0, .n_root = 0, .au_size = FLASH_SECTOR_SZ };
        void *work = mem_alloc_psram(FLASH_SECTOR_SZ, true);
        if (!work) return ESP_ERR_NO_MEM;
        fr = f_mkfs(drv, &opt, work, FLASH_SECTOR_SZ);
        free(work);
        if (fr != FR_OK) {
            ESP_LOGE(TAG, "f_mkfs failed (%d)", fr);
            return ESP_FAIL;
        }
        fr = f_mount(s_fatfs, drv, 1);
        if (fr != FR_OK) {
            ESP_LOGE(TAG, "f_mount after format failed (%d)", fr);
            return ESP_FAIL;
        }
        flush_blk_cache();
    }

    FILE *rfp = fopen(STORAGE_BASE_PATH "/root_probe.txt", "wb");
    if (rfp) {
        fwrite("ok", 1, 2, rfp);
        fclose(rfp);
        char rbuf[4] = {0};
        FILE *vfp = fopen(STORAGE_BASE_PATH "/root_probe.txt", "rb");
        if (vfp) {
            size_t rn = fread(rbuf, 1, 2, vfp);
            fclose(vfp);
            ESP_LOGI(TAG, "Storage R/W probe: rn=%u val='%s'", (unsigned)rn, rbuf);
        } else {
            ESP_LOGE(TAG, "Storage readback FAILED: errno=%d (%s)", errno, strerror(errno));
        }
        unlink(STORAGE_BASE_PATH "/root_probe.txt");
    } else {
        ESP_LOGE(TAG, "Storage write probe FAILED: errno=%d (%s)", errno, strerror(errno));
    }

    uint64_t total = 0, free_b = 0;
    if (storage_mgr_get_space(&total, &free_b) == ESP_OK) {
        ESP_LOGI(TAG, "Storage mounted at %s | total=%llu KB, free=%llu KB",
                 STORAGE_BASE_PATH,
                 (unsigned long long)(total / 1024),
                 (unsigned long long)(free_b / 1024));
    }
    return ESP_OK;
}

esp_err_t storage_mgr_get_space(uint64_t *total_bytes, uint64_t *free_bytes)
{
    return esp_vfs_fat_info(STORAGE_BASE_PATH, total_bytes, free_bytes);
}

storage_file_type_t storage_mgr_detect_type(const char *filename)
{
    if (!filename) return FILE_TYPE_UNKNOWN;
    const char *dot = strrchr(filename, '.');
    if (!dot) return FILE_TYPE_UNKNOWN;
    if (strcasecmp(dot, ".pdf") == 0) return FILE_TYPE_PDF;
    if (strcasecmp(dot, ".gif") == 0) return FILE_TYPE_GIF;
    return FILE_TYPE_UNKNOWN;
}

static bool sanitize_filename(const char *name)
{
    if (!name || name[0] == '\0') return false;
    if (strstr(name, "..") != NULL) return false;
    if (strchr(name, '/') != NULL || strchr(name, '\\') != NULL) return false;
    if (strlen(name) >= STORAGE_MAX_NAME) return false;
    return true;
}

bool storage_mgr_build_path(storage_file_type_t type, const char *name, char *out_path, size_t out_len)
{
    if (!sanitize_filename(name) || !out_path || out_len < 32) return false;
    const char *dir = (type == FILE_TYPE_PDF) ? STORAGE_BOOKS_DIR :
                      (type == FILE_TYPE_GIF) ? STORAGE_GIFS_DIR : NULL;
    if (!dir) return false;
    int n = snprintf(out_path, out_len, "%s/%s", dir, name);
    return (n > 0 && (size_t)n < out_len);
}

static int scan_dir(const char *dir_path, storage_file_type_t type,
                    storage_file_info_t *out, int max_items, int count)
{
    DIR *d = opendir(dir_path);
    if (!d) return count;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL && count < max_items) {
        if (ent->d_name[0] == '.') continue;
        if (storage_mgr_detect_type(ent->d_name) != type) continue;

        char full[STORAGE_MAX_PATH];
        if (snprintf(full, sizeof(full), "%s/%s", dir_path, ent->d_name) >= (int)sizeof(full)) {
            continue;
        }
        struct stat st;
        if (stat(full, &st) == 0 && S_ISREG(st.st_mode)) {
            strlcpy(out[count].name, ent->d_name, sizeof(out[count].name));
            out[count].type = type;
            out[count].size = (size_t)st.st_size;
            count++;
        }
    }
    closedir(d);
    return count;
}

int storage_mgr_list_files(storage_file_type_t filter, storage_file_info_t *out, int max_items)
{
    if (!out || max_items <= 0) return 0;
    int count = 0;
    if (filter == FILE_TYPE_UNKNOWN || filter == FILE_TYPE_PDF) {
        count = scan_dir(STORAGE_BOOKS_DIR, FILE_TYPE_PDF, out, max_items, count);
    }
    if (filter == FILE_TYPE_UNKNOWN || filter == FILE_TYPE_GIF) {
        count = scan_dir(STORAGE_GIFS_DIR, FILE_TYPE_GIF, out, max_items, count);
    }
    return count;
}

esp_err_t storage_mgr_delete_file(storage_file_type_t type, const char *name)
{
    char full[STORAGE_MAX_PATH];
    if (!storage_mgr_build_path(type, name, full, sizeof(full))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (unlink(full) != 0) {
        ESP_LOGW(TAG, "Failed to delete %s", full);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Deleted %s", full);
    return ESP_OK;
}

esp_err_t storage_mgr_load_settings(app_settings_t *cfg)
{
    if (!cfg) return ESP_ERR_INVALID_ARG;
    memset(cfg, 0, sizeof(*cfg));
    snprintf(cfg->ap_ssid, sizeof(cfg->ap_ssid), "ESP32S3-EInk");
    snprintf(cfg->ap_pass, sizeof(cfg->ap_pass), "12345678");
    cfg->gif_interval_ms = 350;
    cfg->gif_full_refresh_every = 15;

    nvs_handle_t h;
    if (nvs_open(NVS_NS_CFG, NVS_READONLY, &h) != ESP_OK) {
        return ESP_OK;
    }
    size_t len = sizeof(cfg->sta_ssid);
    nvs_get_str(h, "sta_ssid", cfg->sta_ssid, &len);
    len = sizeof(cfg->sta_pass);
    nvs_get_str(h, "sta_pass", cfg->sta_pass, &len);
    len = sizeof(cfg->ap_ssid);
    nvs_get_str(h, "ap_ssid", cfg->ap_ssid, &len);
    len = sizeof(cfg->ap_pass);
    nvs_get_str(h, "ap_pass", cfg->ap_pass, &len);

    uint16_t iv = 0;
    if (nvs_get_u16(h, "gif_iv", &iv) == ESP_OK && iv >= 200) {
        cfg->gif_interval_ms = iv;
    }
    uint8_t fr = 0;
    if (nvs_get_u8(h, "gif_fr", &fr) == ESP_OK && fr >= 1) {
        cfg->gif_full_refresh_every = fr;
    }
    nvs_close(h);
    return ESP_OK;
}

esp_err_t storage_mgr_save_settings(const app_settings_t *cfg)
{
    if (!cfg) return ESP_ERR_INVALID_ARG;
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS_CFG, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;

    nvs_set_str(h, "sta_ssid", cfg->sta_ssid);
    nvs_set_str(h, "sta_pass", cfg->sta_pass);
    nvs_set_str(h, "ap_ssid", cfg->ap_ssid);
    nvs_set_str(h, "ap_pass", cfg->ap_pass);
    nvs_set_u16(h, "gif_iv", cfg->gif_interval_ms);
    nvs_set_u8(h, "gif_fr", cfg->gif_full_refresh_every);
    err = nvs_commit(h);
    nvs_close(h);
    return err;
}

esp_err_t storage_mgr_load_reading_state(reading_state_t *st)
{
    if (!st) return ESP_ERR_INVALID_ARG;
    memset(st, 0, sizeof(*st));
    nvs_handle_t h;
    if (nvs_open(NVS_NS_READ, NVS_READONLY, &h) != ESP_OK) {
        return ESP_ERR_NOT_FOUND;
    }
    size_t len = sizeof(st->book_name);
    esp_err_t err = nvs_get_str(h, "book", st->book_name, &len);
    nvs_get_u32(h, "page", &st->current_page);
    nvs_get_u32(h, "total", &st->total_pages);
    nvs_close(h);
    return err;
}

esp_err_t storage_mgr_save_reading_state(const reading_state_t *st)
{
    if (!st) return ESP_ERR_INVALID_ARG;
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS_READ, NVS_READWRITE, &h);
    if (err != ESP_OK) return err;

    nvs_set_str(h, "book", st->book_name);
    nvs_set_u32(h, "page", st->current_page);
    nvs_set_u32(h, "total", st->total_pages);
    err = nvs_commit(h);
    nvs_close(h);
    return err;
}
