#include "ed_ui.h"

#include "ed_online.h"
#include "ed_sys.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define COL_BAR 0x121214
#define COL_TOMATO 0xFF5A2E
#define COL_ACCENT 0xFF6B3D

static const ed_app_ui_t *const s_ui_list[] = {
    &ed_ui_fanqie, &ed_ui_manager, &ed_ui_wireless, &ed_ui_settings, &ed_ui_hardware,
    &ed_ui_camera, &ed_ui_unsupported,
};

static const ed_app_ui_t *s_cur_ui;
static ed_app_t s_cur_app;
static bool s_has_cur_app;
static char s_cur_arg[96];

typedef struct {
    const ed_app_ui_t *ui;
    ed_app_t app;
    bool has_app;
    char arg[96];
} nav_frame_t;
static nav_frame_t s_nav_stack[4];
static int s_nav_depth;
static bool s_no_push;
static bool s_recents_open;
static bool s_dirty = true;
static int s_nav_down = -1;
static int s_nav_pressed_zone = -1;
static uint32_t s_anim_ms;

static char s_toast[180];
static uint32_t s_toast_ms;

static bool s_busy;
static char s_busy_title[80];
static char s_busy_detail[128];
static char s_pending_install[96];

static bool s_net_pending;
static int s_net_kind;
static char s_net_arg[96];
static int s_net_num;
static bool s_web_search_pending;
static char s_web_search[72];

static ed_wifi_ap_t s_scan_aps[12];
static int s_scan_ap_count;
static int s_scan_rc;
static uint32_t s_fade_ms;

static void start_fade(void)
{
    s_fade_ms = 170;
    s_dirty = true;
}

int ed_ui_scan_result(void)
{
    return s_scan_rc;
}

const ed_wifi_ap_t *ed_ui_scan_aps(int *count)
{
    if (count) *count = s_scan_ap_count;
    return s_scan_aps;
}

static time_t s_last_clock_sec;

typedef struct {
    char ui_id[16];
    char package[96];
    char label[64];
    char arg[32];
} recent_t;

static recent_t s_recents[5];
static int s_recent_count;

bool ed_hit(int x, int y, int rx, int ry, int rw, int rh)
{
    return x >= rx && x < rx + rw && y >= ry && y < ry + rh;
}

void ed_ui_invalidate(void)
{
    s_dirty = true;
}

bool ed_ui_dirty(void)
{
    return s_dirty;
}

static const ed_app_ui_t *find_ui(const char *id)
{
    if (!id) return NULL;
    for (size_t i = 0; i < sizeof(s_ui_list) / sizeof(s_ui_list[0]); i++) {
        if (strcmp(s_ui_list[i]->id, id) == 0) return s_ui_list[i];
    }
    return NULL;
}

static void add_recent(const char *ui_id, const ed_app_t *app, const char *arg)
{
    if (!ui_id) return;
    recent_t r;
    memset(&r, 0, sizeof(r));
    snprintf(r.ui_id, sizeof(r.ui_id), "%s", ui_id);
    if (app) {
        snprintf(r.package, sizeof(r.package), "%s", app->package);
        snprintf(r.label, sizeof(r.label), "%s", app->label);
    }
    if (arg) snprintf(r.arg, sizeof(r.arg), "%s", arg);
    int idx = -1;
    for (int i = 0; i < s_recent_count; i++) {
        if (strcmp(s_recents[i].ui_id, r.ui_id) == 0 && strcmp(s_recents[i].package, r.package) == 0) {
            idx = i;
            break;
        }
    }
    if (idx >= 0) {
        for (int j = idx; j > 0; j--) s_recents[j] = s_recents[j - 1];
    } else {
        if (s_recent_count < 5) s_recent_count++;
        for (int j = s_recent_count - 1; j > 0; j--) s_recents[j] = s_recents[j - 1];
    }
    s_recents[0] = r;
}

void ed_ui_init(void)
{
    s_cur_ui = NULL;
    s_has_cur_app = false;
    s_nav_depth = 0;
    s_no_push = false;
    s_recents_open = false;
    s_toast[0] = 0;
    s_busy = false;
    s_last_clock_sec = 0;
    s_recent_count = 0;
    ed_ui_launcher_refresh();
    s_dirty = true;
}

void ed_ui_launch(const char *ui_id, const ed_app_t *app, const char *arg)
{
    if (!ui_id) return;
    const ed_app_ui_t *ui = find_ui(ui_id);
    if (!ui) ui = &ed_ui_unsupported;
    /* 应用内跳转（如 设置 → 网络 / 硬件）压栈，返回键回到上一级 */
    if (s_cur_ui && s_cur_ui != ui && !s_no_push && s_nav_depth < 4) {
        nav_frame_t *f = &s_nav_stack[s_nav_depth++];
        f->ui = s_cur_ui;
        f->app = s_cur_app;
        f->has_app = s_has_cur_app;
        snprintf(f->arg, sizeof(f->arg), "%s", s_cur_arg);
    }
    if (s_cur_ui && s_cur_ui->exit) s_cur_ui->exit();
    s_cur_ui = ui;
    if (app) {
        s_cur_app = *app;
        s_has_cur_app = true;
    } else {
        memset(&s_cur_app, 0, sizeof(s_cur_app));
        s_has_cur_app = false;
    }
    snprintf(s_cur_arg, sizeof(s_cur_arg), "%s", arg ? arg : "");
    s_recents_open = false;
    add_recent(ui_id, s_has_cur_app ? &s_cur_app : NULL, arg);
    if (ui->enter) ui->enter(s_has_cur_app ? &s_cur_app : NULL, s_cur_arg);
    ed_log("ui: launch %s (%s)", ui_id, s_cur_arg);
    start_fade();
}

static void nav_pop(void)
{
    if (s_nav_depth <= 0) {
        ed_ui_home();
        return;
    }
    if (s_cur_ui && s_cur_ui->exit) s_cur_ui->exit();
    nav_frame_t f = s_nav_stack[--s_nav_depth];
    s_cur_ui = f.ui;
    s_cur_app = f.app;
    s_has_cur_app = f.has_app;
    snprintf(s_cur_arg, sizeof(s_cur_arg), "%s", f.arg);
    s_recents_open = false;
    if (s_cur_ui && s_cur_ui->enter) s_cur_ui->enter(s_has_cur_app ? &s_cur_app : NULL, s_cur_arg);
    start_fade();
}

void ed_ui_home(void)
{
    if (s_cur_ui) {
        if (s_cur_ui->exit) s_cur_ui->exit();
        s_cur_ui = NULL;
        s_has_cur_app = false;
    }
    s_nav_depth = 0;
    s_recents_open = false;
    ed_ui_launcher_refresh();
    start_fade();
}

const ed_app_t *ed_ui_current_app(void)
{
    return s_has_cur_app ? &s_cur_app : NULL;
}

const char *ed_ui_current_arg(void)
{
    return s_cur_arg;
}

void ed_ui_toast(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(s_toast, sizeof(s_toast), fmt, ap);
    va_end(ap);
    s_toast_ms = 2600;
    s_dirty = true;
}

void ed_ui_busy_show(const char *title, const char *detail)
{
    s_busy = true;
    snprintf(s_busy_title, sizeof(s_busy_title), "%s", title ? title : "");
    snprintf(s_busy_detail, sizeof(s_busy_detail), "%s", detail ? detail : "");
    s_dirty = true;
}

void ed_ui_busy_hide(void)
{
    s_busy = false;
    s_dirty = true;
}

bool ed_ui_busy(void)
{
    return s_busy;
}

void ed_ui_request_install(const char *file_name)
{
    if (!file_name || !file_name[0]) return;
    snprintf(s_pending_install, sizeof(s_pending_install), "%s", file_name);
    ed_ui_busy_show("正在解析并安装 APK", file_name);
}

bool ed_ui_has_pending_install(void)
{
    return s_pending_install[0] != 0;
}

void ed_ui_process_pending_install(void)
{
    if (!s_pending_install[0]) return;
    char name[96];
    snprintf(name, sizeof(name), "%s", s_pending_install);
    s_pending_install[0] = 0;
    char path[192];
    ed_path_join(path, sizeof(path), ed_sys.upload_dir, name);
    char msg[160] = {0};
    ed_ui_busy_show("正在解析并安装 APK", name);
    s_dirty = true;
    int rc = ed_apps_install_apk(path, msg, sizeof(msg));
    ed_apps_refresh();
    ed_ui_launcher_refresh();
    ed_ui_busy_hide();
    ed_ui_toast("%s", msg[0] ? msg : (rc == 0 ? "安装完成" : "安装失败"));
    s_dirty = true;
}

void ed_ui_request_net(int kind, const char *arg, int num)
{
    s_net_kind = kind;
    snprintf(s_net_arg, sizeof(s_net_arg), "%s", arg ? arg : "");
    s_net_num = num;
    s_net_pending = true;
}

bool ed_ui_has_pending_net(void)
{
    return s_net_pending;
}

void ed_ui_process_pending_net(void)
{
    if (!s_net_pending) return;
    int kind = s_net_kind;
    char arg[96];
    snprintf(arg, sizeof(arg), "%s", s_net_arg);
    int num = s_net_num;
    s_net_pending = false;
    bool ok = false;
    if (kind == ED_NET_SEARCH) {
        ok = ed_online_search(arg);
    } else if (kind == ED_NET_OPEN_BOOK) {
        ok = ed_online_select(arg);
        if (ok && ed_online_cat_count() == 0) ok = ed_online_fetch_catalog_page(ed_online_cat_next_page());
    } else if (kind == ED_NET_MORE) {
        ok = ed_online_select(arg) && ed_online_fetch_catalog_page(num);
    } else if (kind == ED_NET_CHAPTER) {
        ok = ed_online_load_chapter(arg, num);
    } else if (kind == ED_NET_WIFI_SCAN) {
        int n = ed_sys.sta_scan ? ed_sys.sta_scan(s_scan_aps, 12) : -1;
        s_scan_rc = n;
        s_scan_ap_count = n > 0 ? n : 0;
        ed_wireless_net_done(n >= 0 ? 1 : 0);
        s_dirty = true;
        return;
    }
    ed_fanqie_net_done(kind, ok ? 1 : 0);
    s_dirty = true;
}

void ed_ui_request_web_search(const char *keyword)
{
    if (!keyword || !keyword[0]) return;
    snprintf(s_web_search, sizeof(s_web_search), "%s", keyword);
    s_web_search_pending = true;
    ed_ui_busy_show("正在书城搜索", keyword);
}

bool ed_ui_has_pending_web_search(void)
{
    return s_web_search_pending;
}

void ed_ui_process_pending_web_search(void)
{
    if (!s_web_search_pending) return;
    char kw[72];
    snprintf(kw, sizeof(kw), "%s", s_web_search);
    s_web_search_pending = false;
    bool ok = ed_online_search(kw);
    ed_ui_busy_hide();
    if (ok) {
        ed_ui_launch("fanqie", ed_apps_find("com.dragon.read"), "search");
        ed_ui_toast("已找到 %d 本相关书籍", ed_online_result_count());
    } else {
        ed_ui_toast("搜索失败：%s", ed_online_last_error());
    }
    s_dirty = true;
}

void ed_ui_key_back(void)
{
    if (s_busy) return;
    if (s_recents_open) {
        s_recents_open = false;
        s_dirty = true;
        return;
    }
    if (!s_cur_ui) return;
    if (s_cur_ui->back && s_cur_ui->back()) {
        start_fade();
    } else if (s_nav_depth > 0) {
        nav_pop();
    } else {
        ed_ui_home();
    }
}

void ed_ui_key_home(void)
{
    if (s_busy) return;
    ed_ui_home();
}

void ed_ui_key_recents(void)
{
    if (s_busy) return;
    s_recents_open = !s_recents_open;
    s_dirty = true;
}

static void trigger_nav(int zone)
{
    if (zone == 0) ed_ui_key_back();
    else if (zone == 1) ed_ui_key_home();
    else if (zone == 2) ed_ui_key_recents();
}

static int s_gest_x, s_gest_y;
static bool s_gest_moved;

void ed_ui_touch(int x, int y, int phase)
{
    if (s_busy) return;
    if (phase == ED_TOUCH_DOWN) {
        s_gest_x = x;
        s_gest_y = y;
        s_gest_moved = false;
        if (ed_sys.haptic && ed_prefs_get_int("haptic", 0)) ed_sys.haptic(32, 10);
    } else if (phase == ED_TOUCH_MOVE) {
        if (abs(x - s_gest_x) > 14 || abs(y - s_gest_y) > 14) s_gest_moved = true;
    } else if (phase == ED_TOUCH_UP) {
        if (!s_gest_moved && ed_sys.sound_play && ed_prefs_get_int("sound", 0)) ed_sys.sound_play(ED_SND_TAP);
    }
    if (y >= ED_SCREEN_H - ED_NAV_H) {
        int zone = -1;
        if (x < 180) zone = 0;
        else if (x < 300) zone = 1;
        else zone = 2;
        if (phase == ED_TOUCH_DOWN) {
            s_nav_down = 1;
            s_nav_pressed_zone = zone;
            s_dirty = true;
        } else if (phase == ED_TOUCH_MOVE) {
            if (s_nav_pressed_zone != zone) {
                s_nav_pressed_zone = zone;
                s_dirty = true;
            }
        } else if (phase == ED_TOUCH_UP) {
            int z = s_nav_pressed_zone;
            s_nav_down = -1;
            s_nav_pressed_zone = -1;
            s_dirty = true;
            if (z >= 0) trigger_nav(z);
        }
        return;
    }
    if (y < ED_STATUS_H) return;
    if (phase != ED_TOUCH_DOWN && s_nav_down >= 0) return;

    if (s_recents_open) {
        if (phase == ED_TOUCH_UP || phase == ED_TOUCH_DOWN) {
            if (ed_hit(x, y, 372, 36, 100, 34)) {
                if (phase == ED_TOUCH_UP) {
                    s_recent_count = 0;
                    s_recents_open = false;
                    s_dirty = true;
                }
                return;
            }
            for (int i = 0; i < s_recent_count; i++) {
                int cy = 78 + i * 76;
                if (ed_hit(x, y, 20, cy, 440, 66)) {
                    if (phase == ED_TOUCH_UP) {
                        recent_t r = s_recents[i];
                        const ed_app_t *app = r.package[0] ? ed_apps_find(r.package) : NULL;
                        s_nav_depth = 0;
                        s_no_push = true;
                        ed_ui_launch(r.ui_id, app, r.arg);
                        s_no_push = false;
                    }
                    return;
                }
            }
            if (phase == ED_TOUCH_UP && y > 78 + s_recent_count * 76 + 10) {
                s_recents_open = false;
                s_dirty = true;
            }
        }
        return;
    }

    if (s_cur_ui) {
        if (s_cur_ui->touch) s_cur_ui->touch(x, y, phase);
    } else {
        ed_ui_launcher_touch(x, y, phase);
    }
}

void ed_ui_tick(uint32_t dt_ms)
{
    static uint32_t clock_accum;
    s_anim_ms += dt_ms;
    clock_accum += dt_ms;
    if (clock_accum >= 200) {
        clock_accum = 0;
        time_t now = time(NULL);
        if (now != s_last_clock_sec) {
            s_last_clock_sec = now;
            s_dirty = true;
        }
    }
    if (s_toast[0]) {
        if (s_toast_ms <= dt_ms) {
            s_toast[0] = 0;
        } else {
            s_toast_ms -= dt_ms;
        }
        s_dirty = true;
    }
    if (s_busy) {
        s_dirty = true;
    }
    if (s_fade_ms) {
        if (s_fade_ms <= dt_ms) s_fade_ms = 0;
        else s_fade_ms -= dt_ms;
        s_dirty = true;
    }
    if (s_cur_ui && s_cur_ui->tick) s_cur_ui->tick(dt_ms);
    if (!s_cur_ui && !s_recents_open) ed_ui_launcher_tick(dt_ms);
}

static void draw_status_bar(ed_canvas_t *cv)
{
    ed_fill_rect(cv, 0, 0, ED_SCREEN_W, ED_STATUS_H, ed_rgb(COL_BAR));
    char clock[24] = "--:--";
    if (ed_sys.get_clock) ed_sys.get_clock(clock, sizeof(clock));
    const ed_font_t *f16 = ed_font_get(16);
    int fh = f16 ? f16->line_height : 22;
    int ty = (ED_STATUS_H - fh) / 2;
    /* keep status content clear of the rounded display corners */
    const int safe_x = 42;
    int iy = (ED_STATUS_H - 20) / 2;
    ed_text_draw(cv, safe_x, ty, f16, ed_rgb(0xFFFFFF), clock);
    int rx = ED_SCREEN_W - safe_x;
    rx -= 20;
    ed_icon_draw(cv, "battery", rx, iy, 20, ed_rgb(0xFFFFFF), 235);
    bool sta = ed_sys.sta_connected && ed_sys.sta_connected();
    bool ap = ed_sys.wifi_active && ed_sys.wifi_active();
    if (ap || sta) {
        rx -= 26;
        ed_icon_draw(cv, "wifi", rx, iy, 20, ed_rgb(sta ? 0x7BFFB0 : 0xFFB07A), 255);
    }
    /* divider */
    ed_fill_rect_a(cv, 0, ED_STATUS_H - 1, ED_SCREEN_W, 1, ed_rgb(0xFFFFFF), 18);
}

static void draw_nav_bar(ed_canvas_t *cv)
{
    int y0 = ED_SCREEN_H - ED_NAV_H;
    ed_fill_rect(cv, 0, y0, ED_SCREEN_W, ED_NAV_H, ed_rgb(COL_BAR));
    const int centers[3] = {120, 240, 360};
    const char *names[3] = {"back", "home", "recents"};
    int cy = y0 + ED_NAV_H / 2;
    for (int i = 0; i < 3; i++) {
        if (s_nav_down >= 0 && s_nav_pressed_zone == i) {
            ed_fill_circle(cv, centers[i], cy, 17, ed_rgb(0xFFFFFF));
            ed_fill_circle(cv, centers[i], cy, 17, ed_rgb(0x2A2A30));
        }
        ed_icon_draw_center(cv, names[i], centers[i], cy, 24, ed_rgb(0xFFFFFF), 235);
    }
}

static void draw_recents(ed_canvas_t *cv)
{
    ed_fill(cv, ed_rgb(0x14131A));
    ed_fill_rect_a(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H, ed_rgb(0x000000), 40);
    const ed_font_t *f20 = ed_font_get(20);
    const ed_font_t *f16 = ed_font_get(16);
    ed_text_draw(cv, 22, 38, f20, ed_rgb(0xFFFFFF), "最近任务");
    ed_text_draw(cv, 376, 42, f16, ed_rgb(0xFF8A5C), "清除全部");
    if (s_recent_count == 0) {
        ed_text_draw_center(cv, ED_SCREEN_W / 2, 210, f16, ed_rgb(0x8A8A96), "暂无最近任务");
        return;
    }
    for (int i = 0; i < s_recent_count; i++) {
        int cy = 78 + i * 76;
        ed_fill_round_rect(cv, 20, cy, 440, 66, 18, ed_rgb(0x25242E));
        ed_stroke_round_rect(cv, 20, cy, 440, 66, 18, 1, ed_rgb(0xFFFFFF), 20);
        const char *icon = "apk";
        if (strcmp(s_recents[i].ui_id, "fanqie") == 0) icon = "tomato";
        else if (strcmp(s_recents[i].ui_id, "manager") == 0) icon = "manager";
        else if (strcmp(s_recents[i].ui_id, "wireless") == 0) icon = "wireless";
        else if (strcmp(s_recents[i].ui_id, "settings") == 0) icon = "settings";
        else if (strcmp(s_recents[i].ui_id, "camera") == 0) icon = "camera";
        ed_appicon_draw(cv, icon, 36, cy + 11, 44);
        const char *label = s_recents[i].label[0] ? s_recents[i].label : s_recents[i].ui_id;
        ed_text_draw_ellipsis(cv, 94, cy + 8, f20, ed_rgb(0xFFFFFF), label, 330);
        const char *sub = s_recents[i].package[0] ? s_recents[i].package : "系统应用";
        ed_text_draw_ellipsis(cv, 94, cy + 36, f16, ed_rgb(0xA0A0AC), sub, 330);
    }
}

static void draw_toast(ed_canvas_t *cv)
{
    if (!s_toast[0]) return;
    const ed_font_t *f16 = ed_font_get(16);
    int maxw = 440;
    int tw = ed_text_width(f16, s_toast);
    int w = tw + 36;
    if (w > maxw) w = maxw;
    int h = 38;
    int x = (ED_SCREEN_W - w) / 2;
    int age = 2600 - (int)s_toast_ms;
    if (age < 0) age = 0;
    int slide = 0;
    if (age < 150) {
        int inv = 150 - age;
        slide = inv * inv * 14 / (150 * 150);
    }
    int y = ED_CONTENT_BOTTOM - 58 + slide;
    ed_fill_round_rect_a(cv, x + 1, y + 2, w, h, 19, ed_rgb(0x000000), 90);
    ed_fill_round_rect(cv, x, y, w, h, 19, ed_rgb(0x24242C));
    ed_text_draw_ellipsis(cv, x + 18, y + (h - f16->line_height) / 2, f16, ed_rgb(0xFFFFFF), s_toast, w - 36);
}

static void draw_busy(ed_canvas_t *cv)
{
    if (!s_busy) return;
    ed_fill_rect_a(cv, 0, 0, ED_SCREEN_W, ED_SCREEN_H, ed_rgb(0x000000), 150);
    int x = 60, y = 160, w = 360, h = 156;
    ed_fill_round_rect(cv, x, y, w, h, 24, ed_rgb(0x24242C));
    int ccx = x + w / 2, ccy = y + 40;
    for (int i = 0; i < 8; i++) {
        int phase = (int)((s_anim_ms / 90) % 8);
        int alpha = 60 + ((i + phase) % 8) * 24;
        if (alpha > 255) alpha = 255;
        int ang = i * 45;
        /* 8 dots around a circle using precomputed positions */
        static const int px[8] = {0, 7, 10, 7, 0, -7, -10, -7};
        static const int py[8] = {-10, -7, 0, 7, 10, 7, 0, -7};
        (void)ang;
        ed_fill_circle_a(cv, ccx + px[i], ccy + py[i], 3, ed_rgb(0xFF7A45), (uint8_t)alpha);
    }
    const ed_font_t *f20 = ed_font_get(20);
    const ed_font_t *f16 = ed_font_get(16);
    ed_text_draw_center(cv, ED_SCREEN_W / 2, y + 62, f20, ed_rgb(0xFFFFFF), s_busy_title);
    if (s_busy_detail[0]) {
        ed_text_draw_ellipsis(cv, x + 24, y + 100, f16, ed_rgb(0xB6B6C2), s_busy_detail, w - 48);
    }
}

void ed_ui_render(ed_canvas_t *cv)
{
    ed_canvas_reset_clip(cv);
    /* 各屏自行完整绘制内容区，状态栏/导航栏也各自铺底，避免每帧重复全屏清屏 */
    ed_canvas_set_clip(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H);
    if (s_recents_open) {
        draw_recents(cv);
    } else if (s_cur_ui && s_cur_ui->draw) {
        s_cur_ui->draw(cv);
    } else {
        ed_ui_launcher_draw(cv);
    }
    ed_canvas_reset_clip(cv);
    if (s_fade_ms) {
        int a = (int)(s_fade_ms * 120 / 170);
        if (a > 120) a = 120;
        ed_fill_rect_a(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H, ed_rgb(0x000000), (uint8_t)a);
    }
    draw_status_bar(cv);
    draw_nav_bar(cv);
    draw_toast(cv);
    draw_busy(cv);
    s_dirty = false;
}

/* ---------------- shared cover widget ---------------- */

void ed_draw_cover(ed_canvas_t *cv, int x, int y, int w, int h, int r, uint32_t c_top,
                   uint32_t c_bottom, const char *title, const char *author, bool big)
{
    ed_fill_round_rect_gradient_v(cv, x, y, w, h, r, ed_rgb(c_top), ed_rgb(c_bottom));
    int old_cx = cv->cx, old_cy = cv->cy, old_cw = cv->cw, old_ch = cv->ch;
    ed_canvas_set_clip(cv, x, y, w, h);
    /* soft decorative highlight */
    ed_fill_circle_a(cv, x + w - w / 4, y + h / 4, w / 3, ed_rgb(0xFFFFFF), 26);
    ed_fill_circle_a(cv, x + w / 6, y + h - h / 6, w / 4, ed_rgb(0x000000), 22);
    const ed_font_t *f24 = ed_font_get(24);
    const ed_font_t *f16 = ed_font_get(16);
    if (!title) title = "";
    if (big && w >= 90) {
        int per_line = (w - 12) / 24;
        if (per_line < 1) per_line = 1;
        int tchars = 0;
        for (const char *p = title; *p;) { ed_utf8_next(&p); tchars++; }
        if (tchars == 4 && per_line > 2) per_line = 2;
        int lines = 0;
        char line[16];
        int ytop = y + h / 5;
        const char *tp = title;
        while (*tp && lines < 3) {
            int bytes = 0, chars = 0;
            const char *scan = tp;
            while (*scan) {
                const char *nx = scan;
                ed_utf8_next(&nx);
                int nb = (int)(nx - scan);
                if (chars >= per_line || bytes + nb > (int)sizeof(line) - 1) break;
                bytes += nb;
                chars++;
                scan = nx;
            }
            if (bytes == 0) break;
            memcpy(line, tp, bytes);
            line[bytes] = 0;
            ed_text_draw_center(cv, x + w / 2, ytop + lines * 32, f24, ed_rgb(0xFFFFFF), line);
            tp += bytes;
            lines++;
        }
        if (author && author[0]) {
            ed_text_draw_ellipsis(cv, x + 8, y + h - 26, f16, ed_rgb(0xFFFFFF), author, w - 16);
        }
    } else {
        char lb[12];
        const char *tp = title;
        int n = 0, chars = 0;
        int maxc = (w >= 50) ? 2 : 1;
        while (*tp && chars < maxc) {
            const char *nx = tp;
            ed_utf8_next(&nx);
            int nb = (int)(nx - tp);
            if (n + nb >= (int)sizeof(lb)) break;
            memcpy(lb + n, tp, nb);
            n += nb;
            tp = nx;
            chars++;
        }
        lb[n] = 0;
        ed_text_draw_center(cv, x + w / 2, y + (h - f24->line_height) / 2, f24, ed_rgb(0xFFFFFF), lb);
    }
    ed_canvas_set_clip(cv, old_cx, old_cy, old_cw, old_ch);
}

int ed_draw_wrapped(ed_canvas_t *cv, int x, int y, int maxw, const ed_font_t *f, ed_color_t color,
                    const char *str, int max_lines, int line_h)
{
    if (!f || !str) return 0;
    int lines = 0;
    int cur_y = y;
    const char *p = str;
    while (*p && lines < max_lines) {
        const char *line_start = p;
        int w = 0;
        const char *q = p;
        while (*q) {
            const char *nx = q;
            uint32_t cp = ed_utf8_next(&nx);
            if (cp == '\n') {
                q = nx;
                break;
            }
            int gw = ed_font_glyph_advance(f, cp);
            if (w + gw > maxw && q > line_start) break;
            w += gw;
            q = nx;
        }
        int bytes = (int)(q - line_start);
        if (bytes > 0) ed_text_draw_bytes(cv, x, cur_y, f, color, line_start, bytes);
        cur_y += line_h;
        lines++;
        p = q;
        if (*p == '\n') p++;
        if (w == 0 && *p == 0) break;
    }
    return lines * line_h;
}

/* ---------------- boot splash ---------------- */

void ed_ui_draw_boot(ed_canvas_t *cv, int progress_pct, const char *status)
{
    ed_canvas_reset_clip(cv);
    ed_gradient_rect_v(cv, 0, 0, ED_SCREEN_W, ED_SCREEN_H, ed_rgb(0x1A1238), ed_rgb(0x3A1C6E));
    ed_fill_circle_a(cv, 420, 80, 130, ed_rgb(0xFF7A45), 40);
    ed_fill_circle_a(cv, 40, 430, 150, ed_rgb(0x8B5CF6), 40);
    ed_fill_circle_a(cv, 430, 400, 60, ed_rgb(0xFF5A2E), 46);
    /* logo mark: tomato-ish rounded square with book icon */
    ed_appicon_draw(cv, "tomato", ED_SCREEN_W / 2 - 44, 96, 88);
    const ed_font_t *f24 = ed_font_get(24);
    const ed_font_t *f16 = ed_font_get(16);
    const char *title = "ESP-Droid";
    int tw = ed_text_width(f24, title) * 2;
    ed_text_draw_scaled(cv, (ED_SCREEN_W - tw) / 2, 206, f24, ed_rgb(0xFFFFFF), title, 2);
    ed_text_draw_center(cv, ED_SCREEN_W / 2, 276, f16, ed_rgb(0xFFFFFF), "ESP32-S31 · Android 兼容运行环境");
    int bx = 100, bw = 280, by = 330;
    ed_fill_round_rect(cv, bx, by, bw, 8, 4, ed_rgb(0xFFFFFF));
    ed_fill_round_rect_a(cv, bx, by, bw, 8, 4, ed_rgb(0x000000), 120);
    int fw = bw * progress_pct / 100;
    if (fw > 8) {
        ed_fill_round_rect(cv, bx, by, fw, 8, 4, ed_rgb(0xFF7A45));
    }
    if (status && status[0]) {
        ed_text_draw_center(cv, ED_SCREEN_W / 2, by + 24, f16, ed_rgb(0xD8D0EA), status);
    }
    ed_text_draw_center(cv, ED_SCREEN_W / 2, 420, f16, ed_rgb(0xFFFFFF), "ESP-Mosaico · 480×480 AMOLED");
}
