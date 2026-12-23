#include "ed_ui.h"

#include "ed_apk.h"
#include "ed_apps.h"
#include "ed_online.h"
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

#define LAUNCHER_MAX 8

typedef struct {
    char ui_id[16];
    char label[48];
    char package[96];
    char icon_name[16];
    bool has_custom_icon;
    uint8_t *custom_icon;
    bool has_app;
    ed_app_t app;
} launcher_item_t;

typedef struct {
    bool valid;
    char title[64];
    char sub[32];
    int pct;
    uint32_t ctop, cbot;
} cont_info_t;

static EXT_RAM_BSS_ATTR launcher_item_t s_items[LAUNCHER_MAX];
static int s_count;
static int s_pressed = -1; /* 0..count-1 items, 100 = continue widget */
static int s_down_x, s_down_y;
static uint32_t s_anim_ms = 220;

static uint8_t *launcher_icon_alloc(void)
{
#ifdef ESP_PLATFORM
    uint8_t *p = (uint8_t *)heap_caps_malloc(ED_ICON_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : (uint8_t *)malloc(ED_ICON_BYTES);
#else
    return (uint8_t *)malloc(ED_ICON_BYTES);
#endif
}

static void launcher_icon_free(uint8_t *p)
{
    if (!p) return;
#ifdef ESP_PLATFORM
    heap_caps_free(p);
#else
    free(p);
#endif
}

static void draw_centered_ellipsis(ed_canvas_t *cv, int cx, int y, const ed_font_t *f, ed_color_t color,
                                   const char *s, int maxw)
{
    int w = ed_text_width(f, s);
    if (w <= maxw) {
        ed_text_draw_center(cv, cx, y, f, color, s);
        return;
    }
    int ell_w = ed_font_glyph_advance(f, 0x2026);
    int avail = maxw - ell_w;
    if (avail < 0) avail = 0;
    int acc = 0;
    const char *p = s;
    const char *last = s;
    while (*p) {
        const char *nx = p;
        uint32_t cp = ed_utf8_next(&nx);
        int gw = ed_font_glyph_advance(f, cp);
        if (acc + gw > avail) break;
        acc += gw;
        p = nx;
        last = nx;
    }
    int bytes = (int)(last - s);
    int total = acc + ell_w;
    int x = cx - total / 2;
    if (bytes > 0) {
        char tmp[96];
        int n = bytes < (int)sizeof(tmp) - 4 ? bytes : (int)sizeof(tmp) - 4;
        memcpy(tmp, s, n);
        tmp[n] = 0;
        ed_text_draw(cv, x, y, f, color, tmp);
    }
    ed_text_draw(cv, x + acc, y, f, color, "…");
}

static void get_continue_info(cont_info_t *c)
{
    memset(c, 0, sizeof(*c));
    const char *ref = ed_prefs_get("fq_last_id", "");
    if (ref[0] == 'o' && ref[1] == ':') {
        int idx = ed_online_shelf_find(ref + 2);
        const ed_online_book_t *b = idx >= 0 ? ed_online_shelf_get(idx) : NULL;
        if (!b) return;
        snprintf(c->title, sizeof(c->title), "%s", b->title);
        int ch = b->last_chapter >= 0 ? b->last_chapter : 0;
        snprintf(c->sub, sizeof(c->sub), "第 %d 章", ch + 1);
        int total = b->chapter_total > 0 ? b->chapter_total : 1;
        c->pct = (ch + 1) * 100 / total;
        ed_online_colors(b->id, &c->ctop, &c->cbot);
        c->valid = true;
    }
}

void ed_ui_launcher_refresh(void)
{
    for (int i = 0; i < LAUNCHER_MAX; i++) {
        if (s_items[i].custom_icon) {
            launcher_icon_free(s_items[i].custom_icon);
            s_items[i].custom_icon = NULL;
        }
        s_items[i].has_custom_icon = false;
    }
    s_count = 0;
    int apps = ed_apps_count();
    for (int i = 0; i < apps && s_count < LAUNCHER_MAX - 3; i++) {
        const ed_app_t *a = ed_apps_get(i);
        if (!a) continue;
        launcher_item_t *it = &s_items[s_count];
        memset(it, 0, sizeof(*it));
        snprintf(it->label, sizeof(it->label), "%s", a->label);
        snprintf(it->package, sizeof(it->package), "%s", a->package);
        it->app = *a;
        it->has_app = true;
        bool fanqie = a->executor[0] && strcmp(a->executor, "fanqie") == 0;
        snprintf(it->ui_id, sizeof(it->ui_id), "%s", fanqie ? "fanqie" : "unsupported");
        snprintf(it->icon_name, sizeof(it->icon_name), "%s", fanqie ? "tomato" : "apk");
        if (a->has_icon) {
            it->custom_icon = launcher_icon_alloc();
            if (it->custom_icon && ed_apps_load_icon(a->package, it->custom_icon)) {
                it->has_custom_icon = true;
            } else {
                launcher_icon_free(it->custom_icon);
                it->custom_icon = NULL;
            }
        }
        s_count++;
    }
    static const struct { const char *id, *label, *icon; } builtins[] = {
        {"manager", "应用管理", "manager"},
        {"camera", "相机", "camera"},
        {"settings", "设置", "settings"},
    };
    const int builtin_count = (int)(sizeof(builtins) / sizeof(builtins[0]));
    for (int i = 0; i < builtin_count && s_count < LAUNCHER_MAX; i++) {
        launcher_item_t *it = &s_items[s_count++];
        memset(it, 0, sizeof(*it));
        snprintf(it->ui_id, sizeof(it->ui_id), "%s", builtins[i].id);
        snprintf(it->label, sizeof(it->label), "%s", builtins[i].label);
        snprintf(it->icon_name, sizeof(it->icon_name), "%s", builtins[i].icon);
        it->has_app = false;
    }
    s_pressed = -1;
    s_anim_ms = 0;
}

static int grid_item_y(int rows)
{
    return rows == 1 ? 172 : 160;
}

static int widget_y(int rows)
{
    return rows == 1 ? 330 : 368;
}

static int widget_h(void)
{
    return 64;
}

static int hit_test(int x, int y)
{
    int rows = s_count <= 4 ? 1 : 2;
    int gy = grid_item_y(rows);
    for (int i = 0; i < s_count; i++) {
        int col = i % 4, row = i / 4;
        int cx = 60 + col * 120;
        int iy = gy + row * 92;
        if (ed_hit(x, y, cx - 44, iy - 6, 88, 92)) return i;
    }
    cont_info_t c;
    get_continue_info(&c);
    if (c.valid) {
        int wy = widget_y(rows);
        if (ed_hit(x, y, 16, wy, 448, widget_h())) return 100;
    }
    return -1;
}

void ed_ui_launcher_touch(int x, int y, int phase)
{
    if (phase == ED_TOUCH_DOWN) {
        s_down_x = x;
        s_down_y = y;
        s_pressed = hit_test(x, y);
        if (s_pressed >= 0) ed_ui_invalidate();
    } else if (phase == ED_TOUCH_MOVE) {
        int hit = hit_test(x, y);
        if (hit != s_pressed) {
            if (hit >= 0) {
                s_pressed = hit;
                if (abs(x - s_down_x) > 14 || abs(y - s_down_y) > 14) s_pressed = -1;
            } else {
                s_pressed = -1;
            }
            ed_ui_invalidate();
        }
    } else if (phase == ED_TOUCH_UP) {
        int pressed = s_pressed;
        s_pressed = -1;
        ed_ui_invalidate();
        if (pressed < 0) return;
        int hit = hit_test(x, y);
        if (hit != pressed) return;
        if (pressed == 100) {
            const ed_app_t *app = ed_apps_find("com.dragon.read");
            ed_ui_launch("fanqie", app, "continue");
        } else if (pressed < s_count) {
            launcher_item_t *it = &s_items[pressed];
            ed_ui_launch(it->ui_id, it->has_app ? &it->app : NULL, NULL);
        }
    }
}

void ed_ui_launcher_tick(uint32_t dt_ms)
{
    if (s_anim_ms < 220) {
        s_anim_ms += dt_ms;
        if (s_anim_ms > 220) s_anim_ms = 220;
        ed_ui_invalidate();
    }
}

static void draw_continue_card(ed_canvas_t *cv, int wy, const cont_info_t *c)
{
    const ed_font_t *t16 = ed_font_get(16), *t20 = ed_font_get(20);
    bool pressed = (s_pressed == 100);
    ed_fill_round_rect(cv, 16, wy, 448, widget_h(), 14, ed_rgb(pressed ? 0x2B2B30 : 0x202024));
    ed_stroke_round_rect(cv, 16, wy, 448, widget_h(), 14, 1, ed_rgb(0x3A3A40), 255);
    ed_draw_cover(cv, 28, wy + 9, 34, 46, 6, c->ctop, c->cbot, c->title, NULL, false);
    ed_text_draw(cv, 76, wy + 6, t16, ed_rgb(0xFF9C7A), "继续阅读");
    ed_text_draw_ellipsis(cv, 76, wy + 25, t20, ed_rgb(0xF5F4F1), c->title, 250);
    char pct[16];
    snprintf(pct, sizeof(pct), "%d%%", c->pct > 100 ? 100 : c->pct);
    ed_text_draw_right(cv, 430, wy + 22, t16, ed_rgb(0x9B9892), pct);
    ed_icon_draw(cv, "arrow_right", 438, wy + 20, 20, ed_rgb(0x8F8C86), 255);
    (void)c->sub;
}

void ed_ui_launcher_draw(ed_canvas_t *cv)
{
    /* quiet dark wallpaper */
    ed_gradient_rect_v(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H, ed_rgb(0x141416), ed_rgb(0x1C1C1F));
    const ed_font_t *f24 = ed_font_get(24);
    const ed_font_t *f20 = ed_font_get(20);
    const ed_font_t *f16 = ed_font_get(16);

    int dy = 0;
    if (s_anim_ms < 220) {
        int inv = 220 - (int)s_anim_ms;
        dy = inv * inv * 10 / (220 * 220);
    }

    char clock[24] = "--:--";
    char date[48] = "ESP-Droid";
    if (ed_sys.get_clock) ed_sys.get_clock(clock, sizeof(clock));
    if (ed_sys.get_date) ed_sys.get_date(date, sizeof(date));
    ed_text_draw_scaled(cv, 28, 46, f24, ed_rgb(0xF7F6F3), clock, 2);
    ed_text_draw(cv, 30, 112, f16, ed_rgb(0x9B9892), date);
    ed_text_draw_right(cv, 452, 56, f16, ed_rgb(0x8F8C86), "ESP-Droid");
    ed_text_draw_right(cv, 452, 80, f16, ed_rgb(0x60605F), "v1.0");

    int rows = s_count <= 4 ? 1 : 2;
    int gy = grid_item_y(rows);
    for (int i = 0; i < s_count; i++) {
        int col = i % 4, row = i / 4;
        int cx = 60 + col * 120;
        int iy = gy + row * 92 + dy;
        launcher_item_t *it = &s_items[i];
        bool pressed = (s_pressed == i);
        if (pressed) {
            ed_fill_round_rect(cv, cx - 43, iy - 9, 86, 92, 18, ed_rgb(0x2E2E34));
        }
        int sz = pressed ? 58 : 62;
        int off = (62 - sz) / 2;
        ed_fill_round_rect_a(cv, cx - 31 + off, iy + 3 + off, sz, sz, 16, ed_rgb(0x000000), 70);
        if (it->has_custom_icon && it->custom_icon) {
            ed_appicon_draw_raw(cv, it->custom_icon, cx - 31 + off, iy + off, sz);
        } else {
            ed_appicon_draw(cv, it->icon_name, cx - 31 + off, iy + off, sz);
        }
        draw_centered_ellipsis(cv, cx, iy + 68, f16, ed_rgb(pressed ? 0xFFFFFF : 0xE4E2DE), it->label, 114);
    }

    cont_info_t c;
    get_continue_info(&c);
    if (c.valid) {
        draw_continue_card(cv, widget_y(rows) + dy, &c);
    } else {
        ed_text_draw_center(cv, 240, 384 + dy, f16, ed_rgb(0x6E6B66), "点击图标打开应用");
    }
}
