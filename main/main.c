#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>

#include "bsp/esp_mosaico.h"
#include "bsp/mosaico_boot_handoff.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "ed_apps.h"
#include "ed_assets.h"
#include "ed_camera.h"
#include "ed_hw.h"
#include "ed_online.h"
#include "ed_sys.h"
#include "ed_ui.h"
#include "ed_wifi.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_iris.h"
#include "esp_lcd_co5300.h"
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
extern const uint8_t _binary_ui_icons_bin_start[], _binary_ui_icons_bin_end[];
extern const uint8_t _binary_app_icons_bin_start[], _binary_app_icons_bin_end[];
extern const uint8_t _binary_pinyin_bin_start[], _binary_pinyin_bin_end[];
extern const uint8_t _binary_local_book_txt_start[], _binary_local_book_txt_end[];

static const char *const BUILTIN_BOOK_NAME = "崩铁：花会盛开，你会找到我 作者：云观海的上官星.txt";

static esp_lcd_panel_handle_t s_panel;
static esp_lcd_panel_io_handle_t s_panel_io;
static esp_lcd_touch_handle_t s_touch;
static uint16_t *s_fb;
static uint16_t *s_flush_buf;
static ed_canvas_t s_canvas;
static SemaphoreHandle_t s_flush_sem;
static bool s_flush_inflight;

static bool IRAM_ATTR flush_done_cb(esp_lcd_panel_io_handle_t io, esp_lcd_panel_io_event_data_t *edata, void *ctx)
{
    BaseType_t woken = pdFALSE;
    if (s_flush_sem) xSemaphoreGiveFromISR(s_flush_sem, &woken);
    return woken == pdTRUE;
}

#define LCD_FULL_FRAME_BYTES (BSP_LCD_H_RES * BSP_LCD_V_RES * BSP_LCD_BITS_PER_PIXEL / 8)

static const co5300_lcd_init_cmd_t s_lcd_vendor_init[] = {
    {0x11, NULL, 0, 600},
    {0xFE, (uint8_t[]){0x20}, 1, 0},
    {0x19, (uint8_t[]){0x10}, 1, 0},
    {0x1C, (uint8_t[]){0xA0}, 1, 0},
    {0xFE, (uint8_t[]){0x00}, 1, 0},
    {0xC4, (uint8_t[]){0x80}, 1, 0},
    {0x3A, (uint8_t[]){0x55}, 1, 0},
    {0x53, (uint8_t[]){0x20}, 1, 0},
    {0x51, (uint8_t[]){0xFF}, 1, 0},
    {0x63, (uint8_t[]){0xFF}, 1, 0},
    {0x2A, (uint8_t[]){0x00, 0x00, 0x01, 0xDF}, 4, 0},
    {0x2B, (uint8_t[]){0x00, 0x00, 0x01, 0xDF}, 4, 0},
    {0x29, NULL, 0, 600},
};

static const co5300_lcd_init_cmd_t s_lcd_handoff_init[] = {
    {0xFE, (uint8_t[]){0x20}, 1, 0},
    {0x19, (uint8_t[]){0x10}, 1, 0},
    {0x1C, (uint8_t[]){0xA0}, 1, 0},
    {0xFE, (uint8_t[]){0x00}, 1, 0},
    {0xC4, (uint8_t[]){0x80}, 1, 0},
    {0x3A, (uint8_t[]){0x55}, 1, 0},
    {0x53, (uint8_t[]){0x20}, 1, 0},
    {0x63, (uint8_t[]){0xFF}, 1, 0},
    {0x2A, (uint8_t[]){0x00, 0x00, 0x01, 0xDF}, 4, 0},
    {0x2B, (uint8_t[]){0x00, 0x00, 0x01, 0xDF}, 4, 0},
};

static esp_err_t app_display_init(void)
{
    const bool boot_panel_ready = mosaico_boot_handoff_consume();
    ESP_RETURN_ON_ERROR(bsp_power_set_vcc_3v3(true), TAG, "enable VCC_3V3 rail failed");
    bsp_board_variant_t variant;
    ESP_RETURN_ON_ERROR(bsp_board_variant_get(&variant), TAG, "get board variant failed");
    const bool v1_0 = variant == BSP_BOARD_VARIANT_V1_0;
    const gpio_num_t lcd_scl = v1_0 ? BSP_LCD_SCL_V1_0 : BSP_LCD_SCL_V1_2;
    const gpio_num_t lcd_rst = v1_0 ? BSP_LCD_RST_V1_0 : BSP_LCD_RST_V1_2;

    /* Allow the whole 480x480 RGB565 frame in one DMA transaction so the panel
     * is updated in one continuous burst instead of visible 8-line strips. */
    const spi_bus_config_t bus_config = CO5300_PANEL_BUS_QSPI_CONFIG(
        lcd_scl, BSP_LCD_DATA0, BSP_LCD_DATA1, BSP_LCD_DATA2, BSP_LCD_DATA3,
        LCD_FULL_FRAME_BYTES);
    ESP_RETURN_ON_ERROR(spi_bus_initialize(BSP_LCD_SPI_HOST, &bus_config, SPI_DMA_CH_AUTO), TAG,
                        "initialize CO5300 QSPI bus failed");

    const gpio_num_t drive_pins[] = {
        lcd_scl, BSP_LCD_DATA0, BSP_LCD_DATA1, BSP_LCD_DATA2, BSP_LCD_DATA3,
    };
    for (size_t i = 0; i < sizeof(drive_pins) / sizeof(drive_pins[0]); ++i) {
        ESP_RETURN_ON_ERROR(gpio_set_drive_capability(drive_pins[i], (gpio_drive_cap_t)CONFIG_BSP_LCD_QSPI_DRIVE_CAP),
                            TAG, "set QSPI GPIO%d drive capability failed", (int)drive_pins[i]);
    }

    esp_lcd_panel_io_spi_config_t io_config = CO5300_PANEL_IO_QSPI_CONFIG(BSP_LCD_CS, NULL, NULL);
    io_config.flags.psram_dma_direct = true;
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)BSP_LCD_SPI_HOST, &io_config, &s_panel_io),
                        TAG, "create CO5300 panel IO failed");

    co5300_vendor_config_t vendor_config = {
        .init_cmds = (co5300_lcd_init_cmd_t *)(boot_panel_ready ? s_lcd_handoff_init : s_lcd_vendor_init),
        .init_cmds_size = boot_panel_ready
            ? sizeof(s_lcd_handoff_init) / sizeof(s_lcd_handoff_init[0])
            : sizeof(s_lcd_vendor_init) / sizeof(s_lcd_vendor_init[0]),
        .flags.use_qspi_interface = true,
    };
    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = lcd_rst,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = BSP_LCD_BITS_PER_PIXEL,
        .vendor_config = &vendor_config,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_co5300(s_panel_io, &panel_config, &s_panel), TAG,
                        "create CO5300 panel failed");
    if (!boot_panel_ready) {
        ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "reset CO5300 failed");
    }
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "initialize CO5300 failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_set_gap(s_panel, BSP_LCD_X_GAP, BSP_LCD_Y_GAP), TAG,
                        "set CO5300 gap failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_swap_xy(s_panel, BSP_LCD_BASE_SWAP_XY), TAG, "set swap failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(s_panel, BSP_LCD_BASE_MIRROR_X, BSP_LCD_BASE_MIRROR_Y), TAG,
                        "set mirror failed");
    if (!boot_panel_ready) {
        ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(s_panel, true), TAG, "turn on CO5300 failed");
    }
    ESP_LOGI(TAG, "CO5300 ready: 480x480, single-transaction flush %d bytes%s",
             LCD_FULL_FRAME_BYTES, boot_panel_ready ? " (boot splash adopted)" : "");
    return ESP_OK;
}

static void app_brightness_set(int pct)
{
    if (!s_panel) return;
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    esp_lcd_panel_co5300_set_brightness(s_panel, (uint8_t)pct);
}

static void panel_flush_wait(void)
{
    if (!s_flush_inflight) return;
    if (s_flush_sem && xSemaphoreTake(s_flush_sem, pdMS_TO_TICKS(300)) != pdTRUE) {
        static int twarns;
        if (twarns++ < 3) ESP_LOGW(TAG, "flush completion timeout");
    }
    s_flush_inflight = false;
}

static void panel_flush(void)
{
    if (!s_panel || !s_fb || !s_flush_buf) return;
    /* 等上一帧 QSPI DMA 完成后再复用 flush 缓冲；渲染与上一帧传输可重叠 */
    panel_flush_wait();
    const uint32_t n = ED_SCREEN_W * ED_SCREEN_H;
    if ((((uintptr_t)s_fb | (uintptr_t)s_flush_buf) & 7U) == 0) {
        const uint64_t mask_lo = 0x00FF00FF00FF00FFULL;
        const uint64_t mask_hi = 0xFF00FF00FF00FF00ULL;
        const uint64_t *src = (const uint64_t *)s_fb;
        uint64_t *dst = (uint64_t *)s_flush_buf;
        uint32_t quads = n >> 2;
        while (quads-- > 0) {
            uint64_t v = *src++;
            *dst++ = ((v & mask_lo) << 8) | ((v & mask_hi) >> 8);
        }
        for (uint32_t i = (n & ~3U); i < n; i++) {
            uint16_t v = s_fb[i];
            s_flush_buf[i] = (uint16_t)((v >> 8) | (v << 8));
        }
    } else {
        for (uint32_t i = 0; i < n; i++) {
            uint16_t v = s_fb[i];
            s_flush_buf[i] = (uint16_t)((v >> 8) | (v << 8));
        }
    }
    esp_err_t ret = esp_lcd_panel_draw_bitmap(s_panel, 0, 0, ED_SCREEN_W, ED_SCREEN_H, s_flush_buf);
    if (ret != ESP_OK) {
        static int warns;
        if (warns++ < 3) ESP_LOGW(TAG, "draw_bitmap failed: %s", esp_err_to_name(ret));
        return;
    }
    s_flush_inflight = true;
    if (!s_flush_sem) {
        s_flush_inflight = false;
    }
}

static void cb_get_clock(char *buf, int bufsz)
{
    static time_t cached_sec = -1;
    static char cached[8] = "--:--";
    time_t now = time(NULL);
    if (now != cached_sec) {
        cached_sec = now;
        struct tm tm;
        localtime_r(&now, &tm);
        if (tm.tm_year + 1900 < 2024) {
            snprintf(cached, sizeof(cached), "--:--");
        } else {
            strftime(cached, sizeof(cached), "%H:%M", &tm);
        }
    }
    snprintf(buf, bufsz, "%s", cached);
}

static void cb_get_date(char *buf, int bufsz)
{
    static time_t cached_min = (time_t)-1;
    static char cached[48] = "ESP-Droid 兼容系统";
    time_t now = time(NULL);
    time_t minute = now / 60;
    if (minute != cached_min) {
        cached_min = minute;
        struct tm tm;
        localtime_r(&now, &tm);
        if (tm.tm_year + 1900 < 2024) {
            snprintf(cached, sizeof(cached), "ESP-Droid 兼容系统");
        } else {
            static const char *wd[7] = {"日", "一", "二", "三", "四", "五", "六"};
            snprintf(cached, sizeof(cached), "%d月%d日 周%s", tm.tm_mon + 1, tm.tm_mday, wd[tm.tm_wday % 7]);
        }
    }
    snprintf(buf, bufsz, "%s", cached);
}

static void cb_set_brightness(int pct)
{
    app_brightness_set(pct);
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
    ed_camera_stop();
    panel_flush_wait();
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
    ed_camera_stop();
    panel_flush_wait();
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

static void install_builtin_book(void)
{
    const size_t size = (size_t)(_binary_local_book_txt_end - _binary_local_book_txt_start);
    if (size == 0) return;
    char path[256];
    ed_path_join(path, sizeof(path), ed_sys.books_dir, BUILTIN_BOOK_NAME);
    struct stat st;
    if (stat(path, &st) == 0 && (size_t)st.st_size == size) {
        ESP_LOGI(TAG, "builtin book ready: %s (%u bytes)", BUILTIN_BOOK_NAME, (unsigned)size);
        return;
    }
    boot_show(32, "正在写入内置小说…");
    FILE *f = fopen(path, "wb");
    if (!f) {
        ESP_LOGE(TAG, "open builtin book failed: %s", path);
        return;
    }
    const size_t chunk = 16 * 1024;
    size_t written = 0;
    while (written < size) {
        size_t n = size - written < chunk ? size - written : chunk;
        size_t w = fwrite(_binary_local_book_txt_start + written, 1, n, f);
        if (w != n) break;
        written += w;
    }
    fclose(f);
    if (written != size) {
        remove(path);
        ESP_LOGE(TAG, "builtin book write failed: %u/%u bytes", (unsigned)written, (unsigned)size);
        return;
    }
    ESP_LOGI(TAG, "builtin book installed: %s (%u bytes)", BUILTIN_BOOK_NAME, (unsigned)size);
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
    ed_sys.camera_status = ed_camera_status;
    ed_sys.camera_start = ed_camera_start;
    ed_sys.camera_stop = ed_camera_stop;
    ed_sys.camera_capture = ed_camera_capture;
    ed_sys.camera_set_flash = ed_camera_set_flash;
    ed_sys.camera_set_flip = ed_camera_set_flip;
    ed_sys.camera_set_preview = ed_camera_set_preview;
    ed_sys.camera_get_preview = ed_camera_get_preview;
    ed_sys.camera_photo_info = ed_camera_photo_info;
    ed_sys.camera_load_photo = ed_camera_load_photo;
    ed_sys.camera_delete_photo = ed_camera_delete_photo;
}

void app_main(void)
{
    ESP_LOGI(TAG, "ESP-Droid booting on ESP-Mosaico (ESP32-S31)");
    ESP_ERROR_CHECK_WITHOUT_ABORT(esp_iris_boot_probe());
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

    esp_err_t err = app_display_init();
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
    if (s_panel_io && s_flush_sem) {
        esp_lcd_panel_io_callbacks_t cbs = {.on_color_trans_done = flush_done_cb};
        esp_lcd_panel_io_register_event_callbacks(s_panel_io, &cbs, NULL);
    }

    s_fb = (uint16_t *)heap_caps_malloc(ED_SCREEN_W * ED_SCREEN_H * sizeof(uint16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    /* SPI DMA requires cache-line alignment for PSRAM source buffers. */
    s_flush_buf = (uint16_t *)heap_caps_aligned_alloc(64, ED_SCREEN_W * ED_SCREEN_H * sizeof(uint16_t),
                                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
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
        .icons = _binary_ui_icons_bin_start,
        .icons_len = (size_t)(_binary_ui_icons_bin_end - _binary_ui_icons_bin_start),
        .appicons = _binary_app_icons_bin_start,
        .appicons_len = (size_t)(_binary_app_icons_bin_end - _binary_app_icons_bin_start),
        .pinyin = _binary_pinyin_bin_start,
        .pinyin_len = (size_t)(_binary_pinyin_bin_end - _binary_pinyin_bin_start),
    };
    if (!ed_assets_init(&assets)) {
        ESP_LOGE(TAG, "asset init failed");
    }
    int bright = ed_prefs_get_int("brightness", 80);
    if (bright < 5) bright = 5;
    if (bright >100) bright = 100;
    app_brightness_set(bright);

    boot_show(22, "正在初始化显示与触摸…");

    if (init_nand_storage()) {
        mkdir(ed_sys.data_dir, 0755);
        mkdir(ed_sys.apps_dir, 0755);
        mkdir(ed_sys.upload_dir, 0755);
        mkdir(ed_sys.books_dir, 0755);
        ESP_LOGI(TAG, "local TXT book directory ready: %s", ed_sys.books_dir);
        install_builtin_book();
    } else {
        ESP_LOGE(TAG, "storage unavailable, running in read-only mode");
    }
    char pref_path[160];
    ed_path_join(pref_path, sizeof(pref_path), ed_sys.data_dir, "prefs.txt");
    ed_prefs_init(pref_path);
    ed_camera_init();
    ed_online_init();
    ESP_LOGI(TAG, "heap before wifi: internal free=%u largest=%u, psram free=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    ed_wifi_boot();
    boot_show(56, "正在初始化音频与传感器…");
    ed_hw_init();

    ed_apps_init();
    buttons_init();
    boot_show(82, "正在加载应用…");
    vTaskDelay(pdMS_TO_TICKS(80));

    ed_ui_init();
    ESP_LOGI(TAG, "heap after boot: internal free=%u largest=%u, psram free=%u largest=%u",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));
    boot_show(100, "准备就绪");
    vTaskDelay(pdMS_TO_TICKS(120));
    ed_ui_invalidate();
    esp_err_t iris_err = esp_iris_start();
    if (iris_err != ESP_OK) {
        ESP_LOGW(TAG, "ESP-Iris start failed: %s", esp_err_to_name(iris_err));
    }

    TickType_t last = xTaskGetTickCount();
    TickType_t last_touch_poll = 0;
    while (1) {
        char req_name[96];
        int req_kind = 0;
        if (ed_sys.take_request && ed_sys.take_request(req_name, sizeof(req_name), &req_kind)) {
            if (req_kind == 1) ed_ui_request_install(req_name);
            else if (req_kind == 3) ed_ui_request_web_search(req_name);
        }
        TickType_t touch_now = xTaskGetTickCount();
        if (touch_now - last_touch_poll >= pdMS_TO_TICKS(4)) {
            poll_touch();
            last_touch_poll = touch_now;
        }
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
        vTaskDelay(pdMS_TO_TICKS(2));
    }
}
