/* 相机 — 官方左侧 H2 摄像头模块（OV3640 / SC101IOT）
 * 实时预览 + 闪光灯/镜像切换 + JPEG 拍照保存 + 图库浏览与删除。 */
#include "ed_ui.h"

#include "ed_sys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "esp_heap_caps.h"
#endif
#ifndef EXT_RAM_BSS_ATTR
#define EXT_RAM_BSS_ATTR
#endif

#define CAM_W 480
#define CAM_H 480
#define CAM_BG 0x101419
#define CAM_CARD 0x20242C
#define CAM_TEXT 0xFFFFFF
#define CAM_MUTED 0xB8BEC8
#define CAM_ACCENT 0xFF8A5C
#define CAM_DANGER 0xD94A3D

#define CAM_BACK_X 48
#define CAM_BACK_Y 72
#define CAM_FLASH_X 330
#define CAM_FLASH_Y 72
#define CAM_FLIP_X 402
#define CAM_FLIP_Y 72
#define CAM_MODE_W 76
#define CAM_MODE_H 40
#define CAM_SHUTTER_X 240
#define CAM_SHUTTER_Y 392
#define CAM_GALLERY_X 72
#define CAM_GALLERY_Y 392
#define CAM_TRASH_X 428
#define CAM_TRASH_Y 72

enum { CAM_MODE_PREVIEW = 0, CAM_MODE_GALLERY };

static struct {
    int mode;
    bool flash;
    bool flip;
    bool gallery_ready;
    bool confirm_delete;
    bool was_capturing;
    int photo_index;
    int photo_size;
    char photo_name[24];
    int last_count;
    uint32_t last_seq;
    uint32_t feedback_ms;
    uint32_t anim_ms;
    int down_x, down_y;
    bool down_valid;
} s;

static uint16_t *s_gallery;

static uint16_t *gallery_ensure(void)
{
    if (s_gallery) return s_gallery;
#ifdef ESP_PLATFORM
    s_gallery = (uint16_t *)heap_caps_aligned_alloc(64, CAM_W * CAM_H * sizeof(uint16_t),
                                                   MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    s_gallery = (uint16_t *)malloc(CAM_W * CAM_H * sizeof(uint16_t));
#endif
    return s_gallery;
}

static void gallery_free(void)
{
    if (!s_gallery) return;
#ifdef ESP_PLATFORM
    heap_caps_free(s_gallery);
#else
    free(s_gallery);
#endif
    s_gallery = NULL;
}

static const ed_font_t *cf16(void) { return ed_font_get(16); }
static const ed_font_t *cf20(void) { return ed_font_get(20); }

static const ed_camera_status_t *cam_cur(void)
{
    return ed_sys.camera_status ? ed_sys.camera_status() : NULL;
}

static void preview_enable(bool on)
{
    if (ed_sys.camera_set_preview) ed_sys.camera_set_preview(on);
}

static void blit_crop(ed_canvas_t *cv, const uint16_t *src)
{
    const int crop_y = (CAM_H - ED_CONTENT_H) / 2;
    for (int r = 0; r < ED_CONTENT_H; r++) {
        memcpy(cv->fb + (ED_CONTENT_Y + r) * ED_SCREEN_W,
               src + (crop_y + r) * CAM_W, CAM_W * sizeof(uint16_t));
    }
}

static void draw_circle_button(ed_canvas_t *cv, int cx, int cy, const char *icon, bool active)
{
    if (active) {
        ed_fill_circle_a(cv, cx, cy, 20, ed_rgb(CAM_ACCENT), 235);
        ed_icon_draw_center(cv, icon, cx, cy, 20, ed_rgb(0xFFFFFF), 255);
    } else {
        ed_fill_circle_a(cv, cx, cy, 20, ed_rgb(0x000000), 130);
        ed_icon_draw_center(cv, icon, cx, cy, 20, ed_rgb(0xFFFFFF), 255);
    }
}

static void draw_back_fab(ed_canvas_t *cv)
{
    draw_circle_button(cv, CAM_BACK_X, CAM_BACK_Y, "back", false);
}

/* 模块为机械翻转：合拢=前置（不额外镜像），展开=后置（PPA 水平镜像校正画面） */
static void draw_mode_pill(ed_canvas_t *cv, int cx, int cy, bool rear)
{
    int x = cx - CAM_MODE_W / 2;
    int y = cy - CAM_MODE_H / 2;
    if (rear) {
        ed_fill_round_rect_a(cv, x, y, CAM_MODE_W, CAM_MODE_H, CAM_MODE_H / 2, ed_rgb(CAM_ACCENT), 235);
    } else {
        ed_fill_round_rect_a(cv, x, y, CAM_MODE_W, CAM_MODE_H, CAM_MODE_H / 2, ed_rgb(0x000000), 130);
    }
    ed_icon_draw_center(cv, "flip", cx - 20, cy, 18, ed_rgb(0xFFFFFF), 255);
    ed_text_draw_center(cv, cx + 10, cy - 10, cf16(), ed_rgb(0xFFFFFF), rear ? "后置" : "前置");
}

static void draw_placeholder(ed_canvas_t *cv, const ed_camera_status_t *cs, bool loading_frame)
{
    ed_fill_rect(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H, ed_rgb(CAM_BG));
    ed_appicon_draw(cv, "camera", (ED_SCREEN_W - 72) / 2, ED_CONTENT_Y + 92, 72);

    const ed_font_t *f20 = cf20();
    const ed_font_t *f16 = cf16();
    int y = ED_CONTENT_Y + 184;
    if (loading_frame) {
        ed_text_draw_center(cv, ED_SCREEN_W / 2, y, f20, ed_rgb(CAM_TEXT), "正在等待画面…");
        y += 42;
        ed_text_draw_center(cv, ED_SCREEN_W / 2, y, f16, ed_rgb(CAM_MUTED), "摄像头已连接，请稍候");
        return;
    }
    const char *title = "未检测到摄像头模块";
    if (cs && cs->starting) title = "正在检测摄像头…";
    else if (cs && cs->message[0] && strstr(cs->message, "未检测到") == NULL &&
             strstr(cs->message, "摄像头") == NULL) {
        title = cs->message;
    }
    ed_draw_wrapped(cv, 42, y, ED_SCREEN_W - 84, f20, ed_rgb(CAM_TEXT), title, 2, 28);
    y += 68;
    ed_draw_wrapped(cv, 46, y, ED_SCREEN_W - 92, f16, ed_rgb(CAM_MUTED),
                    "请将官方摄像头模块插入左侧 H2 插槽", 2, 24);
    y += 36;
    ed_draw_wrapped(cv, 46, y, ED_SCREEN_W - 92, f16, ed_rgb(CAM_MUTED),
                    "支持 OV3640 / SC101IOT，插入后会自动识别", 2, 24);
    if (cs && cs->starting) {
        int dots = (int)((s.anim_ms / 350) % 4);
        char buf[16] = "识别中";
        for (int i = 0; i < dots; i++) strcat(buf, ".");
        ed_text_draw_center(cv, ED_SCREEN_W / 2, ED_CONTENT_BOTTOM - 54, f16, ed_rgb(CAM_ACCENT), buf);
    } else {
        ed_text_draw_center(cv, ED_SCREEN_W / 2, ED_CONTENT_BOTTOM - 54, f16, ed_rgb(CAM_MUTED),
                            "正在自动重试…");
    }
}

static void draw_preview(ed_canvas_t *cv, const ed_camera_status_t *cs)
{
    bool has_frame = false;
    if (cs && cs->streaming && ed_sys.camera_get_preview) {
        const int crop_y = (CAM_H - ED_CONTENT_H) / 2;
        has_frame = ed_sys.camera_get_preview(cv->fb + ED_CONTENT_Y * ED_SCREEN_W,
                                              ED_SCREEN_W, ED_CONTENT_H, crop_y);
    }
    if (has_frame) {
        /* 预览帧已直接拷入内容区，只在其上叠加控件 */
    } else if (cs && cs->streaming) {
        draw_placeholder(cv, cs, true);
    } else {
        draw_placeholder(cv, cs, false);
    }

    /* 顶部/底部半透明控制区 */
    if (has_frame) {
        ed_fill_rect_a(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, 74, ed_rgb(0x000000), 95);
        ed_fill_rect_a(cv, 0, ED_CONTENT_BOTTOM - 96, ED_SCREEN_W, 96, ed_rgb(0x000000), 110);
    }
    draw_back_fab(cv);

    if (has_frame) {
        draw_circle_button(cv, CAM_FLASH_X, CAM_FLASH_Y, "flash", s.flash);
        draw_mode_pill(cv, CAM_FLIP_X, CAM_FLIP_Y, s.flip);

        char chip[48];
        if (cs->sensor[0] && cs->width > 0) {
            snprintf(chip, sizeof(chip), "%s · %d×%d", cs->sensor, cs->width, cs->height);
        } else {
            snprintf(chip, sizeof(chip), "DVP 摄像头");
        }
        const ed_font_t *f16 = cf16();
        int tw = ed_text_width(f16, chip);
        int cw = tw + 24;
        if (cw > 244) cw = 244;
        int cx = 76 + (CAM_FLASH_X - 28 - 76 - cw) / 2;
        if (cx < 76) cx = 76;
        ed_fill_round_rect_a(cv, cx, 54, cw, 36, 18, ed_rgb(0x000000), 135);
        ed_text_draw_center(cv, cx + cw / 2, 60, f16, ed_rgb(CAM_TEXT), chip);

        /* 快门按钮 */
        bool busy = cs->capturing;
        ed_fill_circle_a(cv, CAM_SHUTTER_X, CAM_SHUTTER_Y, 36, ed_rgb(0xFFFFFF), 240);
        ed_fill_circle_a(cv, CAM_SHUTTER_X, CAM_SHUTTER_Y, 29, ed_rgb(0x101419), busy ? 210 : 170);
        ed_fill_circle_a(cv, CAM_SHUTTER_X, CAM_SHUTTER_Y, busy ? 20 : 24, ed_rgb(0xFFFFFF),
                         busy ? 170 : 255);

        /* 图库入口 */
        ed_fill_round_rect_a(cv, CAM_GALLERY_X - 28, CAM_GALLERY_Y - 28, 56, 56, 16, ed_rgb(0x000000), 135);
        ed_icon_draw_center(cv, "gallery", CAM_GALLERY_X, CAM_GALLERY_Y, 26, ed_rgb(0xFFFFFF), 255);
        if (cs->photo_count > 0) {
            char badge[8];
            snprintf(badge, sizeof(badge), "%d", cs->photo_count > 99 ? 99 : cs->photo_count);
            ed_fill_circle(cv, CAM_GALLERY_X + 22, CAM_GALLERY_Y - 22, 10, ed_rgb(CAM_ACCENT));
            ed_text_draw_center(cv, CAM_GALLERY_X + 22, CAM_GALLERY_Y - 32, cf16(), ed_rgb(0xFFFFFF), badge);
        }

        char count_txt[32];
        snprintf(count_txt, sizeof(count_txt), "%d 张", cs->photo_count);
        ed_text_draw_right(cv, 448, CAM_SHUTTER_Y - 10, cf16(), ed_rgb(CAM_TEXT), count_txt);

        if (busy) {
            ed_text_draw_center(cv, ED_SCREEN_W / 2, CAM_SHUTTER_Y - 66, cf16(), ed_rgb(CAM_TEXT), "保存中…");
        }

        if (s.feedback_ms > 0) {
            uint32_t a = s.feedback_ms * 170U / 220U;
            if (a > 170) a = 170;
            ed_fill_rect_a(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H, ed_rgb(0xFFFFFF), (uint8_t)a);
        }
    }
}

static void gallery_load(int index)
{
    const ed_camera_status_t *cs = cam_cur();
    int count = cs ? cs->photo_count : 0;
    if (count <= 0) {
        s.gallery_ready = false;
        s.mode = CAM_MODE_PREVIEW;
        preview_enable(true);
        ed_ui_invalidate();
        return;
    }
    if (index < 0) index = 0;
    if (index >= count) index = count - 1;
    s.photo_index = index;
    s.gallery_ready = false;
    s.photo_name[0] = 0;
    s.photo_size = 0;
    if (ed_sys.camera_photo_info) {
        ed_sys.camera_photo_info(index, s.photo_name, sizeof(s.photo_name), &s.photo_size);
    }
    uint16_t *gbuf = gallery_ensure();
    if (ed_sys.camera_load_photo && gbuf) {
        s.gallery_ready = ed_sys.camera_load_photo(index, gbuf, CAM_W, CAM_H);
    }
    ed_ui_invalidate();
}

static void open_gallery(void)
{
    const ed_camera_status_t *cs = cam_cur();
    if (!cs || cs->photo_count <= 0) {
        ed_ui_toast("还没有照片");
        return;
    }
    s.mode = CAM_MODE_GALLERY;
    s.confirm_delete = false;
    preview_enable(false);
    gallery_load(cs->photo_count - 1);
}

static void close_gallery(void)
{
    s.mode = CAM_MODE_PREVIEW;
    s.confirm_delete = false;
    preview_enable(true);
    ed_ui_invalidate();
}

static void draw_gallery(ed_canvas_t *cv, const ed_camera_status_t *cs)
{
    ed_fill_rect(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H, ed_rgb(0x000000));
    if (s.gallery_ready && s_gallery) {
        blit_crop(cv, s_gallery);
    } else {
        ed_text_draw_center(cv, ED_SCREEN_W / 2, ED_CONTENT_Y + 190, cf20(), ed_rgb(CAM_MUTED),
                            "照片加载失败");
    }

    ed_fill_rect_a(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, 74, ed_rgb(0x000000), 105);
    ed_fill_rect_a(cv, 0, ED_CONTENT_BOTTOM - 58, ED_SCREEN_W, 58, ed_rgb(0x000000), 90);
    draw_back_fab(cv);
    ed_fill_circle_a(cv, CAM_TRASH_X, CAM_TRASH_Y, 20, ed_rgb(CAM_DANGER), 225);
    ed_icon_draw_center(cv, "trash", CAM_TRASH_X, CAM_TRASH_Y, 20, ed_rgb(0xFFFFFF), 255);

    int count = cs ? cs->photo_count : 0;
    char title[64];
    if (s.photo_size > 0) {
        snprintf(title, sizeof(title), "%s · %dKB", s.photo_name[0] ? s.photo_name : "照片",
                 (s.photo_size + 512) / 1024);
    } else {
        snprintf(title, sizeof(title), "%s", s.photo_name[0] ? s.photo_name : "照片");
    }
    ed_text_draw_center(cv, 238, 61, cf16(), ed_rgb(CAM_TEXT), title);

    if (count > 1) {
        ed_fill_circle_a(cv, 34, 236, 22, ed_rgb(0x000000), 105);
        ed_icon_draw_center(cv, "arrow_left", 34, 236, 20, ed_rgb(0xFFFFFF), 230);
        ed_fill_circle_a(cv, 446, 236, 22, ed_rgb(0x000000), 105);
        ed_icon_draw_center(cv, "arrow_right", 446, 236, 20, ed_rgb(0xFFFFFF), 230);
    }
    char page[32];
    snprintf(page, sizeof(page), "%d / %d", s.photo_index + 1, count);
    ed_text_draw_center(cv, ED_SCREEN_W / 2, ED_CONTENT_BOTTOM - 40, cf16(), ed_rgb(CAM_TEXT), page);

    if (s.confirm_delete) {
        ed_fill_rect_a(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H, ed_rgb(0x000000), 165);
        ed_fill_round_rect(cv, 76, 146, 328, 176, 20, ed_rgb(CAM_CARD));
        ed_text_draw_center(cv, ED_SCREEN_W / 2, 166, cf20(), ed_rgb(CAM_TEXT), "删除这张照片？");
        ed_text_draw_center(cv, ED_SCREEN_W / 2, 202, cf16(), ed_rgb(CAM_MUTED),
                            s.photo_name[0] ? s.photo_name : "照片");
        ed_fill_round_rect(cv, 100, 248, 124, 48, 16, ed_rgb(0x343A44));
        ed_text_draw_center(cv, 162, 260, cf16(), ed_rgb(CAM_TEXT), "取消");
        ed_fill_round_rect(cv, 256, 248, 124, 48, 16, ed_rgb(CAM_DANGER));
        ed_text_draw_center(cv, 318, 260, cf16(), ed_rgb(CAM_TEXT), "删除");
    }
}

static void camera_draw(ed_canvas_t *cv)
{
    const ed_camera_status_t *cs = cam_cur();
    if (s.mode == CAM_MODE_GALLERY) {
        draw_gallery(cv, cs);
    } else {
        draw_preview(cv, cs);
    }
}

static void camera_enter(const ed_app_t *app, const char *arg)
{
    (void)app;
    (void)arg;
    memset(&s, 0, sizeof(s));
    s.mode = CAM_MODE_PREVIEW;
    s.flash = ed_prefs_get_int("camera_flash", 0) != 0;
    s.flip = ed_prefs_get_int("camera_flip", 0) != 0;
    s.last_seq = 0xFFFFFFFFu;
    if (ed_sys.camera_start) ed_sys.camera_start();
    if (ed_sys.camera_set_flash) ed_sys.camera_set_flash(s.flash);
    if (ed_sys.camera_set_flip) ed_sys.camera_set_flip(s.flip);
    preview_enable(true);
    const ed_camera_status_t *cs = cam_cur();
    s.last_count = cs ? cs->photo_count : 0;
    ed_ui_invalidate();
}

static void camera_exit(void)
{
    preview_enable(false);
    if (ed_sys.camera_stop) ed_sys.camera_stop();
    s.mode = CAM_MODE_PREVIEW;
    s.gallery_ready = false;
    s.confirm_delete = false;
    gallery_free();
}

static void camera_tick(uint32_t dt_ms)
{
    const ed_camera_status_t *cs = cam_cur();
    if (!cs) return;
    if (s.mode == CAM_MODE_PREVIEW) {
        if (cs->frame_seq != s.last_seq) {
            s.last_seq = cs->frame_seq;
            ed_ui_invalidate();
        }
        if (cs->photo_count != s.last_count) {
            if (cs->photo_count > s.last_count) {
                ed_ui_toast("已保存 %s", cs->last_photo[0] ? cs->last_photo : "照片");
            }
            s.last_count = cs->photo_count;
            ed_ui_invalidate();
        }
        if (s.was_capturing && !cs->capturing) {
            if (cs->message[0] && strstr(cs->message, "已保存") == NULL) {
                ed_ui_toast("%s", cs->message);
            }
        }
        s.was_capturing = cs->capturing;
        if (s.feedback_ms > 0) {
            s.feedback_ms = s.feedback_ms > dt_ms ? s.feedback_ms - dt_ms : 0;
            ed_ui_invalidate();
        }
        if (!cs->streaming) {
            s.anim_ms += dt_ms;
            if (s.anim_ms >= 300) {
                s.anim_ms = 0;
                ed_ui_invalidate();
            }
        }
    }
}

static void handle_preview_tap(int x, int y)
{
    const ed_camera_status_t *cs = cam_cur();
    if (ed_hit(x, y, CAM_BACK_X - 26, CAM_BACK_Y - 26, 52, 52)) {
        ed_ui_key_back();
        return;
    }
    if (!cs || !cs->streaming) return;
    if (ed_hit(x, y, CAM_FLASH_X - 26, CAM_FLASH_Y - 26, 52, 52)) {
        s.flash = !s.flash;
        if (ed_sys.camera_set_flash) ed_sys.camera_set_flash(s.flash);
        ed_prefs_set_int("camera_flash", s.flash ? 1 : 0);
        ed_ui_toast(s.flash ? "闪光灯已开启" : "闪光灯已关闭");
        if (ed_sys.haptic) ed_sys.haptic(30, 10);
        ed_ui_invalidate();
        return;
    }
    if (ed_hit(x, y, CAM_FLIP_X - CAM_MODE_W / 2 - 4, CAM_FLIP_Y - 26, CAM_MODE_W + 8, 52)) {
        s.flip = !s.flip;
        if (ed_sys.camera_set_flip) ed_sys.camera_set_flip(s.flip);
        ed_prefs_set_int("camera_flip", s.flip ? 1 : 0);
        ed_ui_toast(s.flip ? "已切换为后置摄像头" : "已切换为前置摄像头");
        if (ed_sys.haptic) ed_sys.haptic(30, 10);
        ed_ui_invalidate();
        return;
    }
    if (ed_hit(x, y, CAM_GALLERY_X - 32, CAM_GALLERY_Y - 32, 64, 64)) {
        open_gallery();
        return;
    }
    int dx = x - CAM_SHUTTER_X;
    int dy = y - CAM_SHUTTER_Y;
    if (dx * dx + dy * dy <= 44 * 44) {
        if (cs->capturing) {
            ed_ui_toast("正在保存上一张照片…");
            return;
        }
        if (ed_sys.camera_capture && ed_sys.camera_capture() == 0) {
            s.feedback_ms = 220;
            s.was_capturing = true;
            if (ed_sys.haptic) ed_sys.haptic(45, 18);
            if (ed_sys.sound_play) ed_sys.sound_play(ED_SND_TAP);
            ed_ui_invalidate();
        } else {
            ed_ui_toast("摄像头尚未就绪");
        }
    }
}

static void handle_gallery_tap(int x, int y)
{
    const ed_camera_status_t *cs = cam_cur();
    int count = cs ? cs->photo_count : 0;
    if (s.confirm_delete) {
        if (ed_hit(x, y, 92, 242, 140, 60)) {
            s.confirm_delete = false;
            ed_ui_invalidate();
        } else if (ed_hit(x, y, 248, 242, 140, 60)) {
            s.confirm_delete = false;
            if (ed_sys.camera_delete_photo) ed_sys.camera_delete_photo(s.photo_index);
            cs = cam_cur();
            count = cs ? cs->photo_count : 0;
            s.last_count = count;
            if (count <= 0) {
                s.gallery_ready = false;
                close_gallery();
            } else {
                gallery_load(s.photo_index >= count ? count - 1 : s.photo_index);
            }
            ed_ui_toast("照片已删除");
        }
        return;
    }
    if (ed_hit(x, y, CAM_BACK_X - 26, CAM_BACK_Y - 26, 52, 52)) {
        close_gallery();
        return;
    }
    if (ed_hit(x, y, CAM_TRASH_X - 26, CAM_TRASH_Y - 26, 52, 52)) {
        s.confirm_delete = true;
        ed_ui_invalidate();
        return;
    }
    if (count > 1) {
        if (x < 130 || x > 350) {
            int next = s.photo_index + (x < 130 ? -1 : 1);
            if (next < 0) next = count - 1;
            if (next >= count) next = 0;
            gallery_load(next);
            if (ed_sys.haptic) ed_sys.haptic(25, 10);
        }
    }
}

static void camera_touch(int x, int y, int phase)
{
    if (phase == ED_TOUCH_DOWN) {
        s.down_x = x;
        s.down_y = y;
        s.down_valid = true;
        return;
    }
    if (phase != ED_TOUCH_UP || !s.down_valid) return;
    s.down_valid = false;
    int dx = x - s.down_x;
    int dy = y - s.down_y;
    if (dx * dx + dy * dy > 26 * 26) return;
    if (s.mode == CAM_MODE_GALLERY) {
        handle_gallery_tap(x, y);
    } else {
        handle_preview_tap(x, y);
    }
}

static bool camera_back(void)
{
    if (s.mode == CAM_MODE_GALLERY) {
        if (s.confirm_delete) {
            s.confirm_delete = false;
            ed_ui_invalidate();
            return true;
        }
        close_gallery();
        return true;
    }
    return false;
}

const ed_app_ui_t ed_ui_camera = {
    .id = "camera",
    .enter = camera_enter,
    .exit = camera_exit,
    .draw = camera_draw,
    .touch = camera_touch,
    .tick = camera_tick,
    .back = camera_back,
};
