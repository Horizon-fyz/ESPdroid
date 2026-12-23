/* Host renderer/test harness for ESP-Droid UI and APK compatibility layer. */
#include <direct.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ed_apk.h"
#include "ed_apps.h"
#include "ed_assets.h"
#include "ed_gfx.h"
#include "ed_online.h"
#include "ed_sys.h"
#include "ed_ui.h"

static uint16_t s_fb[ED_SCREEN_W * ED_SCREEN_H];
static ed_canvas_t s_cv;
static const char *s_out_dir = ".";

/* ---------------- fake platform ---------------- */

static int s_brightness = 80;
static bool s_wifi_on;
static const char *s_clock = "09:41";
static const char *s_date = "12月20日 周六";
static int s_storage_calls;

static void host_set_brightness(int pct) { s_brightness = pct; }
static int host_get_brightness(void) { return s_brightness; }
static int host_battery(void) { return 78; }
static void host_clock(char *buf, int n) { snprintf(buf, n, "%s", s_clock); }
static void host_date(char *buf, int n) { snprintf(buf, n, "%s", s_date); }
static bool host_wifi_active(void) { return s_wifi_on; }
static int host_wifi_start(void) { s_wifi_on = true; return 0; }
static void host_wifi_stop(void) { s_wifi_on = false; }
static const char *host_ssid(void) { return "ESP-Droid-A1B2"; }
static const char *host_ip(void) { return "192.168.4.1"; }
static int host_storage(uint64_t *total, uint64_t *used)
{
    s_storage_calls++;
    if (total) *total = 128ULL * 1024 * 1024;
    if (used) *used = (13ULL * 1024 * 1024) + 512 * 1024;
    return 0;
}
static void host_restart(void) {}
static bool host_take_request(char *name, int namesz, int *kind) { (void)name; (void)namesz; (void)kind; return false; }
static bool s_sta_conn = true;
static char s_sta_ssid_now[40] = "HomeWiFi";
static bool host_sta_connected(void) { return s_sta_conn; }
static const char *host_sta_ip(void) { return s_sta_conn ? "192.168.1.23" : ""; }
static const char *host_sta_ssid(void) { return s_sta_ssid_now; }
static int host_sta_scan(ed_wifi_ap_t *out, int max)
{
    static const struct { const char *ssid; int rssi; int auth; } aps[] = {
        {"HomeWiFi", -38, 3}, {"Studio-2.4G", -55, 3}, {"IoT-Lab", -64, 3},
        {"Library-Free", -71, 0}, {"CoffeeLab", -82, 3}, {"Guest", -90, 0},
    };
    int n = (int)(sizeof(aps) / sizeof(aps[0]));
    if (n > max) n = max;
    for (int i = 0; i < n; i++) {
        memset(&out[i], 0, sizeof(out[i]));
        snprintf(out[i].ssid, sizeof(out[i].ssid), "%s", aps[i].ssid);
        out[i].rssi = aps[i].rssi;
        out[i].auth = aps[i].auth;
    }
    return n;
}
static int host_sta_connect(const char *ssid, const char *pass)
{
    (void)pass;
    if (!ssid || !ssid[0]) return -1;
    snprintf(s_sta_ssid_now, sizeof(s_sta_ssid_now), "%s", ssid);
    s_sta_conn = true;
    return 0;
}

static ed_hw_status_t s_hw = {
    .battery_ok = true,
    .charging = false,
    .battery_pct = 78,
    .battery_mv = 3980,
    .battery_ma = 120,
    .battery_temp_x10 = 312,
    .remaining_mah = 61,
    .health_pct = 95,
    .imu_ok = true,
    .accel = {0.02f, -0.01f, 1.00f},
    .gyro = {0.1f, -0.2f, 0.0f},
    .mag_ok = {true, true},
    .mag = {{12.0f, -30.0f, 48.0f}, {-8.0f, 21.0f, 45.0f}},
    .heading_deg = 128,
    .audio_ok = true,
    .mic_ok = true,
    .audio_busy = 0,
    .volume = 55,
    .subboard_ok = true,
    .sub_left = true,
    .sub_right = false,
    .led_supported = false,
    .led_on = false,
    .board_v1_2 = true,
    .board_rev = "V1.2",
};
static const ed_hw_status_t *host_hw_status(void) { return &s_hw; }
static int host_hw_activate(int mask) { return mask; }
static void host_hw_deactivate(int mask) { (void)mask; }
static void host_haptic(int percent, int ms) { (void)percent; (void)ms; }
static int host_sound(int ev) { (void)ev; return 0; }
static int host_set_volume(int pct)
{
    if (pct < 0) pct = 0;
    if (pct > 100) pct = 100;
    s_hw.volume = pct;
    ed_prefs_set_int("volume", pct);
    return 0;
}
static void host_power_off(void) {}

static char *load_fixture_file(const char *name, int *out_len)
{
    static char *s_http_buf;
    static size_t s_http_cap;
    char path[256];
    snprintf(path, sizeof(path), "host/fixtures/%s", name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0) {
        fclose(f);
        return NULL;
    }
    if ((size_t)n + 1 > s_http_cap) {
        char *nb = (char *)realloc(s_http_buf, (size_t)n + 1);
        if (!nb) {
            fclose(f);
            return NULL;
        }
        s_http_buf = nb;
        s_http_cap = (size_t)n + 1;
    }
    size_t rd = fread(s_http_buf, 1, (size_t)n, f);
    fclose(f);
    s_http_buf[rd] = 0;
    if (out_len) *out_len = (int)rd;
    return s_http_buf;
}

static char *host_http_get(const char *url, int *out_len, int timeout_ms)
{
    (void)timeout_ms;
    char name[64];
    if (strstr(url, "ss=")) {
        snprintf(name, sizeof(name), "search.json");
    } else if (strstr(url, "chapter=")) {
        int ch = 0;
        const char *p = strstr(url, "chapter=");
        if (p) sscanf(p, "chapter=%d", &ch);
        char cand[64];
        snprintf(cand, sizeof(cand), "host/fixtures/chapter%d.json", ch);
        FILE *tf = fopen(cand, "rb");
        if (tf) {
            fclose(tf);
            snprintf(name, sizeof(name), "chapter%d.json", ch);
        } else {
            snprintf(name, sizeof(name), "chapter1.json");
        }
    } else if (strstr(url, "y=1") || !strstr(url, "y=")) {
        snprintf(name, sizeof(name), "book.json");
    } else {
        snprintf(name, sizeof(name), "book_p2.json");
    }
    return load_fixture_file(name, out_len);
}

static uint8_t *load_file(const char *dir, const char *name, size_t *out_len)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("missing asset: %s\n", path);
        return NULL;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *buf = (uint8_t *)malloc((size_t)n + 1);
    if (buf && fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    if (out_len) *out_len = (size_t)n;
    return buf;
}

size_t strlen_assets(const uint8_t *p, const uint8_t *e) { return (size_t)(e - p); }

/* ---------------- frame output ---------------- */

static void save_frame(const char *name)
{
    char path[512];
    snprintf(path, sizeof(path), "%s/%s.ppm", s_out_dir, name);
    FILE *f = fopen(path, "wb");
    if (!f) {
        printf("cannot write %s\n", path);
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", ED_SCREEN_W, ED_SCREEN_H);
    uint8_t row[ED_SCREEN_W * 3];
    for (int y = 0; y < ED_SCREEN_H; y++) {
        for (int x = 0; x < ED_SCREEN_W; x++) {
            uint32_t rgb = ed_rgb565_to_rgb888(s_fb[y * ED_SCREEN_W + x]);
            row[x * 3 + 0] = (uint8_t)(rgb >> 16);
            row[x * 3 + 1] = (uint8_t)(rgb >> 8);
            row[x * 3 + 2] = (uint8_t)rgb;
        }
        fwrite(row, 1, sizeof(row), f);
    }
    fclose(f);
    printf("saved %s\n", name);
}

static void render(void)
{
    ed_ui_render(&s_cv);
}

static void shot(const char *name)
{
    ed_ui_tick(3000);
    render();
    save_frame(name);
}

static void tick_ms(int ms)
{
    int left = ms;
    while (left > 0) {
        int step = left > 30 ? 30 : left;
        ed_ui_tick((uint32_t)step);
        left -= step;
    }
}

static void tap(int x, int y)
{
    ed_ui_tick(16);
    ed_ui_touch(x, y, ED_TOUCH_DOWN);
    ed_ui_tick(16);
    ed_ui_touch(x, y, ED_TOUCH_UP);
    ed_ui_tick(16);
}

static void drag(int x0, int y0, int x1, int y1, int steps)
{
    ed_ui_touch(x0, y0, ED_TOUCH_DOWN);
    for (int i = 1; i <= steps; i++) {
        int x = x0 + (x1 - x0) * i / steps;
        int y = y0 + (y1 - y0) * i / steps;
        ed_ui_touch(x, y, ED_TOUCH_MOVE);
        ed_ui_tick(16);
    }
    ed_ui_touch(x1, y1, ED_TOUCH_UP);
    ed_ui_tick(16);
}

static void pump_net(void)
{
    if (ed_ui_has_pending_net()) {
        render();
        ed_ui_process_pending_net();
        tick_ms(20);
    }
    if (ed_ui_has_pending_web_search()) {
        render();
        ed_ui_process_pending_web_search();
        tick_ms(20);
    }
}

/* ---------------- fake left-slot DVP camera ---------------- */

static ed_camera_status_t s_fake_cam;
static bool s_fake_scene_ready;
static uint16_t s_fake_scene[480 * 480];

static uint16_t rgb565(int r, int g, int b)
{
    if (r < 0) r = 0; if (r > 255) r = 255;
    if (g < 0) g = 0; if (g > 255) g = 255;
    if (b < 0) b = 0; if (b > 255) b = 255;
    return (uint16_t)(((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3));
}

static void fake_scene_build(void)
{
    if (s_fake_scene_ready) return;
    for (int y = 0; y < 480; y++) {
        for (int x = 0; x < 480; x++) {
            uint16_t c;
            int horizon = 276;
            if (y < horizon) {
                float t = (float)y / (float)horizon;
                int r = (int)(72 + t * 176);
                int g = (int)(146 + t * 78);
                int b = (int)(230 - t * 62);
                double dx = x - 356, dy = y - 108;
                double d = sqrt(dx * dx + dy * dy);
                if (d < 62) {
                    float k = d < 50 ? 1.0f : (float)((62 - d) / 12.0);
                    r = (int)(r + (255 - r) * k);
                    g = (int)(g + (244 - g) * k);
                    b = (int)(b + (196 - b) * k);
                }
                c = rgb565(r, g, b);
            } else {
                int h1 = 300 + (int)(22 * sin(x / 52.0)) + (int)(9 * sin(x / 17.0));
                int h2 = 334 + (int)(18 * sin(x / 37.0 + 1.2)) + (int)(8 * sin(x / 13.0));
                if (y < h1) {
                    c = rgb565(74, 128, 112);
                } else if (y < h2) {
                    int t = (y - h1) * 2;
                    c = rgb565(52 + t, 108 + t, 86 + t);
                } else {
                    int t = (y - h2) / 2;
                    c = rgb565(38 + t, 82 + t, 58 + t);
                }
            }
            s_fake_scene[y * 480 + x] = c;
        }
    }
    s_fake_scene_ready = true;
}

static const ed_camera_status_t *host_camera_status(void) { return &s_fake_cam; }
static int host_camera_start(void)
{
    memset(&s_fake_cam, 0, sizeof(s_fake_cam));
    s_fake_cam.available = true;
    s_fake_cam.streaming = true;
    s_fake_cam.preview_on = true;
    s_fake_cam.width = 1024;
    s_fake_cam.height = 768;
    s_fake_cam.fps = 25;
    snprintf(s_fake_cam.sensor, sizeof(s_fake_cam.sensor), "OV3640");
    snprintf(s_fake_cam.message, sizeof(s_fake_cam.message), "预览中");
    s_fake_cam.frame_seq++;
    return 0;
}
static void host_camera_stop(void)
{
    s_fake_cam.streaming = false;
    s_fake_cam.available = false;
    s_fake_cam.preview_on = false;
    snprintf(s_fake_cam.message, sizeof(s_fake_cam.message), "摄像头已关闭");
    s_fake_cam.frame_seq++;
}
static int host_camera_capture(void)
{
    if (!s_fake_cam.streaming || s_fake_cam.capturing) return -1;
    if (s_fake_cam.photo_count < 64) s_fake_cam.photo_count++;
    snprintf(s_fake_cam.last_photo, sizeof(s_fake_cam.last_photo), "%04d.jpg", s_fake_cam.photo_count);
    snprintf(s_fake_cam.message, sizeof(s_fake_cam.message), "照片已保存");
    s_fake_cam.frame_seq++;
    return 0;
}
static void host_camera_set_flash(bool on) { s_fake_cam.flash = on; s_fake_cam.frame_seq++; }
static void host_camera_set_flip(bool flip) { s_fake_cam.flip = flip; s_fake_cam.frame_seq++; }
static void host_camera_set_preview(bool on) { s_fake_cam.preview_on = on; }
static bool host_camera_get_preview(uint16_t *dst, int dst_w, int dst_h, int src_y)
{
    if (!dst || dst_w != 480 || dst_h <= 0 || src_y < 0 || src_y + dst_h > 480 || !s_fake_cam.streaming) return false;
    fake_scene_build();
    for (int r = 0; r < dst_h; r++) {
        memcpy(dst + r * dst_w, s_fake_scene + (src_y + r) * 480, 480 * sizeof(uint16_t));
    }
    return true;
}
static bool host_camera_photo_info(int index, char *name, int namesz, int *size)
{
    if (index < 0 || index >= s_fake_cam.photo_count) return false;
    if (name && namesz > 0) snprintf(name, (size_t)namesz, "%04d.jpg", index + 1);
    if (size) *size = 45 * 1024 + index * 2048;
    return true;
}
static bool host_camera_load_photo(int index, uint16_t *dst, int w, int h)
{
    if (index < 0 || index >= s_fake_cam.photo_count || !dst || w != 480 || h != 480) return false;
    fake_scene_build();
    for (int i = 0; i < 480 * 480; i++) {
        uint16_t c = s_fake_scene[i];
        int r = ((c >> 11) & 31) * 255 / 31;
        int g = ((c >> 5) & 63) * 255 / 63;
        int b = (c & 31) * 255 / 31;
        dst[i] = rgb565((r * 3 + 60) / 4, (g * 3 + 30) / 4, b * 3 / 4);
    }
    return true;
}
static bool host_camera_delete_photo(int index)
{
    if (index < 0 || index >= s_fake_cam.photo_count) return false;
    s_fake_cam.photo_count--;
    if (s_fake_cam.photo_count > 0) {
        snprintf(s_fake_cam.last_photo, sizeof(s_fake_cam.last_photo), "%04d.jpg", s_fake_cam.photo_count);
    } else {
        s_fake_cam.last_photo[0] = 0;
    }
    s_fake_cam.frame_seq++;
    return true;
}

static void write_demo_cfg(void)
{
    mkdir("host_data");
    mkdir("host_data/apps");
    mkdir("host_data/upload");
    mkdir("host_data/books");
    FILE *bf = fopen("host_data/books/local_demo.txt", "wb");
    if (bf) {
        fputs("\xEF\xBB\xBF本地示例\n"
              "作者：测试作者\n"
              "简介：\n"
              "　　这是一本用于验证本地 TXT 上传、自动分章和离线阅读的示例书。\n\n"
              "第一章 开始\n"
              "　　第一段文字，用来检查本地书籍在番茄风格阅读器中的排版与翻页。\n"
              "　　第二段文字，继续测试章节标题、阅读进度和主题切换。\n\n"
              "第二章 继续\n"
              "　　这是第二章的正文，本地文件被自动识别为章节，可以在目录中跳转。\n"
              "　　离线状态下也可以正常阅读，并保存阅读位置。\n\n"
              "第三章 结尾\n"
              "　　最后一章，用来检查章节末的下一章按钮和阅读结束提示。\n", bf);
        fclose(bf);
    }
    FILE *f = fopen("host_data/apps/com.example.demo.cfg", "wb");
    if (f) {
        fprintf(f, "package=com.example.demo\n");
        fprintf(f, "label=示例应用\n");
        fprintf(f, "version=1.2.3\n");
        fprintf(f, "executor=\n");
        fprintf(f, "source=apk\n");
        fprintf(f, "compat=0\n");
        fprintf(f, "version_code=123\n");
        fprintf(f, "min_sdk=24\n");
        fprintf(f, "target_sdk=34\n");
        fprintf(f, "perm_count=5\n");
        fprintf(f, "activity_count=2\n");
        fprintf(f, "dex_present=1\n");
        fprintf(f, "abi=arm64-v8a\n");
        fprintf(f, "main_activity=.MainActivity\n");
        fprintf(f, "apk_size=8456704\n");
        fprintf(f, "has_icon=0\n");
        fprintf(f, "apk_file=demo.apk\n");
        fprintf(f, "sort=5\n");
        fclose(f);
    }
}

int main(int argc, char **argv)
{
    const char *asset_dir = argc > 1 ? argv[1] : "components/espdroid/assets";
    s_out_dir = argc > 2 ? argv[2] : "host_out";
    _mkdir(s_out_dir);

    if (argc > 3 && strcmp(argv[3], "--apk-test") == 0 && argc > 4) {
        ed_apk_info_t *info = (ed_apk_info_t *)calloc(1, sizeof(ed_apk_info_t));
        char err[128] = {0};
        bool ok = ed_apk_inspect(argv[4], info, err, sizeof(err));
        if (!ok) {
            printf("APK-TEST FAIL: %s\n", err);
            free(info);
            return 1;
        }
        printf("APK-TEST OK package=%s label=%s version=%s (%d) sdk=%d/%d acts=%d perms=%d abi=%s dex=%d icon=%d executor=%s size=%u\n",
               info->package, info->label, info->version_name, info->version_code, info->min_sdk,
               info->target_sdk, info->activity_count, info->perm_count, info->abi, info->dex_present,
               info->has_icon ? 1 : 0, info->executor, info->apk_size);
        printf("  main_activity=%s icon_source=%s\n", info->main_activity, info->icon_source);
        if (info->has_icon) {
            char ipath[512];
            snprintf(ipath, sizeof(ipath), "%s/apk_icon.raw", s_out_dir);
            FILE *f = fopen(ipath, "wb");
            if (f) {
                fwrite(info->icon, 1, ED_ICON_BYTES, f);
                fclose(f);
            }
        }
        free(info);
        return 0;
    }

    for (int i = 0; i < argc; i++) {
        if (strcmp(argv[i], "--only-test") == 0 && i + 1 < argc) {
            /* no-op placeholder */
        }
    }

    write_demo_cfg();

    size_t l16 = 0, l20 = 0, l24 = 0, li = 0, la = 0, lp = 0;
    ed_assets_t assets = {0};
    assets.font16 = load_file(asset_dir, "font16.bin", &l16);
    assets.font16_len = l16;
    assets.font20 = load_file(asset_dir, "font20.bin", &l20);
    assets.font20_len = l20;
    assets.font24 = load_file(asset_dir, "font24.bin", &l24);
    assets.font24_len = l24;
    assets.icons = load_file(asset_dir, "ui_icons.bin", &li);
    assets.icons_len = li;
    assets.appicons = load_file(asset_dir, "app_icons.bin", &la);
    assets.appicons_len = la;
    assets.pinyin = load_file(asset_dir, "pinyin.bin", &lp);
    assets.pinyin_len = lp;

    memset(&ed_sys, 0, sizeof(ed_sys));
    snprintf(ed_sys.data_dir, sizeof(ed_sys.data_dir), "host_data");
    snprintf(ed_sys.apps_dir, sizeof(ed_sys.apps_dir), "host_data/apps");
    snprintf(ed_sys.upload_dir, sizeof(ed_sys.upload_dir), "host_data/upload");
    snprintf(ed_sys.books_dir, sizeof(ed_sys.books_dir), "host_data/books");
    ed_sys.set_brightness = host_set_brightness;
    ed_sys.get_brightness = host_get_brightness;
    ed_sys.battery_pct = host_battery;
    ed_sys.get_clock = host_clock;
    ed_sys.get_date = host_date;
    ed_sys.wifi_active = host_wifi_active;
    ed_sys.wifi_start = host_wifi_start;
    ed_sys.wifi_stop = host_wifi_stop;
    ed_sys.wifi_ssid = host_ssid;
    ed_sys.wifi_ip = host_ip;
    ed_sys.sta_connected = host_sta_connected;
    ed_sys.sta_ip = host_sta_ip;
    ed_sys.sta_ssid = host_sta_ssid;
    ed_sys.http_get = host_http_get;
    ed_sys.sta_scan = host_sta_scan;
    ed_sys.sta_connect = host_sta_connect;
    ed_sys.hw_status = host_hw_status;
    ed_sys.hw_activate = host_hw_activate;
    ed_sys.hw_deactivate = host_hw_deactivate;
    ed_sys.haptic = host_haptic;
    ed_sys.sound_play = host_sound;
    ed_sys.set_volume = host_set_volume;
    ed_sys.power_off = host_power_off;
    ed_sys.storage_info = host_storage;
    ed_sys.restart = host_restart;
    ed_sys.take_request = host_take_request;
    ed_sys.camera_status = host_camera_status;
    ed_sys.camera_start = host_camera_start;
    ed_sys.camera_stop = host_camera_stop;
    ed_sys.camera_capture = host_camera_capture;
    ed_sys.camera_set_flash = host_camera_set_flash;
    ed_sys.camera_set_flip = host_camera_set_flip;
    ed_sys.camera_set_preview = host_camera_set_preview;
    ed_sys.camera_get_preview = host_camera_get_preview;
    ed_sys.camera_photo_info = host_camera_photo_info;
    ed_sys.camera_load_photo = host_camera_load_photo;
    ed_sys.camera_delete_photo = host_camera_delete_photo;

    ed_ensure_dirs();
    ed_assets_init(&assets);
    ed_prefs_init("host_data/prefs.txt");
    s_hw.volume = ed_prefs_get_int("volume", 55);
    ed_online_init();

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--online-test") == 0) {
            bool ok = ed_online_search("十日终焉");
            printf("SEARCH ok=%d err=%s count=%d\n", ok ? 1 : 0, ed_online_last_error(), ed_online_result_count());
            for (int k = 0; k < ed_online_result_count() && k < 3; k++) {
                const ed_online_meta_t *m = ed_online_result(k);
                printf("  [%d] id=%s title=%s author=%s cat=%s score=%s\n", k, m->id, m->title, m->author,
                       m->category, m->score);
            }
            if (ed_online_result_count() > 0) {
                const ed_online_meta_t *m = ed_online_result(0);
                int si = ed_online_shelf_add(m);
                bool sel = ed_online_select(m->id);
                bool p1 = ed_online_fetch_catalog_page(1);
                printf("SHELF add=%d sel=%d page1=%d total=%d loaded=%d has_more=%d next=%d err=%s\n", si,
                       sel ? 1 : 0, p1 ? 1 : 0, ed_online_cur() ? ed_online_cur()->chapter_total : -1,
                       ed_online_cat_count(), ed_online_cat_has_more() ? 1 : 0, ed_online_cat_next_page(),
                       ed_online_last_error());
                bool ch1 = ed_online_load_chapter(m->id, 0);
                printf("CHAPTER0 ok=%d title=%s text_len=%d err=%s\n", ch1 ? 1 : 0, ed_online_text_title(),
                       ch1 ? (int)strlen(ed_online_text()) : 0, ed_online_last_error());
                bool p2 = ed_online_fetch_catalog_page(2);
                printf("PAGE2 ok=%d loaded=%d next=%d\n", p2 ? 1 : 0, ed_online_cat_count(), ed_online_cat_next_page());
                bool ch2 = ed_online_load_chapter(m->id, 1);
                printf("CHAPTER1 ok=%d cached_title=%s len=%d\n", ch2 ? 1 : 0, ed_online_text_title(),
                       ch2 ? (int)strlen(ed_online_text()) : 0);
            }
            return 0;
        }
    }

    ed_apps_init();
    ed_canvas_init(&s_cv, s_fb, ED_SCREEN_W, ED_SCREEN_H);

    /* optional apk install before screenshots */
    if (argc > 3 && strcmp(argv[3], "--install-apk") == 0 && argc > 4) {
        char msg[200] = {0};
        int rc = ed_apps_install_apk(argv[4], msg, sizeof(msg));
        printf("INSTALL rc=%d msg=%s\n", rc, msg);
        ed_apps_refresh();
    }

    ed_ui_draw_boot(&s_cv, 82, "正在加载应用…");
    save_frame("01_boot");

    ed_ui_init();
    shot("02_launcher");

    /* fanqie */
    ed_ui_launch("fanqie", ed_apps_find("com.dragon.read"), NULL);
    shot("03_fq_shelf");
    /* local TXT book flow */
    tap(112, 280);
    shot("39_fq_local_detail");
    tap(352, 408);
    shot("40_fq_local_reader");
    ed_ui_key_back();
    ed_ui_key_back();

    /* online book store scenes */
    ed_ui_home();
    ed_ui_launch("fanqie", ed_apps_find("com.dragon.read"), NULL);
    tap(240, 410); /* store tab */
    shot("20_fq_store");
    tap(220, 121); /* search box opens on-device pinyin keyboard */
    shot("45_fq_search_keyboard");
    tap(194, 279); /* f */
    tap(56, 279);  /* a */
    tap(271, 331); /* n */
    shot("46_fq_search_pinyin");
    tap(91, 165);  /* select first candidate */
    ed_ui_key_back(); /* close keyboard */
    shot("21_fq_search");
    tap(64, 215); /* hot keyword: 十日终焉 */
    pump_net();
    shot("22_fq_search_results");
    tap(240, 250); /* first result */
    pump_net();
    shot("23_fq_detail_online");
    tap(352, 408); /* start reading */
    pump_net();
    shot("24_fq_reader_online");
    tap(240, 240); /* reader menu */
    shot("25_fq_reader_menu_online");
    tap(48, 400); /* catalog */
    shot("26_fq_catalog_online");

    /* Fanqie-style reader controls: menu, settings sheet, themes, font */
    ed_ui_key_back(); /* catalog -> reader */
    tick_ms(220);
    shot("04_fq_reader");
    tap(240, 240); /* open reader menu */
    tick_ms(200);
    shot("05_fq_reader_menu");
    tap(446, 54); /* top-right settings gear */
    tick_ms(220);
    shot("06_fq_reader_settings");
    tap(200, 198 + 126); /* eye-care theme */
    tick_ms(180);
    shot("07_fq_reader_eye");
    tap(288, 198 + 126); /* night theme */
    tick_ms(180);
    shot("08_fq_reader_night_sheet");
    tap(376, 198 + 126); /* parchment theme */
    tick_ms(180);
    shot("09_fq_reader_paper");
    tap(363, 198 + 74); /* font large */
    tick_ms(220);
    shot("10_fq_reader_font_large");
    tap(446, 198 + 25); /* close sheet */
    tick_ms(220);
    tap(240, 240); /* open menu */
    tick_ms(180);
    tap(180, 406); /* night toggle */
    tick_ms(180);
    tap(240, 240); /* close menu */
    tick_ms(180);
    shot("11_fq_reader_night");
    tap(240, 240);
    tick_ms(160);
    tap(180, 406); /* back to day */
    tick_ms(160);
    tap(48, 406); /* catalog */
    tick_ms(200);
    tap(240, 220); /* open chapter 2 from catalog */
    pump_net();
    shot("12_fq_reader_chapter");
    ed_ui_key_back(); /* chapter -> catalog */
    ed_ui_key_back(); /* catalog -> reader */
    ed_ui_home();

    /* manager */
    ed_ui_launch("manager", NULL, NULL);
    shot("14_manager");
    tap(240, 270); /* first app detail */
    shot("15_manager_detail");

    /* wireless + on-device Wi-Fi setup */
    ed_ui_launch("wireless", NULL, NULL);
    tick_ms(200);
    shot("16_wireless");
    tap(240, 132); /* home Wi-Fi card -> scan list */
    shot("27_wifi_scanning");
    pump_net();
    tick_ms(120);
    shot("28_wifi_list");
    tap(240, 208); /* Studio-2.4G -> password page */
    shot("29_wifi_password");
    tap(63, 407);  /* ?123 layer */
    tap(29, 257);  /* 1 */
    tap(75, 257);  /* 2 */
    tap(121, 257); /* 3 */
    tap(167, 257); /* 4 */
    tap(213, 257); /* 5 */
    tap(259, 257); /* 6 */
    tap(305, 257); /* 7 */
    tap(351, 257); /* 8 */
    shot("30_wifi_password_typed");
    tap(400, 407); /* connect */
    tick_ms(200);
    pump_net();
    tick_ms(120);
    shot("31_wifi_connected");
    ed_ui_home();

    /* settings */
    ed_ui_launch("settings", NULL, NULL);
    shot("17_settings");
    drag(60, 360, 60, 160, 10);
    shot("18_settings_scrolled");
    ed_ui_home();

    /* hardware / peripherals */
    ed_ui_launch("hardware", NULL, NULL);
    tick_ms(150);
    shot("32_hardware_power_audio");
    drag(240, 380, 240, 110, 10);
    shot("33_hardware_sensors");
    drag(240, 380, 240, 100, 10);
    shot("34_hardware_io");
    ed_ui_home();

    /* left-slot camera module */
    ed_ui_launch("camera", NULL, NULL);
    tick_ms(80);
    shot("41_camera_preview");
    tap(402, 72); /* front -> rear */
    tick_ms(120);
    shot("47_camera_rear");
    tap(402, 72); /* rear -> front */
    tick_ms(120);
    tap(240, 392); /* shutter */
    tick_ms(120);
    shot("42_camera_captured");
    tap(72, 392); /* open gallery */
    tick_ms(100);
    shot("43_camera_gallery");
    tap(428, 72); /* delete confirm */
    shot("44_camera_delete_confirm");
    tap(162, 272); /* cancel */
    ed_ui_key_back(); /* gallery -> preview */
    ed_ui_key_back(); /* leave camera */
    ed_ui_home();

    /* Android-style settings subpages */
    ed_ui_launch("settings", NULL, NULL);
    tap(240, 245);
    shot("35_settings_display");
    ed_ui_key_back();
    tap(240, 303);
    shot("36_settings_sound");
    ed_ui_key_back();
    tap(240, 360);
    shot("37_settings_battery");
    ed_ui_key_back();
    drag(240, 400, 240, 240, 10);
    shot("38_settings_system_tab");
    ed_ui_home();

    /* unsupported */
    ed_ui_launch("unsupported", ed_apps_find("com.example.demo"), NULL);
    shot("19_unsupported");

    printf("host render done\n");
    return 0;
}
