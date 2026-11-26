#include "web_server.h"
#include "storage_mgr.h"
#include "wifi_mgr.h"
#include "ota_mgr.h"
#include "media_mgr.h"
#include "display_mgr.h"
#include "sys_monitor.h"
#include "mem_mgr.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>
#include "esp_http_server.h"
#include "esp_ota_ops.h"
#include "esp_log.h"

static const char *TAG = "web_srv";

extern const uint8_t web_ui_html_start[] asm("_binary_web_ui_html_start");
extern const uint8_t web_ui_html_end[]   asm("_binary_web_ui_html_end");

#define HTTP_STREAM_CHUNK 4096

static void url_decode(char *dst, const char *src, size_t max_len)
{
    size_t di = 0;
    for (size_t si = 0; src[si] && di + 1 < max_len; si++) {
        if (src[si] == '%' && isxdigit((unsigned char)src[si + 1]) && isxdigit((unsigned char)src[si + 2])) {
            char hex[3] = { src[si + 1], src[si + 2], '\0' };
            dst[di++] = (char)strtol(hex, NULL, 16);
            si += 2;
        } else if (src[si] == '+') {
            dst[di++] = ' ';
        } else {
            dst[di++] = src[si];
        }
    }
    dst[di] = '\0';
}

static bool get_query_param(httpd_req_t *req, const char *key, char *out, size_t out_len)
{
    char q[512];
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) != ESP_OK) return false;
    char raw[256];
    if (httpd_query_key_value(q, key, raw, sizeof(raw)) != ESP_OK) return false;
    url_decode(out, raw, out_len);
    return true;
}

static esp_err_t send_err_status(httpd_req_t *req, const char *status, const char *msg)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "text/plain");
    return httpd_resp_sendstr(req, msg);
}

static esp_err_t h_index(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    size_t len = (size_t)(web_ui_html_end - web_ui_html_start);
    if (len > 0 && web_ui_html_start[len - 1] == '\0') len--;
    return httpd_resp_send(req, (const char *)web_ui_html_start, (ssize_t)len);
}

static esp_err_t h_status(httpd_req_t *req)
{
    sys_health_t h;
    wifi_status_t w;
    media_status_t m;
    ota_status_t o;
    uint64_t fs_tot = 0, fs_free = 0;

    sys_monitor_get_health(&h);
    wifi_mgr_get_status(&w);
    media_mgr_get_status(&m);
    ota_mgr_get_status(&o);
    storage_mgr_get_space(&fs_tot, &fs_free);

    const char *mode_s = (m.mode == MEDIA_MODE_PDF) ? "PDF" :
                         (m.mode == MEDIA_MODE_GIF) ? "GIF" : "IDLE";

    char buf[768];
    snprintf(buf, sizeof(buf),
             "{\"uptime\":%lu,\"sram_free\":%lu,\"sram_min\":%lu,"
             "\"psram_free\":%lu,\"psram_total\":%lu,"
             "\"fs_free\":%llu,\"fs_total\":%llu,"
             "\"spi_hz\":%lu,\"spi_us\":%lu,\"refresh_ms\":%lu,"
             "\"sta_connected\":%s,\"sta_ssid\":\"%s\",\"sta_ip\":\"%s\",\"sta_rssi\":%d,"
             "\"ap_ssid\":\"%s\",\"ap_ip\":\"%s\",\"ap_clients\":%u,"
             "\"ota_part\":\"%s\",\"fw_ver\":\"%s\","
             "\"mode\":\"%s\",\"active_file\":\"%s\","
             "\"pdf_page\":%lu,\"pdf_total\":%lu,\"pdf_us\":%lu,"
             "\"gif_playing\":%s,\"gif_frame\":%lu,\"gif_us\":%lu}",
             (unsigned long)h.uptime_sec, (unsigned long)h.sram_free, (unsigned long)h.sram_min_free,
             (unsigned long)h.psram_free, (unsigned long)h.psram_total,
             (unsigned long long)fs_free, (unsigned long long)fs_tot,
             (unsigned long)h.spi_clock_hz, (unsigned long)h.last_spi_us, (unsigned long)h.last_refresh_ms,
             w.sta_connected ? "true" : "false", w.sta_ssid, w.sta_ip, w.sta_rssi,
             w.ap_ssid, w.ap_ip, w.ap_clients,
             o.running_part, o.app_version,
             mode_s, m.active_file,
             (unsigned long)m.pdf_page, (unsigned long)m.pdf_total_pages, (unsigned long)m.pdf_render_us,
             m.gif_playing ? "true" : "false", (unsigned long)m.gif_frame, (unsigned long)m.gif_decode_us);

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, buf);
}

static esp_err_t h_files(httpd_req_t *req)
{
    storage_file_info_t *list = mem_alloc_psram(32 * sizeof(storage_file_info_t), true);
    if (!list) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
    int n = storage_mgr_list_files(FILE_TYPE_UNKNOWN, list, 32);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr_chunk(req, "[");
    char item[192];
    for (int i = 0; i < n; i++) {
        snprintf(item, sizeof(item), "%s{\"name\":\"%s\",\"type\":\"%s\",\"size\":%u}",
                 i > 0 ? "," : "",
                 list[i].name,
                 list[i].type == FILE_TYPE_PDF ? "pdf" : "gif",
                 (unsigned)list[i].size);
        httpd_resp_sendstr_chunk(req, item);
    }
    httpd_resp_sendstr_chunk(req, "]");
    httpd_resp_sendstr_chunk(req, NULL);
    free(list);
    return ESP_OK;
}

static esp_err_t h_upload(httpd_req_t *req)
{
    char name[STORAGE_MAX_NAME];
    if (!get_query_param(req, "name", name, sizeof(name))) {
        ESP_LOGW(TAG, "Upload rejected: missing ?name= parameter");
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing ?name= parameter");
    }
    /* Replace characters forbidden in FATFS filenames */
    for (size_t i = 0; name[i]; i++) {
        if (strchr("<>:\"/\\|?*", name[i]) != NULL || (unsigned char)name[i] < 0x20) {
            name[i] = '_';
        }
    }
    storage_file_type_t ftype = storage_mgr_detect_type(name);
    if (ftype == FILE_TYPE_UNKNOWN) {
        ESP_LOGW(TAG, "Upload rejected: unsupported file type '%s' (only .pdf or .gif allowed)", name);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Sai dinh dang file: chi ho tro .pdf hoac .gif");
    }

    if (req->content_len <= 0) {
        ESP_LOGW(TAG, "Upload rejected: empty file '%s'", name);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "File rong (0 bytes)");
    }

    uint64_t fs_total = 0, fs_free = 0;
    if (storage_mgr_get_space(&fs_total, &fs_free) == ESP_OK) {
        if ((uint64_t)req->content_len > fs_free) {
            char msg[128];
            snprintf(msg, sizeof(msg), "File qua kich thuoc (%u KB > %llu KB trong)",
                     (unsigned)(req->content_len / 1024), (unsigned long long)(fs_free / 1024));
            ESP_LOGW(TAG, "Upload rejected (%s): %s", name, msg);
            return send_err_status(req, "413 Payload Too Large", msg);
        }
    }

    char path[STORAGE_MAX_PATH];
    if (!storage_mgr_build_path(ftype, name, path, sizeof(path))) {
        ESP_LOGW(TAG, "Upload rejected: invalid/too long filename '%s'", name);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Ten file khong hop le hoac qua dai");
    }

    FILE *fp = fopen(path, "wb");
    if (!fp) {
        ESP_LOGE(TAG, "fopen(%s) failed: errno=%d (%s)", path, errno, strerror(errno));
        char errbuf[96];
        snprintf(errbuf, sizeof(errbuf), "Cannot open file (%d: %s)", errno, strerror(errno));
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, errbuf);
    }

    uint8_t *buf = malloc(HTTP_STREAM_CHUNK);
    if (!buf) {
        fclose(fp);
        unlink(path);
        ESP_LOGE(TAG, "OOM allocating %d byte upload chunk", HTTP_STREAM_CHUNK);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
    }

    size_t remaining = (size_t)req->content_len;
    size_t written_total = 0;
    bool ok = true;
    bool magic_checked = false;
    bool bad_magic = false;
    const char *fail_reason = "Stream write failed";

    while (remaining > 0) {
        int to_read = (remaining > HTTP_STREAM_CHUNK) ? HTTP_STREAM_CHUNK : (int)remaining;
        int r = httpd_req_recv(req, (char *)buf, to_read);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            ESP_LOGE(TAG, "httpd_req_recv failed: r=%d, rem=%u", r, (unsigned)remaining);
            fail_reason = "HTTP recv interrupted";
            ok = false;
            break;
        }
        if (!magic_checked && written_total == 0 && r >= 6) {
            magic_checked = true;
            if (ftype == FILE_TYPE_PDF && memcmp(buf, "%PDF-", 5) != 0) {
                ESP_LOGW(TAG, "Upload rejected (%s): invalid PDF header", name);
                bad_magic = true;
                ok = false;
                break;
            }
            if (ftype == FILE_TYPE_GIF && memcmp(buf, "GIF87a", 6) != 0 && memcmp(buf, "GIF89a", 6) != 0) {
                ESP_LOGW(TAG, "Upload rejected (%s): invalid GIF header", name);
                bad_magic = true;
                ok = false;
                break;
            }
        }
        size_t wn = fwrite(buf, 1, (size_t)r, fp);
        if (wn != (size_t)r) {
            ESP_LOGE(TAG, "fwrite(%s) failed: wn=%u/%d errno=%d (%s)",
                     path, (unsigned)wn, r, errno, strerror(errno));
            fail_reason = "Flash storage write failed";
            ok = false;
            break;
        }
        written_total += (size_t)r;
        remaining -= (size_t)r;
    }

    free(buf);
    if (fclose(fp) != 0 && ok) {
        ESP_LOGE(TAG, "fclose(%s) failed: errno=%d (%s)", path, errno, strerror(errno));
        fail_reason = "Flash close failed";
        ok = false;
    }

    if (!ok) {
        unlink(path);
        if (bad_magic) {
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Noi dung file sai dinh dang PDF/GIF");
        }
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, fail_reason);
    }

    ESP_LOGI(TAG, "Uploaded %s (%u bytes)", path, (unsigned)written_total);
    httpd_resp_sendstr(req, "Upload complete");
    return ESP_OK;
}

static esp_err_t h_delete_file(httpd_req_t *req)
{
    char t[16], name[STORAGE_MAX_NAME];
    if (!get_query_param(req, "type", t, sizeof(t)) ||
        !get_query_param(req, "name", name, sizeof(name))) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing type/name");
    }
    storage_file_type_t ft = (strcmp(t, "pdf") == 0) ? FILE_TYPE_PDF :
                             (strcmp(t, "gif") == 0) ? FILE_TYPE_GIF : FILE_TYPE_UNKNOWN;
    if (storage_mgr_delete_file(ft, name) != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Delete failed");
    }
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t h_ota(httpd_req_t *req)
{
    if (req->content_len <= 0) {
        ESP_LOGW(TAG, "OTA rejected: empty firmware image");
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Empty OTA image");
    }
    const esp_partition_t *next_part = esp_ota_get_next_update_partition(NULL);
    if (next_part && (size_t)req->content_len > next_part->size) {
        char msg[96];
        snprintf(msg, sizeof(msg), "Firmware qua kich thuoc (%u KB > %u KB OTA slot)",
                 (unsigned)(req->content_len / 1024), (unsigned)(next_part->size / 1024));
        ESP_LOGW(TAG, "OTA rejected: %s", msg);
        return send_err_status(req, "413 Payload Too Large", msg);
    }
    if (ota_mgr_begin((size_t)req->content_len) != ESP_OK) {
        ota_status_t st;
        ota_mgr_get_status(&st);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, st.last_error);
    }

    uint8_t *buf = malloc(HTTP_STREAM_CHUNK);
    if (!buf) {
        ota_mgr_abort();
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
    }

    size_t remaining = (size_t)req->content_len;
    bool ok = true;
    while (remaining > 0) {
        int to_read = (remaining > HTTP_STREAM_CHUNK) ? HTTP_STREAM_CHUNK : (int)remaining;
        int r = httpd_req_recv(req, (char *)buf, to_read);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            ok = false;
            break;
        }
        if (ota_mgr_write(buf, (size_t)r) != ESP_OK) {
            ok = false;
            break;
        }
        remaining -= (size_t)r;
    }
    free(buf);

    if (!ok || ota_mgr_end_and_reboot() != ESP_OK) {
        ota_status_t st;
        ota_mgr_get_status(&st);
        ota_mgr_abort();
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, st.last_error[0] ? st.last_error : "OTA failed");
    }

    return httpd_resp_sendstr(req, "OTA verified! Rebooting...");
}

static esp_err_t h_pdf_open(httpd_req_t *req)
{
    char name[STORAGE_MAX_NAME];
    if (!get_query_param(req, "name", name, sizeof(name))) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing name");
    }
    media_mgr_open_pdf(name, 0);
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t h_pdf_next(httpd_req_t *req) { media_mgr_pdf_next(); return httpd_resp_sendstr(req, "{\"ok\":true}"); }
static esp_err_t h_pdf_prev(httpd_req_t *req) { media_mgr_pdf_prev(); return httpd_resp_sendstr(req, "{\"ok\":true}"); }

static esp_err_t h_pdf_goto(httpd_req_t *req)
{
    char pg[16];
    if (get_query_param(req, "page", pg, sizeof(pg))) {
        media_mgr_pdf_goto((uint32_t)strtoul(pg, NULL, 10));
    }
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t h_gif_open(httpd_req_t *req)
{
    char name[STORAGE_MAX_NAME];
    if (!get_query_param(req, "name", name, sizeof(name))) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing name");
    }
    media_mgr_open_gif(name);
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t h_gif_play(httpd_req_t *req)    { media_mgr_gif_play(); return httpd_resp_sendstr(req, "{\"ok\":true}"); }
static esp_err_t h_gif_pause(httpd_req_t *req)   { media_mgr_gif_pause(); return httpd_resp_sendstr(req, "{\"ok\":true}"); }
static esp_err_t h_gif_restart(httpd_req_t *req) { media_mgr_gif_restart(); return httpd_resp_sendstr(req, "{\"ok\":true}"); }
static esp_err_t h_media_stop(httpd_req_t *req)  { media_mgr_stop(); return httpd_resp_sendstr(req, "{\"ok\":true}"); }

static esp_err_t h_display_frame1bit(httpd_req_t *req)
{
    if (req->content_len != EPD_BUF_SIZE) {
        ESP_LOGW(TAG, "frame1bit rejected: expected %d bytes, got %d", EPD_BUF_SIZE, req->content_len);
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Expected 5000 bytes (200x200 1-bit)");
    }

    uint8_t *fb = mem_alloc_psram(EPD_BUF_SIZE, true);
    if (!fb) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");

    size_t got = 0;
    while (got < EPD_BUF_SIZE) {
        int r = httpd_req_recv(req, (char *)fb + got, EPD_BUF_SIZE - got);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            free(fb);
            return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Recv failed");
        }
        got += (size_t)r;
    }

    char mode_s[16] = {0};
    disp_refresh_mode_t mode = DISP_REFRESH_PARTIAL;
    if (get_query_param(req, "mode", mode_s, sizeof(mode_s)) && strcmp(mode_s, "full") == 0) {
        mode = DISP_REFRESH_FULL;
    }

    media_mgr_stop();
    esp_err_t err = display_mgr_submit_1bit(fb, mode, 5000);
    free(fb);

    if (err != ESP_OK) {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Display busy/timeout");
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t h_file_download(httpd_req_t *req)
{
    char name[STORAGE_MAX_NAME];
    if (!get_query_param(req, "name", name, sizeof(name))) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing ?name=");
    }
    storage_file_type_t ft = storage_mgr_detect_type(name);
    char path[STORAGE_MAX_PATH];
    if (ft == FILE_TYPE_UNKNOWN || !storage_mgr_build_path(ft, name, path, sizeof(path))) {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid file");
    }
    FILE *fp = fopen(path, "rb");
    if (!fp) return httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Not found");

    httpd_resp_set_type(req, ft == FILE_TYPE_PDF ? "application/pdf" : "image/gif");
    uint8_t *buf = malloc(HTTP_STREAM_CHUNK);
    if (!buf) { fclose(fp); return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM"); }

    size_t n;
    while ((n = fread(buf, 1, HTTP_STREAM_CHUNK, fp)) > 0) {
        if (httpd_resp_send_chunk(req, (const char *)buf, (ssize_t)n) != ESP_OK) {
            break;
        }
    }
    httpd_resp_send_chunk(req, NULL, 0);
    free(buf);
    fclose(fp);
    return ESP_OK;
}

static esp_err_t h_reading_state(httpd_req_t *req)
{
    char book[STORAGE_MAX_NAME] = {0}, pg[16] = {0}, tot[16] = {0};
    if (get_query_param(req, "book", book, sizeof(book))) {
        reading_state_t rs = { 0 };
        strlcpy(rs.book_name, book, sizeof(rs.book_name));
        if (get_query_param(req, "page", pg, sizeof(pg))) rs.current_page = (uint32_t)strtoul(pg, NULL, 10);
        if (get_query_param(req, "total", tot, sizeof(tot))) rs.total_pages = (uint32_t)strtoul(tot, NULL, 10);
        storage_mgr_save_reading_state(&rs);
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

static esp_err_t h_wifi_scan(httpd_req_t *req)
{
    wifi_scan_item_t *list = mem_alloc_psram(20 * sizeof(wifi_scan_item_t), true);
    if (!list) return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OOM");
    int n = wifi_mgr_scan(list, 20);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr_chunk(req, "[");
    char item[128];
    for (int i = 0; i < n; i++) {
        snprintf(item, sizeof(item), "%s{\"ssid\":\"%s\",\"rssi\":%d,\"open\":%s}",
                 i > 0 ? "," : "",
                 list[i].ssid,
                 list[i].rssi,
                 list[i].authmode == 0 ? "true" : "false");
        httpd_resp_sendstr_chunk(req, item);
    }
    httpd_resp_sendstr_chunk(req, "]");
    httpd_resp_sendstr_chunk(req, NULL);
    free(list);
    return ESP_OK;
}

static esp_err_t h_settings_get(httpd_req_t *req)
{
    app_settings_t cfg;
    storage_mgr_load_settings(&cfg);
    char buf[384];
    snprintf(buf, sizeof(buf),
             "{\"sta_ssid\":\"%s\",\"sta_pass\":\"%s\",\"ap_ssid\":\"%s\",\"ap_pass\":\"%s\",\"gif_iv\":%u,\"gif_fr\":%u}",
             cfg.sta_ssid, cfg.sta_pass, cfg.ap_ssid, cfg.ap_pass,
             cfg.gif_interval_ms, cfg.gif_full_refresh_every);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, buf);
}

static esp_err_t h_settings_post(httpd_req_t *req)
{
    char body[512] = {0};
    int r = httpd_req_recv(req, body, sizeof(body) - 1);
    if (r <= 0) return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Empty body");

    app_settings_t cfg;
    storage_mgr_load_settings(&cfg);

    char val[65];
    if (httpd_query_key_value(body, "sta_ssid", val, sizeof(val)) == ESP_OK) url_decode(cfg.sta_ssid, val, sizeof(cfg.sta_ssid));
    if (httpd_query_key_value(body, "sta_pass", val, sizeof(val)) == ESP_OK) url_decode(cfg.sta_pass, val, sizeof(cfg.sta_pass));
    if (httpd_query_key_value(body, "ap_ssid", val, sizeof(val)) == ESP_OK)  url_decode(cfg.ap_ssid, val, sizeof(cfg.ap_ssid));
    if (httpd_query_key_value(body, "ap_pass", val, sizeof(val)) == ESP_OK)  url_decode(cfg.ap_pass, val, sizeof(cfg.ap_pass));
    if (httpd_query_key_value(body, "gif_iv", val, sizeof(val)) == ESP_OK) {
        uint16_t iv = (uint16_t)atoi(val);
        if (iv >= 200) cfg.gif_interval_ms = iv;
    }
    if (httpd_query_key_value(body, "gif_fr", val, sizeof(val)) == ESP_OK) {
        uint8_t fr = (uint8_t)atoi(val);
        if (fr >= 1) cfg.gif_full_refresh_every = fr;
    }

    storage_mgr_save_settings(&cfg);
    media_mgr_update_settings(&cfg);
    wifi_mgr_reconfigure(&cfg);
    return httpd_resp_sendstr(req, "Settings saved and applied");
}

esp_err_t web_server_init(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.max_uri_handlers = 20;
    config.stack_size = 8192;
    config.recv_wait_timeout = 30;
    config.send_wait_timeout = 30;

    httpd_handle_t srv = NULL;
    esp_err_t err = httpd_start(&srv, &config);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed: %s", esp_err_to_name(err));
        return err;
    }

    const httpd_uri_t uris[] = {
        { "/",                 HTTP_GET,    h_index,         NULL },
        { "/api/status",       HTTP_GET,    h_status,        NULL },
        { "/api/files",        HTTP_GET,    h_files,         NULL },
        { "/api/upload",       HTTP_POST,   h_upload,        NULL },
        { "/api/file",         HTTP_DELETE, h_delete_file,   NULL },
        { "/api/ota",          HTTP_POST,   h_ota,           NULL },
        { "/api/pdf/open",     HTTP_POST,   h_pdf_open,      NULL },
        { "/api/pdf/next",     HTTP_POST,   h_pdf_next,      NULL },
        { "/api/pdf/prev",     HTTP_POST,   h_pdf_prev,      NULL },
        { "/api/pdf/goto",     HTTP_POST,   h_pdf_goto,      NULL },
        { "/api/gif/open",     HTTP_POST,   h_gif_open,      NULL },
        { "/api/gif/play",     HTTP_POST,   h_gif_play,      NULL },
        { "/api/gif/pause",    HTTP_POST,   h_gif_pause,     NULL },
        { "/api/gif/restart",  HTTP_POST,   h_gif_restart,   NULL },
        { "/api/media/stop",         HTTP_POST,   h_media_stop,        NULL },
        { "/api/display/frame1bit",  HTTP_POST,   h_display_frame1bit, NULL },
        { "/api/file/download",      HTTP_GET,    h_file_download,     NULL },
        { "/api/reading/state",      HTTP_POST,   h_reading_state,     NULL },
        { "/api/wifi/scan",          HTTP_GET,    h_wifi_scan,         NULL },
        { "/api/settings",           HTTP_GET,    h_settings_get,      NULL },
        { "/api/settings",           HTTP_POST,   h_settings_post,     NULL },
    };

    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(srv, &uris[i]);
    }
    ESP_LOGI(TAG, "HTTP Web Server started on port %d", config.server_port);
    return ESP_OK;
}
