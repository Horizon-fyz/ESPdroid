/* 设置 —— 参照 Android 的分组列表 + 二级页面（显示 / 声音和振动 / 电池 / 存储 / 系统） */
#include "ed_ui.h"

#include "ed_apps.h"
#include "ed_sys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SH_BG 0xF4F2EE
#define SH_TEXT 0x1C1B19
#define SH_MUTED 0x78736C
#define SH_CARD 0xFFFFFF
#define SH_ACCENT 0xE8502A
#define SH_LINE 0xE8E4DD
#define SH_RED 0xE5484D
#define SH_GREEN 0x1E8E5A
#define SH_HDR 84
#define SH_ROW_H 58

enum { SP_ROOT = 0, SP_DISPLAY, SP_SOUND, SP_BATTERY, SP_STORAGE, SP_SYSTEM };

static struct {
    int page;
    int scroll, max_scroll;
    int down_x, down_y, down_scroll;
    bool moved, dragging;
    bool slider_drag;
    int brightness;
    uint64_t storage_total, storage_used;
    uint32_t tick_acc;
    int pressed;
} st;

static const ed_font_t *sf16(void) { return ed_font_get(16); }
static const ed_font_t *sf20(void) { return ed_font_get(20); }
static const ed_font_t *sf24(void) { return ed_font_get(24); }

static const int SLIDER_X0 = 36;
static const int SLIDER_X1 = 392;

/* ---------------- shared helpers ---------------- */

static void card(ed_canvas_t *cv, int x, int y, int w, int h, int r)
{
    ed_fill_round_rect(cv, x, y, w, h, r, ed_rgb(SH_CARD));
    ed_stroke_round_rect(cv, x, y, w, h, r, 1, ed_rgb(SH_LINE), 255);
}

static void section_label(ed_canvas_t *cv, int y, const char *title)
{
    ed_text_draw(cv, 22, y, sf16(), ed_rgb(SH_MUTED), title);
}

static void draw_toggle(ed_canvas_t *cv, int x, int y, bool on)
{
    ed_fill_round_rect(cv, x, y, 48, 26, 13, ed_rgb(on ? SH_ACCENT : 0xD6D0C6));
    int kx = on ? x + 34 : x + 14;
    ed_fill_circle(cv, kx, y + 13, 10, ed_rgb(0xFFFFFF));
}

static void draw_btn(ed_canvas_t *cv, int x, int y, int w, int h, const char *label, bool primary, bool pressed)
{
    ed_color_t bg = primary ? ed_rgb(SH_ACCENT) : ed_rgb(0xFFF0E8);
    if (pressed) bg = primary ? ed_rgb(0xD8441F) : ed_rgb(0xF7D9CC);
    ed_fill_round_rect(cv, x, y, w, h, 10, bg);
    ed_text_draw_center(cv, x + w / 2, y + (h - sf16()->line_height) / 2, sf16(),
                        primary ? ed_rgb(0xFFFFFF) : ed_rgb(SH_ACCENT), label);
}

/* ---------------- root layout ---------------- */

typedef struct {
    int y[3];
    int total;
} root_layout_t;

static void root_layout(root_layout_t *L)
{
    int y = 8;
    L->y[0] = y;
    y += 26 + 58 + 14;
    L->y[1] = y;
    y += 26 + 58 * 4 + 14;
    L->y[2] = y;
    y += 26 + 58 * 2 + 20;
    L->total = y;
}

static int page_height(void)
{
    switch (st.page) {
    case SP_ROOT: {
        root_layout_t L;
        root_layout(&L);
        return L.total;
    }
    case SP_DISPLAY: return 190;
    case SP_SOUND: return 360;
    case SP_BATTERY: return 360;
    case SP_STORAGE: return 330;
    case SP_SYSTEM: return 470;
    default: return 400;
    }
}

static void clamp_scroll(void)
{
    int max = page_height() - (ED_CONTENT_BOTTOM - SH_HDR);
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

static void set_page(int page)
{
    if (st.page == SP_BATTERY && page != SP_BATTERY) {
        if (ed_sys.hw_deactivate) ed_sys.hw_deactivate(ED_HW_BATTERY);
    }
    st.page = page;
    st.scroll = 0;
    st.dragging = false;
    st.slider_drag = false;
    st.pressed = -1;
    if (page == SP_DISPLAY) {
        st.brightness = ed_prefs_get_int("brightness", 80);
        if (st.brightness < 5) st.brightness = 5;
        if (st.brightness > 100) st.brightness = 100;
        if (ed_sys.set_brightness) ed_sys.set_brightness(st.brightness);
    }
    if (page == SP_BATTERY) {
        if (ed_sys.hw_activate) ed_sys.hw_activate(ED_HW_BATTERY);
    }
    if (page == SP_STORAGE) {
        if (ed_sys.storage_info) ed_sys.storage_info(&st.storage_total, &st.storage_used);
    }
    clamp_scroll();
    ed_ui_invalidate();
}

/* ---------------- drawing: root ---------------- */

static void draw_row(ed_canvas_t *cv, int x, int y, int w, int h, const char *icon, const char *title,
                     const char *sub, bool divider)
{
    if (divider) ed_fill_rect(cv, x + 56, y, w - 72, 1, ed_rgb(SH_LINE));
    ed_fill_circle(cv, x + 30, y + h / 2, 17, ed_rgb(0xFBE9E2));
    ed_icon_draw_center(cv, icon, x + 30, y + h / 2, 20, ed_rgb(SH_ACCENT), 255);
    ed_text_draw(cv, x + 58, y + 7, sf20(), ed_rgb(SH_TEXT), title);
    if (sub) ed_text_draw_ellipsis(cv, x + 58, y + 32, sf16(), ed_rgb(SH_MUTED), sub, w - 104);
    ed_icon_draw(cv, "arrow_right", x + w - 32, y + h / 2 - 10, 20, ed_rgb(0xB8B2A9), 255);
}

static void draw_root(ed_canvas_t *cv, int base)
{
    root_layout_t L;
    root_layout(&L);
    char sub[96];

    section_label(cv, base + L.y[0], "网络与连接");
    card(cv, 16, base + L.y[0] + 26, 448, 58, 14);
    bool online = ed_sys.sta_connected && ed_sys.sta_connected();
    if (online) {
        const char *ssid = ed_sys.sta_ssid ? ed_sys.sta_ssid() : "";
        snprintf(sub, sizeof(sub), "已连接 %s", ssid && ssid[0] ? ssid : "Wi-Fi");
    } else {
        snprintf(sub, sizeof(sub), "未连接 · 配置 Wi-Fi 与热点");
    }
    draw_row(cv, 16, base + L.y[0] + 26, 448, 58, "wifi", "网络和互联网", sub, false);

    section_label(cv, base + L.y[1], "设备");
    int c1 = base + L.y[1] + 26;
    card(cv, 16, c1, 448, 58 * 4, 14);
    snprintf(sub, sizeof(sub), "当前亮度 %d%%", st.brightness);
    draw_row(cv, 16, c1, 448, 58, "sun", "显示", sub, false);
    bool snd = ed_prefs_get_int("sound", 0) != 0;
    bool hap = ed_prefs_get_int("haptic", 0) != 0;
    snprintf(sub, sizeof(sub), "音量 %d%% · 提示音%s · 触感%s", ed_prefs_get_int("volume", 55),
             snd ? "开" : "关", hap ? "开" : "关");
    draw_row(cv, 16, c1 + 58, 448, 58, "star", "声音和振动", sub, true);
    draw_row(cv, 16, c1 + 116, 448, 58, "battery", "电池", "电量与充电状态", true);
    draw_row(cv, 16, c1 + 174, 448, 58, "folder", "存储", "128MB SPI NAND 内部存储", true);

    section_label(cv, base + L.y[2], "系统");
    int c2 = base + L.y[2] + 26;
    card(cv, 16, c2, 448, 58 * 2, 14);
    draw_row(cv, 16, c2, 448, 58, "info", "硬件与设备", "设备信息 · 传感器检测 · 扩展槽", false);
    draw_row(cv, 16, c2 + 58, 448, 58, "gear", "系统", "Android 兼容层 · 重启 · 关机", true);
}

/* ---------------- drawing: subpages ---------------- */

static void draw_display(ed_canvas_t *cv, int base)
{
    int y = base + 16;
    card(cv, 16, y, 448, 140, 16);
    ed_fill_round_rect(cv, 32, y + 16, 38, 38, 10, ed_rgb(0xFFF0E8));
    ed_icon_draw_center(cv, "sun", 51, y + 35, 24, ed_rgb(SH_ACCENT), 255);
    ed_text_draw(cv, 82, y + 20, sf20(), ed_rgb(SH_TEXT), "屏幕亮度");
    char pct[16];
    snprintf(pct, sizeof(pct), "%d%%", st.brightness);
    ed_text_draw_right(cv, 448, y + 24, sf20(), ed_rgb(SH_ACCENT), pct);
    ed_text_draw(cv, 32, y + 64, sf16(), ed_rgb(SH_MUTED), "拖动滑块调节 AMOLED 亮度");
    int ty = y + 104;
    int tw = SLIDER_X1 - SLIDER_X0;
    ed_fill_round_rect(cv, SLIDER_X0, ty, tw, 8, 4, ed_rgb(0xECEAE4));
    int fw = tw * st.brightness / 100;
    if (fw < 8) fw = 8;
    ed_fill_round_rect(cv, SLIDER_X0, ty, fw, 8, 4, ed_rgb(SH_ACCENT));
    int tx = SLIDER_X0 + tw * st.brightness / 100;
    ed_fill_circle(cv, tx, ty + 4, 12, ed_rgb(0xFFFFFF));
    ed_fill_circle(cv, tx, ty + 4, 13, ed_rgb(0xE8E0D6));
    ed_fill_circle(cv, tx, ty + 4, 10, ed_rgb(SH_ACCENT));
}

static void draw_sound(ed_canvas_t *cv, int base)
{
    const int c1 = 8, c2 = 100, c3 = 210;
    int y = base + c1;
    bool snd = ed_prefs_get_int("sound", 0) != 0;
    bool hap = ed_prefs_get_int("haptic", 0) != 0;
    int vol = ed_prefs_get_int("volume", 55);

    card(cv, 16, y, 448, 84, 16);
    ed_text_draw(cv, 32, y + 12, sf20(), ed_rgb(SH_TEXT), "媒体音量");
    char buf[32];
    snprintf(buf, sizeof(buf), "%d%%", vol);
    ed_text_draw_right(cv, 336, y + 16, sf16(), ed_rgb(SH_ACCENT), buf);
    draw_btn(cv, 356, y + 9, 40, 36, "-", false, st.pressed == 10);
    draw_btn(cv, 406, y + 9, 40, 36, "+", false, st.pressed == 11);
    ed_text_draw(cv, 32, y + 50, sf16(), ed_rgb(SH_MUTED), "扬声器输出音量，播放时生效");

    y = base + c2;
    card(cv, 16, y, 448, 102, 16);
    ed_text_draw(cv, 32, y + 6, sf20(), ed_rgb(SH_TEXT), "系统提示音");
    ed_text_draw(cv, 32, y + 29, sf16(), ed_rgb(SH_MUTED), "点击与操作反馈音，默认关闭");
    draw_toggle(cv, 400, y + 10, snd);
    ed_fill_rect(cv, 32, y + 52, 416, 1, ed_rgb(SH_LINE));
    ed_text_draw(cv, 32, y + 58, sf20(), ed_rgb(SH_TEXT), "触感反馈");
    ed_text_draw(cv, 32, y + 80, sf16(), ed_rgb(SH_MUTED), "触摸与按键微振动，默认关闭");
    draw_toggle(cv, 400, y + 62, hap);

    y = base + c3;
    card(cv, 16, y, 448, 140, 16);
    draw_btn(cv, 32, y + 12, 200, 42, "播放提示音", true, st.pressed == 12);
    draw_btn(cv, 248, y + 12, 200, 42, "测试振动", false, st.pressed == 13);
    ed_draw_wrapped(cv, 32, y + 66, 416, sf16(), ed_rgb(SH_MUTED),
                    "音频与马达仅在你主动测试或开启后才会启用，平时保持关闭以节省电量。", 2, 24);
}

static void draw_battery(ed_canvas_t *cv, int base)
{
    const ed_hw_status_t *hw = ed_sys.hw_status ? ed_sys.hw_status() : NULL;
    ed_hw_status_t dummy;
    if (!hw) {
        memset(&dummy, 0, sizeof(dummy));
        hw = &dummy;
    }
    int y = base + 6;
    card(cv, 16, y, 448, 128, 16);
    if (hw->battery_ok) {
        char buf[96];
        ed_text_draw(cv, 32, y + 12, sf16(), ed_rgb(SH_MUTED), "当前电量");
        ed_fill_circle(cv, 344, y + 23, 4, ed_rgb(hw->charging ? SH_GREEN : 0xB4AEA5));
        ed_text_draw(cv, 356, y + 12, sf16(), ed_rgb(hw->charging ? SH_GREEN : SH_MUTED),
                     hw->charging ? "充电中" : "电池供电");
        snprintf(buf, sizeof(buf), "%d%%", hw->battery_pct);
        ed_text_draw(cv, 32, y + 34, sf24(), ed_rgb(SH_TEXT), buf);
        int pct = hw->battery_pct;
        if (pct < 0) pct = 0;
        if (pct > 100) pct = 100;
        ed_fill_round_rect(cv, 32, y + 78, 416, 10, 5, ed_rgb(0xECEAE4));
        if (pct > 0) ed_fill_round_rect(cv, 32, y + 78, 416 * pct / 100 + 2, 10, 5, ed_rgb(SH_ACCENT));
        snprintf(buf, sizeof(buf), "%d mV · %s%d mA", hw->battery_mv, hw->battery_ma < 0 ? "-" : "",
                 hw->battery_ma < 0 ? -hw->battery_ma : hw->battery_ma);
        ed_text_draw(cv, 32, y + 98, sf16(), ed_rgb(SH_MUTED), buf);
    } else {
        ed_text_draw(cv, 32, y + 22, sf20(), ed_rgb(SH_TEXT), "未检测到电池");
        ed_text_draw(cv, 32, y + 56, sf16(), ed_rgb(SH_MUTED), "请确认电池已连接");
    }

    y += 128 + 6;
    card(cv, 16, y, 448, 182, 16);
    if (hw->battery_ok) {
        char vals[6][40];
        snprintf(vals[0], sizeof(vals[0]), "%d mV", hw->battery_mv);
        snprintf(vals[1], sizeof(vals[1]), "%s%d mA", hw->battery_ma < 0 ? "-" : "",
                 hw->battery_ma < 0 ? -hw->battery_ma : hw->battery_ma);
        int temp = hw->battery_temp_x10;
        snprintf(vals[2], sizeof(vals[2]), "%d.%d℃", temp / 10, abs(temp % 10));
        snprintf(vals[3], sizeof(vals[3]), "%d mAh", hw->remaining_mah);
        snprintf(vals[4], sizeof(vals[4]), "%d%%", hw->health_pct);
        snprintf(vals[5], sizeof(vals[5]), "%s", hw->charging ? "充电中" : "未充电");
        static const char *keys[6] = {"电池电压", "实时电流", "电池温度", "剩余容量", "健康状态", "充电状态"};
        for (int i = 0; i < 6; i++) {
            int ry = y + 4 + i * 29;
            if (i > 0) ed_fill_rect(cv, 32, ry, 416, 1, ed_rgb(SH_LINE));
            ed_text_draw(cv, 32, ry + 8, sf16(), ed_rgb(SH_MUTED), keys[i]);
            ed_text_draw_right(cv, 448, ry + 8, sf16(), ed_rgb(SH_TEXT), vals[i]);
        }
    } else {
        ed_text_draw_center(cv, ED_SCREEN_W / 2, y + 76, sf16(), ed_rgb(SH_MUTED), "无法读取电量计数据");
    }

    y += 182 + 8;
    ed_text_draw_center(cv, ED_SCREEN_W / 2, y, sf16(), ed_rgb(SH_MUTED), "仅在本页读取电量计，离开后自动关闭");
}

static void draw_storage(ed_canvas_t *cv, int base)
{
    int y = base + 12;
    card(cv, 16, y, 448, 152, 16);
    ed_text_draw(cv, 32, y + 16, sf20(), ed_rgb(SH_TEXT), "内部存储");
    ed_text_draw(cv, 32, y + 44, sf16(), ed_rgb(SH_MUTED), "SPI NAND · LittleFS");
    char usage[96];
    double total_mb = st.storage_total / (1024.0 * 1024.0);
    double used_mb = st.storage_used / (1024.0 * 1024.0);
    if (st.storage_total > 0) snprintf(usage, sizeof(usage), "已用 %.1f MB / %.1f MB", used_mb, total_mb);
    else snprintf(usage, sizeof(usage), "存储信息不可用");
    ed_text_draw(cv, 32, y + 74, sf16(), ed_rgb(SH_TEXT), usage);
    int use_pct = st.storage_total > 0 ? (int)(st.storage_used * 100 / st.storage_total) : 0;
    if (use_pct > 100) use_pct = 100;
    ed_fill_round_rect(cv, 32, y + 110, 416, 8, 4, ed_rgb(0xECEAE4));
    if (use_pct > 0) ed_fill_round_rect(cv, 32, y + 110, 416 * use_pct / 100 + 2, 8, 4, ed_rgb(SH_ACCENT));
    if (st.storage_total > 0) {
        char right[64];
        snprintf(right, sizeof(right), "可用 %.1f MB", (st.storage_total - st.storage_used) / (1024.0 * 1024.0));
        ed_text_draw_right(cv, 448, y + 128, sf16(), ed_rgb(SH_MUTED), right);
    }

    y += 152 + 12;
    card(cv, 16, y, 448, 118, 16);
    ed_text_draw(cv, 32, y + 16, sf16(), ed_rgb(SH_TEXT), "应用、离线章节缓存与系统设置");
    ed_text_draw(cv, 32, y + 42, sf16(), ed_rgb(SH_MUTED), "均保存在板载 SPI NAND 中");
    ed_text_draw(cv, 32, y + 76, sf16(), ed_rgb(SH_MUTED), "可在 应用管理 或 番茄阅读器 中清理");
}

static void draw_system(ed_canvas_t *cv, int base)
{
    const ed_hw_status_t *hw = ed_sys.hw_status ? ed_sys.hw_status() : NULL;
    const char *rev = (hw && hw->board_rev[0]) ? hw->board_rev : "V1.2";
    int y = base + 12;
    card(cv, 16, y, 448, 142, 16);
    char revbuf[32];
    snprintf(revbuf, sizeof(revbuf), "ESP-Mosaico %s", rev);
    static const char *keys[4] = {"设备名称", "系统版本", "主板", "Android 兼容"};
    const char *vals[4] = {"ESP-Droid", "1.0.0", revbuf, "自研轻量兼容层"};
    for (int i = 0; i < 4; i++) {
        int ry = y + 8 + i * 32;
        if (i > 0) ed_fill_rect(cv, 32, ry, 416, 1, ed_rgb(SH_LINE));
        ed_text_draw(cv, 32, ry + 8, sf16(), ed_rgb(SH_MUTED), keys[i]);
        ed_text_draw_right(cv, 448, ry + 8, sf16(), ed_rgb(SH_TEXT), vals[i]);
    }

    y += 142 + 12;
    card(cv, 16, y, 448, 116, 16);
    ed_text_draw(cv, 32, y + 14, sf20(), ed_rgb(SH_TEXT), "Android 兼容层");
    ed_text_draw(cv, 32, y + 44, sf16(), ed_rgb(SH_MUTED), "解析 APK 清单、资源与图标");
    ed_text_draw(cv, 32, y + 68, sf16(), ed_rgb(SH_MUTED), "兼容执行器：番茄免费小说（com.dragon.read）");
    ed_text_draw(cv, 32, y + 92, sf16(), ed_rgb(SH_MUTED), "应用安装与卸载请在桌面『应用管理』中操作");

    y += 116 + 12;
    card(cv, 16, y, 448, 108, 16);
    int row0 = y;
    if (st.pressed == 20) ed_fill_round_rect(cv, 17, row0 + 1, 446, 52, 14, ed_rgb(0xF2F0EC));
    ed_icon_draw(cv, "refresh", 32, row0 + 16, 22, ed_rgb(SH_TEXT), 255);
    ed_text_draw(cv, 68, row0 + 15, sf20(), ed_rgb(SH_TEXT), "重启系统");
    ed_text_draw_right(cv, 448, row0 + 18, sf16(), ed_rgb(SH_MUTED), "重新启动 ESP32-S31");
    ed_fill_rect(cv, 32, row0 + 54, 416, 1, ed_rgb(SH_LINE));
    int row1 = y + 55;
    if (st.pressed == 21) ed_fill_round_rect(cv, 17, row1 + 1, 446, 51, 14, ed_rgb(0xF2F0EC));
    ed_icon_draw(cv, "power", 32, row1 + 15, 22, ed_rgb(SH_RED), 255);
    ed_text_draw(cv, 68, row1 + 14, sf20(), ed_rgb(SH_RED), "关机");
    ed_text_draw_right(cv, 448, row1 + 17, sf16(), ed_rgb(SH_MUTED), "断开供电并关闭设备");
}

static void draw_settings(ed_canvas_t *cv)
{
    ed_fill(cv, ed_rgb(SH_BG));
    clamp_scroll();
    ed_canvas_set_clip(cv, 0, SH_HDR, ED_SCREEN_W, ED_CONTENT_BOTTOM - SH_HDR);
    int base = SH_HDR - st.scroll;
    switch (st.page) {
    case SP_ROOT: draw_root(cv, base); break;
    case SP_DISPLAY: draw_display(cv, base); break;
    case SP_SOUND: draw_sound(cv, base); break;
    case SP_BATTERY: draw_battery(cv, base); break;
    case SP_STORAGE: draw_storage(cv, base); break;
    case SP_SYSTEM: draw_system(cv, base); break;
    default: break;
    }

    ed_canvas_reset_clip(cv);
    ed_fill_rect(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, SH_HDR - ED_CONTENT_Y, ed_rgb(SH_CARD));
    ed_fill_rect(cv, 0, SH_HDR - 1, ED_SCREEN_W, 1, ed_rgb(SH_LINE));
    static const char *titles[] = {"设置", "显示", "声音和振动", "电池", "存储", "系统"};
    if (st.page == SP_ROOT) {
        ed_text_draw(cv, 22, ED_CONTENT_Y + 18, sf24(), ed_rgb(SH_TEXT), titles[0]);
        ed_text_draw_right(cv, 460, ED_CONTENT_Y + 25, sf16(), ed_rgb(SH_MUTED), "ESP-Droid");
    } else {
        ed_icon_draw(cv, "back", 16, ED_CONTENT_Y + 17, 24, ed_rgb(SH_TEXT), 255);
        ed_text_draw(cv, 52, ED_CONTENT_Y + 19, sf20(), ed_rgb(SH_TEXT), titles[st.page]);
    }
}

/* ---------------- touch ---------------- */

static void sound_delta(int delta)
{
    int v = ed_prefs_get_int("volume", 55) + delta;
    if (v < 0) v = 0;
    if (v > 100) v = 100;
    ed_prefs_set_int("volume", v);
    if (ed_sys.set_volume) ed_sys.set_volume(v);
    ed_ui_invalidate();
}

static void settings_touch(int x, int y, int phase)
{
    if (y < SH_HDR) {
        if (phase == ED_TOUCH_UP && st.page != SP_ROOT && x < 70) set_page(SP_ROOT);
        return;
    }
    int local = (y - SH_HDR) + st.scroll;
    if (st.page == SP_DISPLAY) {
        int slider_y = 16 + 104;
        bool in_slider = (local >= slider_y - 10 && local <= slider_y + 64);
        if (phase == ED_TOUCH_DOWN) {
            st.down_x = x;
            st.down_y = y;
            st.moved = false;
            if (in_slider) {
                st.slider_drag = true;
                brightness_from_x(x);
            }
            return;
        }
        if (phase == ED_TOUCH_MOVE) {
            if (st.slider_drag) brightness_from_x(x);
            return;
        }
        if (phase == ED_TOUCH_UP && st.slider_drag) {
            st.slider_drag = false;
            apply_brightness(st.brightness, true);
            ed_ui_toast("屏幕亮度已设为 %d%%", st.brightness);
        }
        return;
    }

    if (phase == ED_TOUCH_DOWN) {
        st.down_x = x;
        st.down_y = y;
        st.down_scroll = st.scroll;
        st.moved = false;
        st.dragging = true;
        if (st.page == SP_SOUND) {
            if (ed_hit(x, local, 356, 8 + 9, 40, 36)) st.pressed = 10;
            else if (ed_hit(x, local, 406, 8 + 9, 40, 36)) st.pressed = 11;
            else if (ed_hit(x, local, 32, 210 + 12, 200, 42)) st.pressed = 12;
            else if (ed_hit(x, local, 248, 210 + 12, 200, 42)) st.pressed = 13;
            else if (ed_hit(x, local, 380, 100 + 10, 88, 46)) st.pressed = 14;
            else if (ed_hit(x, local, 380, 100 + 62, 88, 46)) st.pressed = 15;
        } else if (st.page == SP_SYSTEM) {
            int y0 = 12 + 142 + 12 + 116 + 12;
            if (ed_hit(x, local, 16, y0, 448, 54)) st.pressed = 20;
            else if (ed_hit(x, local, 16, y0 + 55, 448, 53)) st.pressed = 21;
        } else if (st.page == SP_ROOT) {
            root_layout_t L;
            root_layout(&L);
            int rows_y[7] = {
                L.y[0] + 26,
                L.y[1] + 26, L.y[1] + 26 + 58, L.y[1] + 26 + 116, L.y[1] + 26 + 174,
                L.y[2] + 26, L.y[2] + 26 + 58,
            };
            st.pressed = -1;
            for (int i = 0; i < 7; i++) {
                if (local >= rows_y[i] && local < rows_y[i] + 58) st.pressed = i;
            }
        }
        ed_ui_invalidate();
        return;
    }

    if (phase == ED_TOUCH_MOVE) {
        if (!st.dragging) return;
        int dy = y - st.down_y;
        if (abs(dy) > 8) st.moved = true;
        if (st.moved) {
            st.pressed = -1;
            int ns = st.down_scroll - dy;
            if (ns < 0) ns = 0;
            if (ns > st.max_scroll) ns = st.max_scroll;
            if (ns != st.scroll) {
                st.scroll = ns;
                ed_ui_invalidate();
            }
        }
        return;
    }

    if (phase == ED_TOUCH_UP) {
        bool moved = st.moved || abs(x - st.down_x) > 12;
        st.dragging = false;
        st.moved = false;
        int p = st.pressed;
        st.pressed = -1;
        ed_ui_invalidate();
        if (moved) return;

        if (st.page == SP_ROOT) {
            switch (p) {
            case 0: ed_ui_launch("wireless", NULL, NULL); break;
            case 1: set_page(SP_DISPLAY); break;
            case 2: set_page(SP_SOUND); break;
            case 3: set_page(SP_BATTERY); break;
            case 4: set_page(SP_STORAGE); break;
            case 5: ed_ui_launch("hardware", NULL, NULL); break;
            case 6: set_page(SP_SYSTEM); break;
            default: break;
            }
            return;
        }
        if (st.page == SP_SOUND) {
            if (p == 10) { sound_delta(-10); return; }
            if (p == 11) { sound_delta(10); return; }
            if (p == 12) {
                if (!ed_sys.sound_play || ed_sys.sound_play(ED_SND_TEST) != 0) ed_ui_toast("音频不可用");
                return;
            }
            if (p == 13) {
                if (ed_sys.haptic) ed_sys.haptic(85, 80);
                ed_ui_toast("已触发振动测试");
                return;
            }
            if (ed_hit(x, local, 380, 100 + 10, 88, 46)) {
                bool on = ed_prefs_get_int("sound", 0) == 0;
                ed_prefs_set_int("sound", on ? 1 : 0);
                ed_ui_toast(on ? "系统提示音已开启" : "系统提示音已关闭");
                if (on && ed_sys.sound_play) ed_sys.sound_play(ED_SND_TEST);
                ed_ui_invalidate();
                return;
            }
            if (ed_hit(x, local, 380, 100 + 62, 88, 46)) {
                bool on = ed_prefs_get_int("haptic", 0) == 0;
                ed_prefs_set_int("haptic", on ? 1 : 0);
                ed_ui_toast(on ? "触感反馈已开启" : "触感反馈已关闭");
                if (on && ed_sys.haptic) ed_sys.haptic(85, 70);
                ed_ui_invalidate();
                return;
            }
            return;
        }
        if (st.page == SP_SYSTEM) {
            if (p == 20) {
                ed_ui_toast("正在重启系统…");
                if (ed_sys.restart) ed_sys.restart();
            } else if (p == 21) {
                ed_ui_toast("正在关机…");
                if (ed_sys.power_off) ed_sys.power_off();
            }
            return;
        }
    }
}

/* ---------------- enter/exit/tick ---------------- */

static void settings_enter(const ed_app_t *app, const char *arg)
{
    (void)app;
    (void)arg;
    st.page = SP_ROOT;
    st.scroll = 0;
    st.dragging = false;
    st.slider_drag = false;
    st.pressed = -1;
    st.tick_acc = 0;
    st.brightness = ed_prefs_get_int("brightness", 80);
    if (st.brightness < 5) st.brightness = 5;
    if (st.brightness > 100) st.brightness = 100;
    if (ed_sys.storage_info) ed_sys.storage_info(&st.storage_total, &st.storage_used);
    if (ed_sys.set_brightness) ed_sys.set_brightness(st.brightness);
    clamp_scroll();
    ed_ui_invalidate();
}

static void settings_exit(void)
{
    if (st.page == SP_BATTERY && ed_sys.hw_deactivate) ed_sys.hw_deactivate(ED_HW_BATTERY);
    st.page = SP_ROOT;
}

static void settings_tick(uint32_t dt)
{
    if (st.page == SP_BATTERY) {
        st.tick_acc += dt;
        if (st.tick_acc >= 500) {
            st.tick_acc = 0;
            ed_ui_invalidate();
        }
    }
}

static bool settings_back(void)
{
    if (st.page != SP_ROOT) {
        set_page(SP_ROOT);
        return true;
    }
    return false;
}

const ed_app_ui_t ed_ui_settings = {
    .id = "settings",
    .enter = settings_enter,
    .exit = settings_exit,
    .draw = draw_settings,
    .touch = settings_touch,
    .tick = settings_tick,
    .back = settings_back,
};
