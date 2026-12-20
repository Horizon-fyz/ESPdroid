/* 设置 — 亮度 / 存储 / 设备信息 / 兼容层说明 / 重启 */
#include "ed_ui.h"

#include "ed_apps.h"
#include "ed_sys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define S_HEADER_BOTTOM 90
#define S_BG 0xF4F2EE
#define S_TEXT 0x1C1B19
#define S_MUTED 0x78736C
#define S_CARD 0xFFFFFF
#define S_ACCENT 0xE8502A
#define S_LINE 0xE8E4DD

static struct {
    int scroll, max_scroll;
    int down_x, down_y, down_scroll;
    bool moved, dragging;
    bool slider_drag;
    int brightness;
    uint64_t storage_total, storage_used;
} st;

static const ed_font_t *sf16(void) { return ed_font_get(16); }
static const ed_font_t *sf20(void) { return ed_font_get(20); }
static const ed_font_t *sf24(void) { return ed_font_get(24); }

static const int SLIDER_Y = 40; /* card top */
static const int SLIDER_X0 = 36;
static const int SLIDER_X1 = 384;

static int content_height(void)
{
    return 850 + 24;
}

static void clamp_scroll(void)
{
    int max = content_height() - (ED_CONTENT_BOTTOM - S_HEADER_BOTTOM);
    if (max < 0) max = 0;
    st.max_scroll = max;
    if (st.scroll > max) st.scroll = max;
    if (st.scroll < 0) st.scroll = 0;
}

static void apply_brightness(int pct, bool persist)
{
    if (pct < 5) pct = 5;
    if (pct > 100) pct = 100;
    st.brightness = pct;
    if (ed_sys.set_brightness) ed_sys.set_brightness(pct);
    if (persist) ed_prefs_set_int("brightness", pct);
    ed_ui_invalidate();
}

static void brightness_from_x(int x)
{
    int pct = (x - SLIDER_X0) * 100 / (SLIDER_X1 - SLIDER_X0);
    apply_brightness(pct, false);
}

static void draw_section_title(ed_canvas_t *cv, int y, const char *title, const char *right)
{
    ed_text_draw(cv, 20, y, sf20(), ed_rgb(S_TEXT), title);
    if (right) ed_text_draw_right(cv, 460, y + 4, sf16(), ed_rgb(S_MUTED), right);
}

static void draw_settings(ed_canvas_t *cv)
{
    const ed_font_t *t16 = sf16(), *t20 = sf20(), *t24 = sf24();
    ed_fill(cv, ed_rgb(S_BG));
    clamp_scroll();
    ed_canvas_set_clip(cv, 0, S_HEADER_BOTTOM, ED_SCREEN_W, ED_CONTENT_BOTTOM - S_HEADER_BOTTOM);
    int base = S_HEADER_BOTTOM - st.scroll;

    /* display */
    int y = base + 10;
    draw_section_title(cv, y, "显示", NULL);
    y += 30;
    ed_fill_round_rect(cv, 16, y, 448, 108, 16, ed_rgb(S_CARD));
    ed_fill_round_rect(cv, 32, y + 14, 36, 36, 10, ed_rgb(0xFFF0E8));
    ed_icon_draw_center(cv, "sun", 50, y + 32, 24, ed_rgb(S_ACCENT), 255);
    ed_text_draw(cv, 78, y + 16, t20, ed_rgb(S_TEXT), "屏幕亮度");
    ed_text_draw(cv, 78, y + 44, t16, ed_rgb(S_MUTED), "拖动滑块调节 AMOLED 亮度");
    char pct[16];
    snprintf(pct, sizeof(pct), "%d%%", st.brightness);
    ed_text_draw_right(cv, 452, y + 22, t16, ed_rgb(S_ACCENT), pct);
    int ty = y + 84;
    int tw = SLIDER_X1 - SLIDER_X0;
    ed_fill_round_rect(cv, SLIDER_X0, ty, tw, 8, 4, ed_rgb(0xE8E8EE));
    int fw = tw * st.brightness / 100;
    if (fw < 8) fw = 8;
    ed_fill_round_rect(cv, SLIDER_X0, ty, fw, 8, 4, ed_rgb(S_ACCENT));
    int tx = SLIDER_X0 + tw * st.brightness / 100;
    ed_fill_circle(cv, tx, ty + 4, 12, ed_rgb(0xFFFFFF));
    ed_fill_circle(cv, tx, ty + 4, 8, ed_rgb(S_ACCENT));

    /* storage */
    y += 108 + 16;
    draw_section_title(cv, y, "存储", "SPI NAND");
    y += 30;
    ed_fill_round_rect(cv, 16, y, 448, 108, 16, ed_rgb(S_CARD));
    ed_text_draw(cv, 32, y + 16, t20, ed_rgb(S_TEXT), "内部存储");
    char usage[96];
    double total_mb = st.storage_total / (1024.0 * 1024.0);
    double used_mb = st.storage_used / (1024.0 * 1024.0);
    if (st.storage_total > 0) snprintf(usage, sizeof(usage), "已用 %.1f MB / %.1f MB", used_mb, total_mb);
    else snprintf(usage, sizeof(usage), "存储信息不可用");
    ed_text_draw(cv, 32, y + 46, t16, ed_rgb(S_MUTED), usage);
    int use_pct = st.storage_total > 0 ? (int)(st.storage_used * 100 / st.storage_total) : 0;
    if (use_pct > 100) use_pct = 100;
    ed_fill_round_rect(cv, 32, y + 78, 416, 8, 4, ed_rgb(0xECEEF2));
    if (use_pct > 0) ed_fill_round_rect(cv, 32, y + 78, 416 * use_pct / 100 + 4, 8, 4, ed_rgb(S_ACCENT));

    /* device info */
    y += 108 + 16;
    draw_section_title(cv, y, "设备信息", NULL);
    y += 30;
    static const char *keys[6] = {"设备型号", "主控芯片", "运行内存", "显示屏", "存储", "系统版本"};
    static const char *vals[6] = {
        "ESP-Mosaico（ESP32-S31）",
        "双核 RISC-V 最高 320MHz",
        "16 MB PSRAM · 512KB SRAM",
        "480×480 AMOLED（CO5300）",
        "128MB SPI NAND + 16MB NOR",
        "ESP-Droid 1.0.0",
    };
    ed_fill_round_rect(cv, 16, y, 448, 12 + 6 * 42 + 8, 16, ed_rgb(S_CARD));
    int ry = y + 10;
    for (int i = 0; i < 6; i++) {
        if (i > 0) ed_fill_rect(cv, 32, ry, 416, 1, ed_rgb(S_LINE));
        ed_text_draw(cv, 32, ry + 9, t16, ed_rgb(S_MUTED), keys[i]);
        ed_text_draw_ellipsis(cv, 152, ry + 9, t16, ed_rgb(S_TEXT), vals[i], 290);
        ry += 42;
    }
    y += 12 + 6 * 42 + 8 + 16;

    /* compat */
    draw_section_title(cv, y, "Android 兼容层", NULL);
    y += 30;
    ed_fill_round_rect(cv, 16, y, 448, 126, 16, ed_rgb(S_CARD));
    ed_text_draw(cv, 32, y + 12, t16, ed_rgb(S_TEXT), "APK 解析：AndroidManifest / resources.arsc / 图标");
    ed_text_draw_ellipsis(cv, 32, y + 38, t16, ed_rgb(S_MUTED), "兼容执行器：番茄阅读引擎（com.dragon.read）", 416);
    ed_text_draw_ellipsis(cv, 32, y + 64, t16, ed_rgb(S_MUTED), "应用安装、详情与卸载请在『应用管理』中操作", 416);
    ed_text_draw_ellipsis(cv, 32, y + 90, t16, ed_rgb(S_MUTED), "数据保存于板载 SPI NAND（LittleFS）", 416);
    y += 126 + 16;

    /* restart */
    ed_fill_round_rect(cv, 16, y, 448, 50, 16, ed_rgb(S_CARD));
    ed_icon_draw(cv, "power", 34, y + 13, 24, ed_rgb(0xE5484D), 255);
    ed_text_draw(cv, 70, y + 12, t20, ed_rgb(0xE5484D), "重启系统");
    ed_text_draw_right(cv, 450, y + 15, t16, ed_rgb(S_MUTED), "重新启动 ESP32-S31");
    y += 50 + 20;
    ed_text_draw_center(cv, ED_SCREEN_W / 2, y, t16, ed_rgb(S_MUTED), "ESP-Droid · 为 ESP32-S31 打造的 Android 兼容系统");
    (void)t24;

    ed_canvas_set_clip(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H);
    ed_fill_rect(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, S_HEADER_BOTTOM - ED_CONTENT_Y, ed_rgb(S_CARD));
    ed_fill_rect(cv, 0, S_HEADER_BOTTOM - 1, ED_SCREEN_W, 1, ed_rgb(0xE8EAEE));
    ed_text_draw(cv, 20, ED_CONTENT_Y + 8, t24, ed_rgb(S_TEXT), "设置");
    ed_text_draw_right(cv, 460, ED_CONTENT_Y + 34, t16, ed_rgb(S_MUTED), "ESP-Droid 1.0");
}

static void settings_touch(int x, int y, int phase)
{
    if (y < S_HEADER_BOTTOM) return;
    int local = (y - S_HEADER_BOTTOM) + st.scroll;
    int slider_local_y = 10 + 30 + SLIDER_Y; /* card top */
    bool in_slider = (local >= slider_local_y && local <= slider_local_y + 72);
    if (phase == ED_TOUCH_DOWN) {
        st.down_x = x;
        st.down_y = y;
        st.down_scroll = st.scroll;
        st.moved = false;
        st.dragging = true;
        if (in_slider) {
            st.slider_drag = true;
            brightness_from_x(x);
        }
    } else if (phase == ED_TOUCH_MOVE) {
        if (st.slider_drag) {
            brightness_from_x(x);
            st.moved = true;
            return;
        }
        if (!st.dragging) return;
        int dy = y - st.down_y;
        if (abs(dy) > 8) st.moved = true;
        if (st.moved) {
            int ns = st.down_scroll - dy;
            if (ns < 0) ns = 0;
            if (ns > st.max_scroll) ns = st.max_scroll;
            if (ns != st.scroll) {
                st.scroll = ns;
                ed_ui_invalidate();
            }
        }
    } else if (phase == ED_TOUCH_UP) {
        st.dragging = false;
        if (st.slider_drag) {
            st.slider_drag = false;
            apply_brightness(st.brightness, true);
            ed_ui_toast("屏幕亮度已设为 %d%%", st.brightness);
            return;
        }
        if (st.moved || abs(x - st.down_x) > 12) return;
        /* restart button: compute its local y from layout constants */
        int ybtn = 10 + 30 + 108 + 16 + 30 + 108 + 16 + 30 + 12 + 6 * 42 + 8 + 16 + 30 + 126 + 16;
        if (local >= ybtn && local < ybtn + 50) {
            ed_ui_toast("正在重启系统…");
            if (ed_sys.restart) ed_sys.restart();
        }
    }
}

static void settings_enter(const ed_app_t *app, const char *arg)
{
    (void)app;
    (void)arg;
    st.scroll = 0;
    st.dragging = false;
    st.slider_drag = false;
    st.brightness = ed_prefs_get_int("brightness", 80);
    if (st.brightness < 5) st.brightness = 5;
    if (st.brightness > 100) st.brightness = 100;
    if (ed_sys.storage_info) ed_sys.storage_info(&st.storage_total, &st.storage_used);
    if (ed_sys.set_brightness) ed_sys.set_brightness(st.brightness);
    clamp_scroll();
    ed_ui_invalidate();
}

const ed_app_ui_t ed_ui_settings = {
    .id = "settings",
    .enter = settings_enter,
    .exit = NULL,
    .draw = draw_settings,
    .touch = settings_touch,
    .tick = NULL,
    .back = NULL,
};
