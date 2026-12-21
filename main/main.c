#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>

#include "bsp/esp_mosaico.h"
#include "driver/gpio.h"
#include "ed_apps.h"
#include "ed_assets.h"
#include "ed_hw.h"
#include "ed_online.h"
#include "ed_sys.h"
#include "ed_ui.h"
#include "ed_wifi.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "mosaico_nand_storage.h"

static const char *TAG = "espdroid";

extern const uint8_t _binary_font16_bin_start[], _binary_font16_bin_end[];
extern const uint8_t _binary_font20_bin_start[], _binary_font20_bin_end[];
extern const uint8_t _binary_font24_bin_start[], _binary_font24_bin_end[];
extern const uint8_t _binary_books_bin_start[], _binary_books_bin_end[];
extern const uint8_t _binary_ui_icons_bin_start[], _binary_ui_icons_bin_end[];
extern const uint8_t _binary_app_icons_bin_start[], _binary_app_icons_bin_end[];

static esp_lcd_panel_handle_t s_panel;
static esp_lcd_touch_handle_t s_touch;
static uint16_t *s_fb;
static uint16_t *s_flush_buf;
static ed_canvas_t s_canvas;
static SemaphoreHandle_t s_flush_sem;

static bool IRAM_ATTR flush_done_cb(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *ctx)
{
    BaseType_t woken = pdFALSE;
    if (s_flush_sem) xSemaphoreGiveFromISR(s_flush_sem, &woken);
    return woken == pdTRUE;
}

static void panel_flush(void)
{
    if (!s_panel || !s_fb || !s_flush_buf) return;
    const uint32_t n = ED_SCREEN_W * ED_SCREEN_H;
    for (uint32_t i = 0; i < n; i++) {
        uint16_t v = s_fb[i];
        s_flush_buf[i] = (uint16_t)((v >> 8) | (v << 8));
    }
    if (s_flush_sem) xSemaphoreTake(s_flush_sem, 0);
    esp_err_t ret = esp_lcd_panel_draw_bitmap(s_panel, 0, 0, ED_SCREEN_W, ED_SCREEN_H, s_flush_buf);
    if (ret != ESP_OK) {
        static int warns;
        if (warns++ < 3) ESP_LOGW(TAG, "draw_bitmap failed: %s", esp_err_to_name(ret));
        return;
    }
    if (s_flush_sem && xSemaphoreTake(s_flush_sem, pdMS_TO_TICKS(300)) != pdTRUE) {
        static int twarns;
        if (twarns++ < 3) ESP_LOGW(TAG, "flush completion timeout");
    }
}

static void cb_get_clock(char *buf, int bufsz)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (tm.tm_year + 1900 < 2024) {
        snprintf(buf, bufsz, "--:--");
    } else {
        strftime(buf, bufsz, "%H:%M", &tm);
    }
}

static void cb_get_date(char *buf, int bufsz)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (tm.tm_year + 1900 < 2024) {
        snprintf(buf, bufsz, "ESP-Droid 兼容系统");
    } else {
        static const char *wd[7] = {"日", "一", "二", "三", "四", "五", "六"};
        snprintf(buf, bufsz, "%d月%d日 周%s", tm.tm_mon + 1, tm.tm_mday, wd[tm.tm_wday % 7]);
    }
}

static void cb_set_brightness(int pct)
{
    bsp_display_brightness_set(pct);
}

static int cb_get_brightness(void)
{
    return ed_prefs_get_int("brightness", 80);
}

static int cb_battery(void)
{
    const ed_hw_status_t *hw = ed_hw_status();
    return (hw && hw->battery_ok) ? hw->battery_pct : -1;
}

static const ed_hw_status_t *cb_hw_status(void)
{
    return ed_hw_status();
}

static int cb_hw_activate(int mask)
{
    return ed_hw_activate(mask);
}

static void cb_hw_deactivate(int mask)
{
    ed_hw_deactivate(mask);
}

static void cb_haptic(int percent, int ms)
{
    ed_hw_haptic(percent, ms);
}

static int cb_sound(int event)
{
    return ed_hw_sound(event);
}

static int cb_volume(int pct)
{
    return ed_hw_set_volume(pct);
}

static void cb_power_off(void)
{
    ed_hw_power_off();
}

static bool cb_wifi_active(void)
{
    return ed_wifi_active();
}

static int cb_wifi_start(void)
{
    return ed_wifi_start_ap();
}

static void cb_wifi_stop(void)
{
    ed_wifi_stop_ap();
}

static const char *cb_wifi_ssid(void)
{
    return ed_wifi_ssid();
}

static const char *cb_wifi_ip(void)
{
    return ed_wifi_ip();
}

static bool cb_sta_connected(void)
{
    return ed_wifi_sta_connected();
}

static const char *cb_sta_ip(void)
{
    return ed_wifi_sta_ip();
}

static const char *cb_sta_ssid(void)
{
    return ed_wifi_sta_ssid();
}

static char *cb_http_get(const char *url, int *out_len, int timeout_ms)
{
    return ed_wifi_http_get(url, out_len, timeout_ms);
}

static int cb_sta_scan(ed_wifi_ap_t *out, int max)
{
    return ed_wifi_scan_device(out, max);
}

static int cb_sta_connect(const char *ssid, const char *pass)
{
    return ed_wifi_sta_connect(ssid, pass);
}

static int cb_storage_info(uint64_t *total, uint64_t *used)
{
    if (mosaico_nand_storage_info(total, used) == ESP_OK) return 0;
    if (total) *total = 0;
    if (used) *used = 0;
    return -1;
}

static void cb_restart(void)
{
    vTaskDelay(pdMS_TO_TICKS(150));
    esp_restart();
}

static bool cb_take_request(char *name, int namesz, int *kind)
{
    return ed_wifi_take_request(name, namesz, kind);
}

static bool s_touching;
static int s_touch_x, s_touch_y;

static void poll_touch(void)
{
    if (!s_touch) return;
    esp_lcd_touch_read_data(s_touch);
    uint16_t xs[1] = {0}, ys[1] = {0}, str[1] = {0};
    uint8_t cnt = 0;
    bool pressed = esp_lcd_touch_get_coordinates(s_touch, xs, ys, str, &cnt, 1);
    if (pressed && cnt > 0 && str[0] > 0) {
        int x = xs[0], y = ys[0];
        if (x < 0) x = 0;
        if (x >= ED_SCREEN_W) x = ED_SCREEN_W - 1;
        if (y < 0) y = 0;
        if (y >= ED_SCREEN_H) y = ED_SCREEN_H - 1;
        if (!s_touching) {
            s_touching = true;
            s_touch_x = x;
            s_touch_y = y;
            ed_ui_touch(x, y, ED_TOUCH_DOWN);
        } else if (x != s_touch_x || y != s_touch_y) {
            s_touch_x = x;
            s_touch_y = y;
            ed_ui_touch(x, y, ED_TOUCH_MOVE);
        }
    } else if (s_touching) {
        s_touching = false;
        ed_ui_touch(s_touch_x, s_touch_y, ED_TOUCH_UP);
    }
}

static bool s_ai_down, s_boot_down;
static TickType_t s_ai_down_tick;

static void buttons_init(void)
{
    gpio_config_t io = {
        .pin_bit_mask = BIT64(GPIO_NUM_7) | BIT64(GPIO_NUM_61),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    s_ai_down = s_boot_down = false;
}

static void poll_buttons(void)
{
    int ai = gpio_get_level(GPIO_NUM_7);
    if (ai == 0 && !s_ai_down) {
        s_ai_down = true;
        s_ai_down_tick = xTaskGetTickCount();
        if (ed_prefs_get_int("haptic", 0)) ed_hw_haptic(40, 12);
    } else if (ai != 0 && s_ai_down) {
        s_ai_down = false;
        uint32_t held = pdTICKS_TO_MS(xTaskGetTickCount() - s_ai_down_tick);
        if (held > 650) ed_ui_key_home();
        else ed_ui_key_back();
    }
    int boot = gpio_get_level(GPIO_NUM_61);
    if (boot == 0 && !s_boot_down) {
        s_boot_down = true;
    } else if (boot != 0 && s_boot_down) {
        s_boot_down = false;
        ed_ui_key_home();
    }
}

static void boot_show(int pct, const char *status)
{
    ed_ui_draw_boot(&s_canvas, pct, status);
    panel_flush();
}

static void init_clock_from_build(void)
{
    time_t now = time(NULL);
    if (now >= 1700000000) return;
    static const char *months[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                     "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    char mon[4] = {__DATE__[0], __DATE__[1], __DATE__[2], 0};
    int mon_idx = 0;
    for (int i = 0; i < 12; i++) {
        if (strcmp(mon, months[i]) == 0) mon_idx = i;
    }
    int day = atoi(__DATE__ + 4);
    int year = atoi(__DATE__ + 7);
    int hour = atoi(__TIME__), minute = atoi(__TIME__ + 3), sec = atoi(__TIME__ + 6);
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = year - 1900;
    tm.tm_mon = mon_idx;
    tm.tm_mday = day;
    tm.tm_hour = hour;
    tm.tm_min = minute;
    tm.tm_sec = sec;
    tm.tm_isdst = -1;
    time_t bt = mktime(&tm);
    if (bt > 0) {
        struct timeval tv = {bt, 0};
        settimeofday(&tv, NULL);
    }
}

static bool init_nand_storage(void)
{
    esp_err_t err = mosaico_nand_storage_mount(NULL);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "NAND LittleFS mounted at /nand");
        return true;
    }
    ESP_LOGW(TAG, "NAND mount failed (%s), formatting volume", esp_err_to_name(err));
    err = mosaico_nand_storage_format(NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NAND format failed: %s", esp_err_to_name(err));
        return false;
    }
    err = mosaico_nand_storage_mount(NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NAND mount after format failed: %s", esp_err_to_name(err));
        return false;
    }
    ESP_LOGI(TAG, "NAND LittleFS formatted and mounted");
    return true;
}

static void setup_sys(void)
{
    memset(&ed_sys, 0, sizeof(ed_sys));
    snprintf(ed_sys.data_dir, sizeof(ed_sys.data_dir), "/nand/espdroid");
    snprintf(ed_sys.apps_dir, sizeof(ed_sys.apps_dir), "/nand/espdroid/apps");
    snprintf(ed_sys.upload_dir, sizeof(ed_sys.upload_dir), "/nand/espdroid/upload");
    snprintf(ed_sys.books_dir, sizeof(ed_sys.books_dir), "/nand/espdroid/books");
    ed_sys.set_brightness = cb_set_brightness;
    ed_sys.get_brightness = cb_get_brightness;
    ed_sys.battery_pct = cb_battery;
    ed_sys.get_clock = cb_get_clock;
    ed_sys.get_date = cb_get_date;
    ed_sys.wifi_active = cb_wifi_active;
    ed_sys.wifi_start = cb_wifi_start;
    ed_sys.wifi_stop = cb_wifi_stop;
    ed_sys.wifi_ssid = cb_wifi_ssid;
    ed_sys.wifi_ip = cb_wifi_ip;
    ed_sys.sta_connected = cb_sta_connected;
    ed_sys.sta_ip = cb_sta_ip;
    ed_sys.sta_ssid = cb_sta_ssid;
    ed_sys.http_get = cb_http_get;
    ed_sys.sta_scan = cb_sta_scan;
    ed_sys.sta_connect = cb_sta_connect;
    ed_sys.hw_status = cb_hw_status;
    ed_sys.hw_activate = cb_hw_activate;
    ed_sys.hw_deactivate = cb_hw_deactivate;
    ed_sys.haptic = cb_haptic;
    ed_sys.sound_play = cb_sound;
    ed_sys.set_volume = cb_volume;
    ed_sys.power_off = cb_power_off;
    ed_sys.storage_info = cb_storage_info;
    ed_sys.restart = cb_restart;
    ed_sys.take_request = cb_take_request;
}

void app_main(void)
{
    ESP_LOGI(TAG, "ESP-Droid booting on ESP-Mosaico (ESP32-S31)");
    init_clock_from_build();
    esp_log_level_set("esp_wifi", ESP_LOG_WARN);
    esp_log_level_set("wifi", ESP_LOG_WARN);
    esp_log_level_set("httpd", ESP_LOG_WARN);
    esp_log_level_set("lcd_panel.io.spi", ESP_LOG_WARN);

    bsp_board_variant_t variant = BSP_BOARD_VARIANT_V1_2;
    esp_err_t verr = bsp_board_variant_get(&variant);
    if (verr != ESP_OK) {
        ESP_LOGW(TAG, "board revision unknown (%s), assume v1.2 pin map", esp_err_to_name(verr));
        variant = BSP_BOARD_VARIANT_V1_2;
    }
    ESP_ERROR_CHECK(bsp_power_init());

    bsp_display_config_t dcfg = BSP_DISPLAY_DEFAULT_CONFIG();
    dcfg.rotation = BSP_DISPLAY_ROTATE_0;
    esp_err_t err = bsp_display_new(&dcfg, &s_panel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "display init failed: %s", esp_err_to_name(err));
        return;
    }
    err = bsp_touch_new(BSP_DISPLAY_ROTATE_0, &s_touch);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "touch init failed: %s", esp_err_to_name(err));
        s_touch = NULL;
    }
    s_flush_sem = xSemaphoreCreateBinary();
    esp_lcd_panel_io_handle_t panel_io = bsp_display_get_panel_io();
    if (panel_io && s_flush_sem) {
        esp_lcd_panel_io_callbacks_t cbs = {.on_color_trans_done = flush_done_cb};
        esp_lcd_panel_io_register_event_callbacks(panel_io, &cbs, NULL);
    }

    s_fb = (uint16_t *)heap_caps_malloc(ED_SCREEN_W * ED_SCREEN_H * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    s_flush_buf = (uint16_t *)heap_caps_malloc(ED_SCREEN_W * ED_SCREEN_H * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!s_fb || !s_flush_buf) {
        ESP_LOGE(TAG, "framebuffer allocation failed");
        return;
    }
    ed_canvas_init(&s_canvas, s_fb, ED_SCREEN_W, ED_SCREEN_H);
    setup_sys();

    ed_assets_t assets = {
        .font16 = _binary_font16_bin_start,
        .font16_len = (size_t)(_binary_font16_bin_end - _binary_font16_bin_start),
        .font20 = _binary_font20_bin_start,
        .font20_len = (size_t)(_binary_font20_bin_end - _binary_font20_bin_start),
        .font24 = _binary_font24_bin_start,
        .font24_len = (size_t)(_binary_font24_bin_end - _binary_font24_bin_start),
        .books = _binary_books_bin_start,
        .books_len = (size_t)(_binary_books_bin_end - _binary_books_bin_start),
        .icons = _binary_ui_icons_bin_start,
        .icons_len = (size_t)(_binary_ui_icons_bin_end - _binary_ui_icons_bin_start),
        .appicons = _binary_app_icons_bin_start,
        .appicons_len = (size_t)(_binary_app_icons_bin_end - _binary_app_icons_bin_start),
    };
    if (!ed_assets_init(&assets)) {
        ESP_LOGE(TAG, "asset init failed");
    }
    int bright = ed_prefs_get_int("brightness", 80);
    if (bright < 5) bright = 5;
    if (bright >100) bright = 100;
    bsp_display_brightness_set(bright);

    boot_show(22, "正在初始化显示与触摸…");

    if (init_nand_storage()) {
        mkdir(ed_sys.data_dir, 0755);
        mkdir(ed_sys.apps_dir, 0755);
        mkdir(ed_sys.upload_dir, 0755);
        mkdir(ed_sys.books_dir, 0755);
    } else {
        ESP_LOGE(TAG, "storage unavailable, running in read-only mode");
    }
    char pref_path[160];
    ed_path_join(pref_path, sizeof(pref_path), ed_sys.data_dir, "prefs.txt");
    ed_prefs_init(pref_path);
    ed_online_init();
    ed_wifi_boot();
    boot_show(56, "正在初始化音频与传感器…");
    ed_hw_init();

    ed_apps_init();
    buttons_init();
    boot_show(82, "正在加载应用…");
    vTaskDelay(pdMS_TO_TICKS(180));

    ed_ui_init();
    boot_show(100, "准备就绪");
    vTaskDelay(pdMS_TO_TICKS(220));
    ed_ui_invalidate();

    TickType_t last = xTaskGetTickCount();
    while (1) {
        char req_name[96];
        int req_kind = 0;
        if (ed_sys.take_request && ed_sys.take_request(req_name, sizeof(req_name), &req_kind)) {
            if (req_kind == 1) ed_ui_request_install(req_name);
            else if (req_kind == 3) ed_ui_request_web_search(req_name);
        }
        poll_touch();
        poll_buttons();
        ed_hw_tick();
        TickType_t now = xTaskGetTickCount();
        uint32_t dt = pdTICKS_TO_MS(now - last);
        last = now;
        if (dt > 100) dt = 100;
        ed_ui_tick(dt);
        if (ed_ui_dirty()) {
            ed_ui_render(&s_canvas);
            panel_flush();
        }
        if (ed_ui_has_pending_install()) {
            ed_ui_render(&s_canvas);
            panel_flush();
            ed_ui_process_pending_install();
        }
        if (ed_ui_has_pending_net()) {
            ed_ui_render(&s_canvas);
            panel_flush();
            ed_ui_process_pending_net();
        }
        if (ed_ui_has_pending_web_search()) {
            ed_ui_render(&s_canvas);
            panel_flush();
            ed_ui_process_pending_web_search();
        }
        vTaskDelay(pdMS_TO_TICKS(15));
    }
}
