/* 硬件与设备 —— 设备信息与按需硬件检测（离开页面自动释放传感器/音频） */
#include "ed_ui.h"

#include "ed_sys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define HW_BG 0xF4F2EE
#define HW_CARD 0xFFFFFF
#define HW_TEXT 0x1C1B19
#define HW_MUTED 0x78736C
#define HW_LINE 0xE8E4DD
#define HW_ACCENT 0xE8502A
#define HW_SOFT 0xFBE9E2
#define HW_GREEN 0x1E8E5A
#define HW_HDR 76

typedef struct {
    int info_title, info_y;
    int sens_title, imu_y, mag_y;
    int io_title, io_y;
    int aud_title, aud_y;
    int total_h;
} hw_layout_t;

static struct {
    int scroll, max_scroll;
    int down_x, down_y, down_scroll;
    int vel, vel_acc;
    bool dragging, moved;
    uint32_t anim_acc;
    bool active;
} s;

static const ed_font_t *hf16(void) { return ed_font_get(16); }
static const ed_font_t *hf20(void) { return ed_font_get(20); }
static const ed_font_t *hf24(void) { return ed_font_get(24); }

static void hw_layout(hw_layout_t *L)
{
    int y = 8;
    L->info_title = y;
    L->info_y = y + 30;
    y = L->info_y + 140 + 18;
    L->sens_title = y;
    L->imu_y = y + 30;
    L->mag_y = L->imu_y + 92 + 10;
    y = L->mag_y + 108 + 18;
    L->io_title = y;
    L->io_y = y + 30;
    y = L->io_y + 124 + 18;
    L->aud_title = y;
    L->aud_y = y + 30;
    L->total_h = L->aud_y + 148 + 34;
}

static void clamp_scroll(void)
{
    hw_layout_t L;
    hw_layout(&L);
    int max = L.total_h - (ED_CONTENT_BOTTOM - HW_HDR);
    if (max < 0) max = 0;
    s.max_scroll = max;
    if (s.scroll > max) s.scroll = max;
    if (s.scroll < 0) s.scroll = 0;
}

static const ed_hw_status_t *hw_cur(void)
{
    return ed_sys.hw_status ? ed_sys.hw_status() : NULL;
}

static void draw_card(ed_canvas_t *cv, int x, int y, int w, int h)
{
    ed_fill_round_rect(cv, x, y, w, h, 14, ed_rgb(HW_CARD));
    ed_stroke_round_rect(cv, x, y, w, h, 14, 1, ed_rgb(HW_LINE), 255);
}

static void draw_section(ed_canvas_t *cv, int y, const char *title, const char *right)
{
    ed_text_draw(cv, 20, y, hf20(), ed_rgb(HW_TEXT), title);
    if (right) ed_text_draw_right(cv, 460, y + 4, hf16(), ed_rgb(HW_MUTED), right);
}

static void draw_button(ed_canvas_t *cv, int x, int y, int w, int h, const char *label, ed_color_t bg, ed_color_t fg)
{
    ed_fill_round_rect(cv, x, y, w, h, 10, bg);
    ed_text_draw_center(cv, x + w / 2, y + (h - hf16()->line_height) / 2, hf16(), fg, label);
}

static void draw_kv(ed_canvas_t *cv, int lx, int vx, int y, const char *k, const char *v)
{
    ed_text_draw(cv, lx, y, hf16(), ed_rgb(HW_MUTED), k);
    ed_text_draw(cv, vx, y, hf16(), ed_rgb(HW_TEXT), v);
}

static void draw_hardware(ed_canvas_t *cv)
{
    const ed_font_t *t16 = hf16(), *t20 = hf20(), *t24 = hf24();
    const ed_hw_status_t *hw = hw_cur();
    ed_hw_status_t dummy;
    if (!hw) {
        memset(&dummy, 0, sizeof(dummy));
        hw = &dummy;
    }
    ed_fill(cv, ed_rgb(HW_BG));
    clamp_scroll();
    ed_canvas_set_clip(cv, 0, HW_HDR, ED_SCREEN_W, ED_CONTENT_BOTTOM - HW_HDR);
    int base = HW_HDR - s.scroll;
    hw_layout_t L;
    hw_layout(&L);
    char buf[96];

    /* ---------- device info ---------- */
    draw_section(cv, base + L.info_title, "设备信息", NULL);
    int iy = base + L.info_y;
    draw_card(cv, 16, iy, 448, 140);
    draw_kv(cv, 32, 112, iy + 16, "设备型号", "ESP-Mosaico");
    draw_kv(cv, 256, 336, iy + 16, "主板版本", hw->board_rev[0] ? hw->board_rev : "V1.2");
    draw_kv(cv, 32, 112, iy + 58, "主控芯片", "ESP32-S31");
    draw_kv(cv, 256, 336, iy + 58, "内存", "16MB PSRAM");
    draw_kv(cv, 32, 112, iy + 100, "屏幕", "480x480 AMOLED");
    draw_kv(cv, 256, 336, iy + 100, "存储", "NOR + NAND");

    /* ---------- sensors ---------- */
    draw_section(cv, base + L.sens_title, "硬件检测", "离开自动关闭");
    int sy = base + L.imu_y;
    draw_card(cv, 16, sy, 448, 92);
    ed_text_draw(cv, 32, sy + 12, t16, ed_rgb(HW_MUTED), "六轴姿态 BMI270");
    if (hw->imu_ok) {
        snprintf(buf, sizeof(buf), "加速度 %.2f / %.2f / %.2f g", hw->accel[0], hw->accel[1], hw->accel[2]);
        ed_text_draw(cv, 32, sy + 38, t16, ed_rgb(HW_TEXT), buf);
        snprintf(buf, sizeof(buf), "角速度 %.2f / %.2f / %.2f", hw->gyro[0], hw->gyro[1], hw->gyro[2]);
        ed_text_draw(cv, 32, sy + 62, t16, ed_rgb(HW_TEXT), buf);
    } else {
        ed_text_draw(cv, 32, sy + 42, t16, ed_rgb(HW_ACCENT), "未检测到");
    }

    int my = base + L.mag_y;
    draw_card(cv, 16, my, 448, 108);
    ed_text_draw(cv, 32, my + 12, t16, ed_rgb(HW_MUTED), "双磁力计 BMM150");
    snprintf(buf, sizeof(buf), "方位 %d°", hw->heading_deg);
    ed_text_draw_right(cv, 448, my + 12, t16, ed_rgb((hw->mag_ok[0] || hw->mag_ok[1]) ? HW_GREEN : HW_MUTED), buf);
    if (hw->mag_ok[0]) {
        snprintf(buf, sizeof(buf), "左 %.1f / %.1f / %.1f", hw->mag[0][0], hw->mag[0][1], hw->mag[0][2]);
        ed_text_draw(cv, 32, my + 42, t16, ed_rgb(HW_TEXT), buf);
    } else {
        ed_text_draw(cv, 32, my + 42, t16, ed_rgb(HW_MUTED), "左 未检测到");
    }
    if (hw->mag_ok[1]) {
        snprintf(buf, sizeof(buf), "右 %.1f / %.1f / %.1f", hw->mag[1][0], hw->mag[1][1], hw->mag[1][2]);
        ed_text_draw(cv, 32, my + 68, t16, ed_rgb(HW_TEXT), buf);
    } else {
        ed_text_draw(cv, 32, my + 68, t16, ed_rgb(HW_MUTED), "右 未检测到");
    }

    /* ---------- expansion & keys ---------- */
    draw_section(cv, base + L.io_title, "扩展与按键", "V1.2 扩展槽");
    int oy = base + L.io_y;
    draw_card(cv, 16, oy, 448, 124);
    draw_kv(cv, 32, 150, oy + 14, "左侧扩展槽", hw->sub_left ? "已插入模块" : "未插入");
    draw_kv(cv, 32, 150, oy + 44, "右侧扩展槽", hw->sub_right ? "已插入模块" : "未插入");
    draw_kv(cv, 32, 150, oy + 74, "状态指示灯", hw->led_supported ? "已支持（随充电状态亮起）" : "V1.2 未配备");
    draw_kv(cv, 32, 150, oy + 102, "系统按键", "AI 键返回 · BOOT 键主页");

    /* ---------- audio test ---------- */
    draw_section(cv, base + L.aud_title, "音频硬件测试", "仅测试时启用");
    int ay = base + L.aud_y;
    draw_card(cv, 16, ay, 448, 148);
    draw_button(cv, 32, ay + 16, 200, 44, "播放提示音", ed_rgb(HW_SOFT), ed_rgb(HW_ACCENT));
    draw_button(cv, 248, ay + 16, 200, 44, "录音 3 秒回放", ed_rgb(HW_SOFT), ed_rgb(HW_ACCENT));
    const char *st = "未检测到音频设备";
    ed_color_t sc = ed_rgb(HW_ACCENT);
    if (hw->audio_busy == 1) {
        st = "正在录音，请对着麦克风说话…";
        sc = ed_rgb(HW_ACCENT);
    } else if (hw->audio_busy == 2) {
        st = "正在回放录音…";
        sc = ed_rgb(HW_ACCENT);
    } else if (hw->audio_ok) {
        st = hw->mic_ok ? "扬声器与麦克风已就绪" : "扬声器已就绪，未检测到麦克风";
        sc = hw->mic_ok ? ed_rgb(HW_GREEN) : ed_rgb(HW_MUTED);
    }
    ed_draw_wrapped(cv, 32, ay + 74, 416, t16, sc, st, 2, 26);
    ed_text_draw(cv, 32, ay + 122, t16, ed_rgb(HW_MUTED), "音量与提示音开关在 设置-声音和振动");

    /* header */
    ed_canvas_reset_clip(cv);
    ed_fill_rect(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, HW_HDR - ED_CONTENT_Y, ed_rgb(HW_CARD));
    ed_fill_rect(cv, 0, HW_HDR - 1, ED_SCREEN_W, 1, ed_rgb(HW_LINE));
    ed_icon_draw(cv, "back", 16, ED_CONTENT_Y + 13, 24, ed_rgb(HW_TEXT), 255);
    ed_text_draw(cv, 52, ED_CONTENT_Y + 12, t20, ed_rgb(HW_TEXT), "硬件与设备");
    (void)t24;
}

static void hardware_touch(int x, int y, int phase)
{
    if (y < HW_HDR) {
        if (phase == ED_TOUCH_UP && x < 70) ed_ui_key_back();
        return;
    }
    hw_layout_t L;
    hw_layout(&L);
    int local_y = (y - HW_HDR) + s.scroll;
    if (phase == ED_TOUCH_DOWN) {
        s.down_x = x;
        s.down_y = y;
        s.down_scroll = s.scroll;
        s.moved = false;
        s.dragging = true;
        s.vel = 0;
        s.vel_acc = 0;
    } else if (phase == ED_TOUCH_MOVE) {
        if (!s.dragging) return;
        int dy = y - s.down_y;
        if (abs(dy) > 8) s.moved = true;
        if (s.moved) {
            int prev = s.scroll;
            int ns = s.down_scroll - dy;
            if (ns < 0) ns = 0;
            if (ns > s.max_scroll) ns = s.max_scroll;
            if (ns != s.scroll) {
                s.scroll = ns;
                ed_ui_invalidate();
            }
            if (s.scroll != prev) {
                int v = s.scroll - prev;
                if (v > 28) v = 28;
                if (v < -28) v = -28;
                s.vel = v;
            }
        }
    } else if (phase == ED_TOUCH_UP) {
        s.dragging = false;
        if (s.moved || abs(x - s.down_x) > 12) {
            s.vel_acc = 0;
            return;
        }
        s.vel = 0;
        const ed_hw_status_t *hw = hw_cur();
        int ay = L.aud_y;
        if (ed_hit(x, local_y, 32, ay + 16, 200, 44)) {
            if (!ed_sys.sound_play || ed_sys.sound_play(ED_SND_TEST) != 0) ed_ui_toast("音频不可用");
            return;
        }
        if (ed_hit(x, local_y, 248, ay + 16, 200, 44)) {
            if (hw && hw->audio_busy) {
                ed_ui_toast("音频正在忙碌");
            } else if (hw && hw->audio_ok && !hw->mic_ok) {
                ed_ui_toast("未检测到麦克风");
            } else if (ed_sys.sound_play && ed_sys.sound_play(ED_SND_RECORD_PLAY) == 0) {
                ed_ui_toast("开始录音，3 秒后回放");
            } else {
                ed_ui_toast("录音启动失败");
            }
            return;
        }
    }
}

static void hardware_enter(const ed_app_t *app, const char *arg)
{
    (void)app;
    (void)arg;
    s.scroll = 0;
    s.max_scroll = 0;
    s.vel = 0;
    s.vel_acc = 0;
    s.dragging = false;
    s.moved = false;
    s.anim_acc = 0;
    s.active = true;
    if (ed_sys.hw_activate) ed_sys.hw_activate(ED_HW_SENSORS | ED_HW_SUBBOARD);
    ed_ui_invalidate();
}

static void hardware_exit(void)
{
    s.active = false;
    if (ed_sys.hw_deactivate) ed_sys.hw_deactivate(ED_HW_SENSORS | ED_HW_SUBBOARD | ED_HW_AUDIO);
}

static void hardware_tick(uint32_t dt)
{
    if (!s.active) return;
    bool anim = false;
    if (!s.dragging && s.vel != 0) {
        s.vel_acc += (int)dt;
        while (s.vel_acc >= 16) {
            s.vel_acc -= 16;
            int prev = s.scroll;
            s.scroll += s.vel;
            if (s.scroll < 0) {
                s.scroll = 0;
                s.vel = 0;
            } else if (s.scroll > s.max_scroll) {
                s.scroll = s.max_scroll;
                s.vel = 0;
            }
            s.vel = s.vel * 86 / 100;
            if (abs(s.vel) < 1) s.vel = 0;
            if (s.scroll != prev) anim = true;
        }
    }
    s.anim_acc += dt;
    if (s.anim_acc >= 350) {
        s.anim_acc = 0;
        anim = true;
    }
    if (anim) ed_ui_invalidate();
}

const ed_app_ui_t ed_ui_hardware = {
    .id = "hardware",
    .enter = hardware_enter,
    .exit = hardware_exit,
    .draw = draw_hardware,
    .touch = hardware_touch,
    .tick = hardware_tick,
    .back = NULL,
};
