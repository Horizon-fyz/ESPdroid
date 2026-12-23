#include "ed_wifi.h"

#include <dirent.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>

#include "ed_apps.h"
#include "ed_online.h"
#include "ed_sys.h"
#include "esp_event.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"

extern const char _binary_index_html_start[];

static const char *TAG = "ed_wifi";

static bool s_nvs_ok;
static bool s_netif_ok;
static bool s_driver_ok;
static esp_netif_t *s_ap_netif;
static esp_netif_t *s_sta_netif;
static httpd_handle_t s_server;
static volatile bool s_ap_started;
static volatile bool s_http_running;
static volatile bool s_wifi_started;
static volatile bool s_sta_started;
static volatile bool s_scanning;
static volatile bool s_sta_connected;
static volatile bool s_sta_wanted;
static bool s_ap_wanted;
static char s_ssid[40] = "ESP-Droid";
static char s_ip[24] = "192.168.4.1";
static char s_sta_ssid[40];
static char s_sta_pass[72];
static char s_sta_ip[24];
static wifi_config_t s_ap_cfg;
static bool s_ap_cfg_valid;

static portMUX_TYPE s_req_lock = portMUX_INITIALIZER_UNLOCKED;
static volatile bool s_req_pending;
static int s_req_kind;
static char s_req_name[96];

static void post_request(int kind, const char *name)
{
    char copy[96];
    snprintf(copy, sizeof(copy), "%s", name);
    taskENTER_CRITICAL(&s_req_lock);
    if (!s_req_pending) {
        snprintf(s_req_name, sizeof(s_req_name), "%s", copy);
        s_req_kind = kind;
        s_req_pending = true;
    }
    taskEXIT_CRITICAL(&s_req_lock);
}

bool ed_wifi_take_request(char *name, int namesz, int *kind)
{
    bool has = false;
    taskENTER_CRITICAL(&s_req_lock);
    if (s_req_pending) {
        if (name && namesz > 0) snprintf(name, namesz, "%s", s_req_name);
        if (kind) *kind = s_req_kind;
        s_req_pending = false;
        has = true;
    }
    taskEXIT_CRITICAL(&s_req_lock);
    return has;
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_AP_START) {
            s_ap_started = true;
            ESP_LOGI(TAG, "AP started");
        } else if (id == WIFI_EVENT_AP_STOP) {
            s_ap_started = false;
            ESP_LOGI(TAG, "AP stopped");
        } else if (id == WIFI_EVENT_STA_START) {
            s_sta_started = true;
            if (!s_scanning && s_sta_wanted && s_sta_ssid[0]) esp_wifi_connect();
        } else if (id == WIFI_EVENT_STA_STOP) {
            s_sta_started = false;
            s_sta_connected = false;
            s_sta_ip[0] = 0;
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            s_sta_connected = false;
            s_sta_ip[0] = 0;
            /* 扫描期间不要自动重连，否则会打断/中止扫描（ESP_ERR_WIFI_STATE） */
            if (!s_scanning && s_sta_wanted && s_sta_ssid[0] && s_wifi_started) {
                esp_wifi_connect();
            }
        }
    } else if (base == IP_EVENT) {
        if (id == IP_EVENT_STA_GOT_IP && data) {
            const ip_event_got_ip_t *ev = (const ip_event_got_ip_t *)data;
            esp_ip4addr_ntoa(&ev->ip_info.ip, s_sta_ip, sizeof(s_sta_ip));
            s_sta_connected = true;
            ESP_LOGI(TAG, "STA got ip %s", s_sta_ip);
        } else if (id == IP_EVENT_STA_LOST_IP) {
            s_sta_connected = false;
            s_sta_ip[0] = 0;
        }
    }
}

/* 失败返回负的错误码（屏幕会显示 0xXXXX），便于真机定位 */
static int ensure_core(void)
{
    if (!s_nvs_ok) {
        esp_err_t ret = nvs_flash_init();
        if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
            nvs_flash_erase();
            ret = nvs_flash_init();
        }
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "nvs init failed: %s (0x%x)", esp_err_to_name(ret), ret);
            return -0x1001;
        }
        s_nvs_ok = true;
    }
    if (!s_netif_ok) {
        /* 与官方 examples/wifi/scan 一致：先初始化 netif 与默认事件循环，只创建 STA netif；
           AP netif 在真正开启热点时再创建 */
        esp_err_t ret = esp_netif_init();
        if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
            ESP_LOGE(TAG, "netif init failed: %s (0x%x)", esp_err_to_name(ret), ret);
            return -0x1002;
        }
        ret = esp_event_loop_create_default();
        if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
            ESP_LOGE(TAG, "event loop failed: %s (0x%x)", esp_err_to_name(ret), ret);
            return -0x1003;
        }
        s_sta_netif = esp_netif_create_default_wifi_sta();
        if (!s_sta_netif) {
            ESP_LOGE(TAG, "create sta netif failed");
            return -0x1004;
        }
        s_netif_ok = true;
    }
    if (!s_driver_ok) {
        wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
        esp_err_t ret = esp_wifi_init(&init_cfg);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "wifi init failed: %s (0x%x)", esp_err_to_name(ret), ret);
            return -0x1006;
        }
        esp_wifi_set_storage(WIFI_STORAGE_RAM);
        esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL, NULL);
        esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL, NULL);
        esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_LOST_IP, wifi_event_handler, NULL, NULL);
        s_driver_ok = true;
        ESP_LOGI(TAG, "wifi driver initialized");
    }
    return 0;
}

static int ensure_ap_netif(void)
{
    if (s_ap_netif) return 0;
    s_ap_netif = esp_netif_create_default_wifi_ap();
    if (!s_ap_netif) {
        ESP_LOGE(TAG, "create ap netif failed");
        return -0x1005;
    }
    return 0;
}

static esp_err_t apply_sta_config(void)
{
    wifi_config_t wcfg;
    memset(&wcfg, 0, sizeof(wcfg));
    size_t sl = strlen(s_sta_ssid);
    if (sl > sizeof(wcfg.sta.ssid)) sl = sizeof(wcfg.sta.ssid);
    memcpy(wcfg.sta.ssid, s_sta_ssid, sl);
    size_t pl = strlen(s_sta_pass);
    if (pl > sizeof(wcfg.sta.password)) pl = sizeof(wcfg.sta.password);
    memcpy(wcfg.sta.password, s_sta_pass, pl);
    wcfg.sta.threshold.authmode = WIFI_AUTH_OPEN;
    wcfg.sta.pmf_cfg.capable = true;
    wcfg.sta.pmf_cfg.required = false;
    return esp_wifi_set_config(WIFI_IF_STA, &wcfg);
}

static void url_decode(const char *in, char *out, int outsz)
{
    int o = 0;
    for (const char *p = in; *p && o < outsz - 1; p++) {
        if (*p == '%' && p[1] && p[2]) {
            char hex[3] = {p[1], p[2], 0};
            char *end = NULL;
            long v = strtol(hex, &end, 16);
            if (end && *end == 0) {
                out[o++] = (char)v;
                p += 2;
                continue;
            }
        }
        out[o++] = (*p == '+') ? ' ' : *p;
    }
    out[o] = 0;
}

static bool query_name(httpd_req_t *req, char *out, int outsz)
{
    char qbuf[512];
    out[0] = 0;
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) != ESP_OK) return false;
    char val[384];
    if (httpd_query_key_value(qbuf, "name", val, sizeof(val)) != ESP_OK) return false;
    url_decode(val, out, outsz);
    return out[0] != 0;
}

static bool query_value(httpd_req_t *req, const char *key, char *out, int outsz)
{
    char qbuf[512];
    out[0] = 0;
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) != ESP_OK) return false;
    char val[420];
    if (httpd_query_key_value(qbuf, key, val, sizeof(val)) != ESP_OK) return false;
    url_decode(val, out, outsz);
    return out[0] != 0;
}

static bool valid_file_name(const char *n)
{
    if (!n || !n[0]) return false;
    size_t len = strlen(n);
    if (len > 90 || n[0] == '.') return false;
    if (strstr(n, "..") || strchr(n, '/') || strchr(n, '\\')) return false;
    for (size_t i = 0; i < len; i++) {
        if ((unsigned char)n[i] < 0x20) return false;
    }
    return true;
}

static bool has_ext(const char *name, const char *ext)
{
    size_t nl = strlen(name), el = strlen(ext);
    return nl > el && strcasecmp(name + nl - el, ext) == 0;
}

typedef struct {
    char *buf;
    size_t len, cap;
} sb_t;

static void sb_reserve(sb_t *sb, size_t extra)
{
    if (sb->len + extra + 1 <= sb->cap) return;
    size_t ncap = sb->cap ? sb->cap * 2 : 512;
    while (ncap < sb->len + extra + 1) ncap *= 2;
    char *nb = (char *)realloc(sb->buf, ncap);
    if (!nb) return;
    sb->buf = nb;
    sb->cap = ncap;
}

static void sb_addf(sb_t *sb, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int need = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (need <= 0) return;
    sb_reserve(sb, (size_t)need);
    if (!sb->buf || sb->len + (size_t)need + 1 > sb->cap) return;
    va_start(ap, fmt);
    vsnprintf(sb->buf + sb->len, (size_t)need + 1, fmt, ap);
    va_end(ap);
    sb->len += (size_t)need;
    sb->buf[sb->len] = 0;
}

static void sb_add_str(sb_t *sb, const char *s)
{
    sb_addf(sb, "\"");
    for (const unsigned char *p = (const unsigned char *)(s ? s : ""); *p; p++) {
        if (*p == '"') sb_addf(sb, "\\\"");
        else if (*p == '\\') sb_addf(sb, "\\\\");
        else if (*p == '\n') sb_addf(sb, "\\n");
        else if (*p == '\r') sb_addf(sb, "\\r");
        else if (*p == '\t') sb_addf(sb, "\\t");
        else if (*p < 0x20) sb_addf(sb, "\\u%04x", *p);
        else sb_addf(sb, "%c", *p);
    }
    sb_addf(sb, "\"");
}

static esp_err_t send_sb(httpd_req_t *req, sb_t *sb)
{
    if (!sb->buf) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    esp_err_t ret = httpd_resp_sendstr(req, sb->buf);
    free(sb->buf);
    sb->buf = NULL;
    return ret;
}

static esp_err_t root_get(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, _binary_index_html_start, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t files_get(httpd_req_t *req)
{
    sb_t sb = {0};
    sb_addf(&sb, "{\"files\":[");
    const char *dirp = ed_sys.upload_dir[0] ? ed_sys.upload_dir : "/nand/espdroid/upload";
    DIR *d = opendir(dirp);
    int first = 1;
    if (d) {
        struct dirent *de;
        while ((de = readdir(d)) != NULL) {
            if (de->d_name[0] == '.') continue;
            if (!has_ext(de->d_name, ".apk")) continue;
            char path[256];
            ed_path_join(path, sizeof(path), dirp, de->d_name);
            struct stat st;
            long sz = (stat(path, &st) == 0) ? (long)st.st_size : 0;
            if (!first) sb_addf(&sb, ",");
            first = 0;
            sb_addf(&sb, "{\"name\":");
            sb_add_str(&sb, de->d_name);
            sb_addf(&sb, ",\"size\":%ld}", sz);
        }
        closedir(d);
    }
    sb_addf(&sb, "]}");
    return send_sb(req, &sb);
}

static esp_err_t apps_get(httpd_req_t *req)
{
    sb_t sb = {0};
    sb_addf(&sb, "{\"apps\":[");
    int n = ed_apps_count();
    int first = 1;
    for (int i = 0; i < n; i++) {
        const ed_app_t *a = ed_apps_get(i);
        if (!a) continue;
        if (!first) sb_addf(&sb, ",");
        first = 0;
        sb_addf(&sb, "{\"label\":");
        sb_add_str(&sb, a->label);
        sb_addf(&sb, ",\"package\":");
        sb_add_str(&sb, a->package);
        sb_addf(&sb, ",\"version\":");
        sb_add_str(&sb, a->version);
        sb_addf(&sb, ",\"compat\":%d,\"executor\":", a->compat ? 1 : 0);
        sb_add_str(&sb, ed_apps_executor_name(a->executor));
        sb_addf(&sb, "}");
    }
    sb_addf(&sb, "]}");
    return send_sb(req, &sb);
}

static esp_err_t status_get(httpd_req_t *req)
{
    sb_t sb = {0};
    sb_addf(&sb, "{\"pending\":%d,\"ap\":%s}", s_req_pending ? 1 : 0, s_ap_started ? "true" : "false");
    return send_sb(req, &sb);
}

static esp_err_t time_post(httpd_req_t *req)
{
    char qbuf[128], val[24];
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) == ESP_OK &&
        httpd_query_key_value(qbuf, "t", val, sizeof(val)) == ESP_OK) {
        long long ts = atoll(val);
        if (ts > 1700000000LL && ts < 2500000000LL) {
            struct timeval tv = {(time_t)ts, 0};
            settimeofday(&tv, NULL);
            ESP_LOGI(TAG, "clock synced from browser: %lld", ts);
        }
    }
    sb_t sb = {0};
    sb_addf(&sb, "{\"ok\":true}");
    return send_sb(req, &sb);
}

static esp_err_t upload_post(httpd_req_t *req)
{
    char name[96];
    if (!query_name(req, name, sizeof(name)) || !valid_file_name(name)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid file name");
        return ESP_FAIL;
    }
    bool is_apk = has_ext(name, ".apk");
    bool is_txt = has_ext(name, ".txt");
    if (!is_apk && !is_txt) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "only .apk or .txt supported");
        return ESP_FAIL;
    }
    long max_len = is_txt ? (24L * 1024 * 1024) : (150L * 1024 * 1024);
    if (req->content_len <= 0 || (long)req->content_len > max_len) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid size");
        return ESP_FAIL;
    }
    const char *dirp = is_txt ? ed_sys.books_dir : ed_sys.upload_dir;
    if (!dirp[0]) dirp = is_txt ? "/nand/espdroid/books" : "/nand/espdroid/upload";
    mkdir(dirp, 0755);
    char tmp[192], final_path[192];
    ed_path_join(tmp, sizeof(tmp), dirp, is_txt ? ".book.tmp" : ".upload.tmp");
    ed_path_join(final_path, sizeof(final_path), dirp, name);
    FILE *f = fopen(tmp, "wb");
    if (!f) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "open failed");
        return ESP_FAIL;
    }
    uint8_t *buf = (uint8_t *)malloc(8192);
    if (!buf) {
        fclose(f);
        remove(tmp);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
        return ESP_FAIL;
    }
    int remaining = req->content_len;
    bool ok = true;
    ESP_LOGI(TAG, "upload start: %s (%d bytes)", name, remaining);
    while (remaining > 0) {
        int want = remaining > 8192 ? 8192 : remaining;
        int r = httpd_req_recv(req, (char *)buf, want);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0) {
            ok = false;
            break;
        }
        if (fwrite(buf, 1, (size_t)r, f) != (size_t)r) {
            ok = false;
            break;
        }
        remaining -= r;
    }
    fclose(f);
    free(buf);
    if (!ok) {
        remove(tmp);
        ESP_LOGE(TAG, "upload failed: %s", name);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "write failed");
        return ESP_FAIL;
    }
    remove(final_path);
    if (rename(tmp, final_path) != 0) {
        remove(tmp);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "rename failed");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "upload done: %s (%s)", name, is_txt ? "txt" : "apk");
    sb_t sb = {0};
    sb_addf(&sb, "{\"ok\":true,\"type\":\"%s\",\"name\":", is_txt ? "txt" : "apk");
    sb_add_str(&sb, name);
    sb_addf(&sb, "}");
    return send_sb(req, &sb);
}

static esp_err_t install_post(httpd_req_t *req)
{
    char name[96];
    if (!query_name(req, name, sizeof(name)) || !valid_file_name(name) || !has_ext(name, ".apk")) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid name");
        return ESP_FAIL;
    }
    char path[192];
    ed_path_join(path, sizeof(path), ed_sys.upload_dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "file not found");
        return ESP_FAIL;
    }
    fclose(f);
    if (s_req_pending) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "busy");
        return ESP_FAIL;
    }
    post_request(1, name);
    sb_t sb = {0};
    sb_addf(&sb, "{\"ok\":true}");
    return send_sb(req, &sb);
}

static esp_err_t delete_post(httpd_req_t *req)
{
    char name[96];
    if (!query_name(req, name, sizeof(name)) || !valid_file_name(name)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "invalid name");
        return ESP_FAIL;
    }
    char path[192];
    ed_path_join(path, sizeof(path), ed_sys.upload_dir, name);
    remove(path);
    sb_t sb = {0};
    sb_addf(&sb, "{\"ok\":true}");
    return send_sb(req, &sb);
}

static void wait_sta_started(void)
{
    for (int i = 0; i < 300 && !s_sta_started; i++) {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static int scan_collect(ed_wifi_ap_t *out, int max)
{
    uint16_t num = 0;
    esp_err_t err = esp_wifi_scan_get_ap_num(&num);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "scan: get_ap_num failed: %s (0x%x)", esp_err_to_name(err), err);
        esp_wifi_clear_ap_list();
        return -0x3001;
    }
    ESP_LOGI(TAG, "scan: total %u AP(s)", (unsigned)num);
    if (num == 0) {
        esp_wifi_clear_ap_list();
        return 0;
    }
    if (num > 30) num = 30;
    wifi_ap_record_t *recs = (wifi_ap_record_t *)calloc(num, sizeof(wifi_ap_record_t));
    if (!recs) {
        ESP_LOGE(TAG, "scan: no memory for %u records", (unsigned)num);
        esp_wifi_clear_ap_list();
        return -0x3002;
    }
    uint16_t got = num;
    err = esp_wifi_scan_get_ap_records(&got, recs);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "scan: get_ap_records failed: %s (0x%x)", esp_err_to_name(err), err);
        free(recs);
        esp_wifi_clear_ap_list();
        return -0x3003;
    }
    for (int i = 0; i < (int)got; i++) {
        for (int j = i + 1; j < (int)got; j++) {
            if (recs[j].rssi > recs[i].rssi) {
                wifi_ap_record_t t = recs[i];
                recs[i] = recs[j];
                recs[j] = t;
            }
        }
    }
    int count = 0;
    for (int i = 0; i < (int)got && count < max; i++) {
        char name[33];
        snprintf(name, sizeof(name), "%.32s", (const char *)recs[i].ssid);
        if (!name[0]) continue;
        bool dup = false;
        for (int k = 0; k < count; k++) {
            if (strcmp(out[k].ssid, name) == 0) {
                dup = true;
                break;
            }
        }
        if (dup) continue;
        snprintf(out[count].ssid, sizeof(out[count].ssid), "%s", name);
        out[count].rssi = recs[i].rssi;
        out[count].auth = (int)recs[i].authmode;
        count++;
    }
    free(recs);
    return count;
}

/* 照搬官方 examples/wifi/scan/main/scan.c 的流程：
   STA 模式 -> esp_wifi_start() -> esp_wifi_scan_start(NULL, true)
   -> esp_wifi_scan_get_ap_num() -> esp_wifi_scan_get_ap_records()
   扫描结束后再恢复热点 / 已保存的联网配置 */
static int scan_impl(ed_wifi_ap_t *out, int max)
{
    if (!out || max <= 0) return -0x0001;
    int rc = ensure_core();
    if (rc != 0) return rc;

    const bool restore_ap = s_ap_wanted && s_ap_cfg_valid;
    const bool restore_sta = s_sta_wanted && s_sta_ssid[0] != 0;

    s_scanning = true;
    /* 先停掉原有射频，干净地从 STA 模式开始扫描 */
    if (s_wifi_started) {
        esp_wifi_stop();
        s_wifi_started = false;
    }
    s_sta_started = false;
    s_ap_started = false;
    s_sta_connected = false;
    s_sta_ip[0] = 0;

    esp_err_t err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "scan: set_mode failed: %s (0x%x)", esp_err_to_name(err), err);
        rc = -(0x1007 | ((int)err & 0xFF));
        goto restore;
    }
    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "scan: start failed: %s (0x%x)", esp_err_to_name(err), err);
        rc = -(0x1009 | ((int)err & 0xFF));
        goto restore;
    }
    s_wifi_started = true;
    wait_sta_started();
    ESP_LOGI(TAG, "scan: start scan (sta_started=%d)", s_sta_started ? 1 : 0);

    err = esp_wifi_scan_start(NULL, true);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "scan_start failed: %s (0x%x)", esp_err_to_name(err), err);
        rc = -(0x2000 | ((int)err & 0xFFF));
    } else {
        rc = scan_collect(out, max);
    }

restore:
    s_scanning = false;
    if (restore_ap) {
        /* 恢复热点 + STA 配置，重新以 APSTA 启动 */
        if (s_wifi_started) {
            esp_wifi_stop();
            s_wifi_started = false;
        }
        s_sta_started = false;
        s_ap_started = false;
        s_sta_connected = false;
        if (esp_wifi_set_mode(WIFI_MODE_APSTA) == ESP_OK) {
            if (restore_sta) apply_sta_config();
            esp_wifi_set_config(WIFI_IF_AP, &s_ap_cfg);
            if (esp_wifi_start() == ESP_OK) {
                s_wifi_started = true;
            } else {
                ESP_LOGE(TAG, "scan: restore APSTA start failed");
            }
        } else {
            ESP_LOGE(TAG, "scan: restore APSTA mode failed");
        }
    } else if (restore_sta) {
        /* 保持 STA 运行，重新应用配置并发起连接 */
        if (apply_sta_config() == ESP_OK && s_wifi_started) {
            esp_wifi_connect();
        }
    } else if (s_wifi_started) {
        /* 既不连网也不开热点：关闭射频省电 */
        esp_wifi_stop();
        s_wifi_started = false;
    }
    if (rc >= 0) ESP_LOGI(TAG, "scan: done, %d AP(s)", rc);
    else ESP_LOGE(TAG, "scan: failed (code 0x%X)", -rc);
    return rc;
}

int ed_wifi_scan(ed_wifi_ap_t *out, int max)
{
    return scan_impl(out, max);
}

int ed_wifi_scan_device(ed_wifi_ap_t *out, int max)
{
    return scan_impl(out, max);
}

static esp_err_t net_get(httpd_req_t *req)
{
    sb_t sb = {0};
    bool connected = s_sta_connected;
    sb_addf(&sb, "{\"connected\":%s,\"configured\":%s,\"ssid\":", connected ? "true" : "false",
            s_sta_ssid[0] ? "true" : "false");
    sb_add_str(&sb, s_sta_ssid);
    sb_addf(&sb, ",\"ip\":");
    sb_add_str(&sb, s_sta_ip);
    sb_addf(&sb, ",\"cookie\":%s}", (ed_online_cookie() && ed_online_cookie()[0]) ? "true" : "false");
    return send_sb(req, &sb);
}

static esp_err_t scan_get(httpd_req_t *req)
{
    ed_wifi_ap_t items[12];
    int n = ed_wifi_scan(items, 12);
    sb_t sb = {0};
    if (n < 0) {
        sb_addf(&sb, "{\"ok\":false,\"aps\":[]}");
        return send_sb(req, &sb);
    }
    sb_addf(&sb, "{\"ok\":true,\"aps\":[");
    for (int i = 0; i < n; i++) {
        if (i) sb_addf(&sb, ",");
        sb_addf(&sb, "{\"ssid\":");
        sb_add_str(&sb, items[i].ssid);
        sb_addf(&sb, ",\"rssi\":%d,\"auth\":%d}", items[i].rssi, items[i].auth);
    }
    sb_addf(&sb, "]}");
    return send_sb(req, &sb);
}

static esp_err_t wifi_post(httpd_req_t *req)
{
    char ssid[40], pass[72];
    if (!query_value(req, "ssid", ssid, sizeof(ssid)) || !ssid[0]) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "missing ssid");
        return ESP_FAIL;
    }
    query_value(req, "pass", pass, sizeof(pass));
    int rc = ed_wifi_sta_connect(ssid, pass);
    sb_t sb = {0};
    sb_addf(&sb, "{\"ok\":%s}", rc == 0 ? "true" : "false");
    return send_sb(req, &sb);
}

static esp_err_t cookie_post(httpd_req_t *req)
{
    int len = req->content_len;
    if (len < 0) len = 0;
    if (len > 4000) len = 4000;
    char *buf = (char *)malloc((size_t)len + 1);
    if (!buf) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "oom");
        return ESP_FAIL;
    }
    int got = 0;
    while (got < len) {
        int r = httpd_req_recv(req, buf + got, len - got);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0) break;
        got += r;
    }
    buf[got] = 0;
    bool ok = ed_online_set_cookie(buf);
    free(buf);
    sb_t sb = {0};
    sb_addf(&sb, "{\"ok\":%s}", ok ? "true" : "false");
    return send_sb(req, &sb);
}

static esp_err_t search_post(httpd_req_t *req)
{
    char q[72];
    if (!query_value(req, "q", q, sizeof(q)) || !q[0]) {
        sb_t sb = {0};
        sb_addf(&sb, "{\"ok\":false,\"error\":\"empty\"}");
        return send_sb(req, &sb);
    }
    if (s_req_pending) {
        sb_t sb = {0};
        sb_addf(&sb, "{\"ok\":false,\"error\":\"busy\"}");
        return send_sb(req, &sb);
    }
    post_request(3, q);
    sb_t sb = {0};
    sb_addf(&sb, "{\"ok\":true}");
    return send_sb(req, &sb);
}

static esp_err_t start_http(void)
{
    if (s_server) return ESP_OK;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.stack_size = 10240;
    config.max_uri_handlers = 16;
    config.max_open_sockets = 4;
    config.lru_purge_enable = true;
    config.recv_wait_timeout = 10;
    config.send_wait_timeout = 10;
    if (httpd_start(&s_server, &config) != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed");
        s_server = NULL;
        return ESP_FAIL;
    }
    static const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = root_get, .user_ctx = NULL},
        {.uri = "/api/files", .method = HTTP_GET, .handler = files_get, .user_ctx = NULL},
        {.uri = "/api/apps", .method = HTTP_GET, .handler = apps_get, .user_ctx = NULL},
        {.uri = "/api/status", .method = HTTP_GET, .handler = status_get, .user_ctx = NULL},
        {.uri = "/api/time", .method = HTTP_POST, .handler = time_post, .user_ctx = NULL},
        {.uri = "/api/upload", .method = HTTP_POST, .handler = upload_post, .user_ctx = NULL},
        {.uri = "/api/install", .method = HTTP_POST, .handler = install_post, .user_ctx = NULL},
        {.uri = "/api/delete", .method = HTTP_POST, .handler = delete_post, .user_ctx = NULL},
        {.uri = "/api/net", .method = HTTP_GET, .handler = net_get, .user_ctx = NULL},
        {.uri = "/api/scan", .method = HTTP_GET, .handler = scan_get, .user_ctx = NULL},
        {.uri = "/api/wifi", .method = HTTP_POST, .handler = wifi_post, .user_ctx = NULL},
        {.uri = "/api/cookie", .method = HTTP_POST, .handler = cookie_post, .user_ctx = NULL},
        {.uri = "/api/search", .method = HTTP_POST, .handler = search_post, .user_ctx = NULL},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(s_server, &uris[i]);
    }
    s_http_running = true;
    return ESP_OK;
}

int ed_wifi_start_ap(void)
{
    if (s_ap_started && s_http_running) return 0;
    int rc = ensure_core();
    if (rc != 0) return rc;
    rc = ensure_ap_netif();
    if (rc != 0) return rc;
    uint8_t mac[6] = {0};
    if (esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP) != ESP_OK) {
        esp_wifi_get_mac(WIFI_IF_AP, mac);
    }
    snprintf(s_ssid, sizeof(s_ssid), "ESP-Droid-%02X%02X", mac[4], mac[5]);
    wifi_config_t wcfg;
    memset(&wcfg, 0, sizeof(wcfg));
    snprintf((char *)wcfg.ap.ssid, sizeof(wcfg.ap.ssid), "%s", s_ssid);
    wcfg.ap.ssid_len = (uint8_t)strlen(s_ssid);
    snprintf((char *)wcfg.ap.password, sizeof(wcfg.ap.password), "12345678");
    wcfg.ap.channel = 6;
    wcfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    wcfg.ap.max_connection = 4;
    wcfg.ap.pmf_cfg.required = false;
    s_ap_cfg = wcfg;
    s_ap_cfg_valid = true;
    s_ap_wanted = true;
    esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (s_sta_ssid[0]) apply_sta_config();
    esp_err_t ret = esp_wifi_set_config(WIFI_IF_AP, &wcfg);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "set AP config failed: %s", esp_err_to_name(ret));
        return -1;
    }
    s_ap_started = false;
    if (!s_wifi_started) {
        ret = esp_wifi_start();
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "wifi start failed: %s", esp_err_to_name(ret));
            return -1;
        }
        s_wifi_started = true;
    }
    if (s_sta_wanted && s_sta_ssid[0] && !s_sta_connected) esp_wifi_connect();
    esp_netif_ip_info_t ipinfo;
    if (s_ap_netif && esp_netif_get_ip_info(s_ap_netif, &ipinfo) == ESP_OK && ipinfo.ip.addr) {
        esp_ip4addr_ntoa(&ipinfo.ip, s_ip, sizeof(s_ip));
    }
    if (start_http() != ESP_OK) {
        esp_wifi_stop();
        s_wifi_started = false;
        return -1;
    }
    ESP_LOGI(TAG, "AP starting: ssid=%s ip=%s", s_ssid, s_ip);
    return 0;
}

void ed_wifi_stop_ap(void)
{
    if (s_server) {
        httpd_stop(s_server);
        s_server = NULL;
    }
    s_http_running = false;
    s_ap_started = false;
    s_ap_wanted = false;
    if (!s_driver_ok || !s_wifi_started) return;
    if (s_sta_ssid[0]) {
        esp_wifi_set_mode(WIFI_MODE_STA);
        if (s_sta_wanted && !s_sta_connected) esp_wifi_connect();
    } else {
        esp_wifi_stop();
        s_wifi_started = false;
    }
}

bool ed_wifi_active(void)
{
    return s_ap_started && s_http_running;
}

const char *ed_wifi_ssid(void)
{
    return s_ssid;
}

const char *ed_wifi_ip(void)
{
    return s_ip;
}

void ed_wifi_boot(void)
{
    int rc = ensure_core();
    if (rc != 0) {
        ESP_LOGE(TAG, "boot: wifi init failed (code 0x%X)", -rc);
        return;
    }
    const char *ssid = ed_prefs_get("wifi_ssid", "");
    const char *pass = ed_prefs_get("wifi_pass", "");
    if (!ssid || !ssid[0]) return;
    snprintf(s_sta_ssid, sizeof(s_sta_ssid), "%s", ssid);
    snprintf(s_sta_pass, sizeof(s_sta_pass), "%s", pass ? pass : "");
    s_sta_wanted = true;
    s_sta_connected = false;
    s_sta_ip[0] = 0;
    esp_wifi_set_mode(WIFI_MODE_STA);
    apply_sta_config();
    if (!s_wifi_started) {
        if (esp_wifi_start() == ESP_OK) s_wifi_started = true;
    }
    ESP_LOGI(TAG, "STA boot: ssid=%s", s_sta_ssid);
}

int ed_wifi_sta_connect(const char *ssid, const char *pass)
{
    if (!ssid || !ssid[0]) return -1;
    int rc = ensure_core();
    if (rc != 0) {
        ESP_LOGE(TAG, "sta connect: init failed (code 0x%X)", -rc);
        return rc;
    }
    if (s_ap_wanted) {
        rc = ensure_ap_netif();
        if (rc != 0) return rc;
    }
    snprintf(s_sta_ssid, sizeof(s_sta_ssid), "%s", ssid);
    snprintf(s_sta_pass, sizeof(s_sta_pass), "%s", pass ? pass : "");
    ed_prefs_set("wifi_ssid", s_sta_ssid);
    ed_prefs_set("wifi_pass", s_sta_pass);
    s_sta_wanted = true;
    s_sta_connected = false;
    s_sta_ip[0] = 0;
    wifi_mode_t mode = s_ap_wanted ? WIFI_MODE_APSTA : WIFI_MODE_STA;
    esp_err_t err = esp_wifi_set_mode(mode);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sta connect: set_mode failed: %s (0x%x)", esp_err_to_name(err), err);
        return -1;
    }
    err = apply_sta_config();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "sta connect: set_config failed: %s (0x%x)", esp_err_to_name(err), err);
        return -1;
    }
    if (!s_wifi_started) {
        err = esp_wifi_start();
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "sta connect: start failed: %s (0x%x)", esp_err_to_name(err), err);
            return -1;
        }
        s_wifi_started = true;
    } else {
        esp_wifi_disconnect();
        esp_wifi_connect();
    }
    ESP_LOGI(TAG, "STA connect requested: ssid=%s", s_sta_ssid);
    return 0;
}

bool ed_wifi_sta_connected(void)
{
    return s_sta_connected;
}

const char *ed_wifi_sta_ip(void)
{
    return s_sta_ip;
}

const char *ed_wifi_sta_ssid(void)
{
    return s_sta_ssid;
}

char *ed_wifi_http_get(const char *url, int *out_len, int timeout_ms)
{
    static char *s_http_buf;
    static size_t s_http_cap;
    if (out_len) *out_len = 0;
    if (!url) return NULL;
    esp_http_client_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.url = url;
    cfg.method = HTTP_METHOD_GET;
    cfg.timeout_ms = timeout_ms > 0 ? timeout_ms : 12000;
    cfg.buffer_size = 2048;
    cfg.buffer_size_tx = 512;
    cfg.max_redirection_count = 3;
    cfg.user_agent = "ESP-Droid/1.0";
    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return NULL;
    esp_http_client_set_header(client, "Accept", "*/*");
    esp_err_t err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        esp_http_client_cleanup(client);
        return NULL;
    }
    esp_http_client_fetch_headers(client);
    int status = esp_http_client_get_status_code(client);
    if (status != 200) {
        ESP_LOGW(TAG, "http_get status=%d", status);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return NULL;
    }
    const size_t max_len = 512 * 1024;
    if (s_http_cap < 8192) {
        char *nb = (char *)realloc(s_http_buf, 8192);
        if (!nb) {
            esp_http_client_close(client);
            esp_http_client_cleanup(client);
            return NULL;
        }
        s_http_buf = nb;
        s_http_cap = 8192;
    }
    size_t len = 0;
    bool ok = true;
    for (;;) {
        if (len + 4096 + 1 > s_http_cap) {
            if (s_http_cap >= max_len) {
                ok = false;
                break;
            }
            size_t ncap = s_http_cap * 2;
            if (ncap > max_len) ncap = max_len;
            char *nb = (char *)realloc(s_http_buf, ncap);
            if (!nb) {
                ok = false;
                break;
            }
            s_http_buf = nb;
            s_http_cap = ncap;
        }
        int r = esp_http_client_read(client, s_http_buf + len, (int)(s_http_cap - len - 1));
        if (r < 0) {
            ok = false;
            break;
        }
        if (r == 0) break;
        len += (size_t)r;
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (!ok || len == 0) return NULL;
    s_http_buf[len] = 0;
    if (out_len) *out_len = (int)len;
    return s_http_buf;
}
