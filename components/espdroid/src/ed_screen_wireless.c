/* 网络与传输 — 设备热点 / 家庭 Wi-Fi 扫描与直连（屏幕键盘输入密码）/ 网页上传 */
#include "ed_ui.h"

#include "ed_apps.h"
#include "ed_sys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W_BG 0xF4F2EE
#define W_CARD 0xFFFFFF
#define W_TEXT 0x1C1B19
#define W_MUTED 0x78736C
#define W_LINE 0xE8E4DD
#define W_ACCENT 0xE8502A
#define W_ACCENT_SOFT 0xFBE9E2
#define W_GREEN 0x1E8E5A
#define W_AMBER 0xC47A1A
#define W_RED 0xD1432A
#define W_HDR 76

enum { WP_OVERVIEW = 0, WP_LIST, WP_PASS };
enum { WS_IDLE = 0, WS_SCANNING, WS_DONE, WS_ERR };
enum { K_CHAR = 0, K_SHIFT, K_BACK, K_LAYER, K_SPACE, K_CONNECT };

typedef struct {
    int x, y, w, h;
    int kind;
    char code;
    const char *label;
    bool accent;
    bool active;
} key_t;

typedef struct {
    int page;
    bool direct; /* opened straight to Wi-Fi list from another app */
    int page_dir;
    uint32_t page_anim;
    uint32_t anim_acc;
    uint32_t elapsed;
    /* hotspot */
    int ap_state; /* 0 idle, 1 starting, 2 active, 3 failed */
    uint32_t ap_elapsed;
    /* list */
    int scan_state;
    int scroll, max_scroll;
    bool dragging;
    int down_x, down_y, down_scroll;
    int vel, vel_acc;
    bool moved;
    /* password / manual entry */
    char sel_ssid[33];
    int sel_auth;
    bool manual;
    int field; /* 0 ssid, 1 password */
    char ssid_in[33];
    int ssid_len;
    char pass[72];
    int pass_len;
    int layer;
    bool shift;
    int pressed_key;
    bool connecting;
    uint32_t conn_ms;
    char conn_err[96];
} wireless_state_t;

static wireless_state_t w;

static bool wifi_back(void);

static const ed_font_t *wf16(void) { return ed_font_get(16); }
static const ed_font_t *wf20(void) { return ed_font_get(20); }

/* ---------------- text helpers ---------------- */

static void ellipsis_draw(ed_canvas_t *cv, int x, int y, const ed_font_t *f, ed_color_t color,
                          const char *s, int maxw)
{
    ed_text_draw_ellipsis(cv, x, y, f, color, s, maxw);
}

static void draw_soft_card(ed_canvas_t *cv, int x, int y, int w_, int h_, int r)
{
    ed_fill_round_rect(cv, x, y, w_, h_, r, ed_rgb(W_CARD));
    ed_stroke_round_rect(cv, x, y, w_, h_, r, 1, ed_rgb(W_LINE), 255);
}

/* ---------------- hotspot ---------------- */

static void try_start_ap(void)
{
    bool active = ed_sys.wifi_active && ed_sys.wifi_active();
    if (active) {
        w.ap_state = 2;
        return;
    }
    w.ap_state = 1;
    w.ap_elapsed = 0;
    if (ed_sys.wifi_start) {
        int rc = ed_sys.wifi_start();
        if (rc != 0) w.ap_state = 3;
    } else {
        w.ap_state = 3;
    }
}

/* ---------------- Wi-Fi list ---------------- */

static void clamp_list_scroll(void)
{
    int count = 0;
    ed_ui_scan_aps(&count);
    int content = 36 + count * 64 + 12 + 56 + 26;
    int max = content - (ED_CONTENT_BOTTOM - W_HDR);
    if (max < 0) max = 0;
    w.max_scroll = max;
    if (w.scroll > max) w.scroll = max;
    if (w.scroll < 0) w.scroll = 0;
}

static void start_scan(void)
{
    w.scan_state = WS_SCANNING;
    w.scroll = 0;
    w.vel = 0;
    w.vel_acc = 0;
    w.dragging = false;
    w.moved = false;
    w.max_scroll = 0;
    if (!ed_sys.sta_scan) {
        w.scan_state = WS_ERR;
        ed_ui_invalidate();
        return;
    }
    ed_ui_invalidate();
    ed_ui_request_net(ED_NET_WIFI_SCAN, "", 0);
}

void ed_wireless_net_done(int ok)
{
    if (w.page == WP_LIST) {
        w.scan_state = ok ? WS_DONE : WS_ERR;
        clamp_list_scroll();
        ed_ui_invalidate();
    }
}

static void go_list(void)
{
    w.page = WP_LIST;
    w.page_dir = 1;
    w.page_anim = 0;
    w.scroll = 0;
    w.vel = 0;
    w.dragging = false;
    w.moved = false;
    start_scan();
}

static void go_overview(void)
{
    w.page = WP_OVERVIEW;
    w.page_dir = -1;
    w.page_anim = 0;
    ed_ui_invalidate();
}

static void open_password_for(const char *ssid, int auth, bool manual)
{
    w.page = WP_PASS;
    w.page_dir = 1;
    w.page_anim = 0;
    w.manual = manual;
    w.sel_auth = auth;
    w.connecting = false;
    w.conn_ms = 0;
    w.conn_err[0] = 0;
    w.pressed_key = -1;
    w.layer = 0;
    w.shift = false;
    if (manual) {
        w.field = 0;
        w.ssid_in[0] = 0;
        w.ssid_len = 0;
        w.sel_ssid[0] = 0;
    } else {
        w.field = 1;
        snprintf(w.sel_ssid, sizeof(w.sel_ssid), "%s", ssid ? ssid : "");
        w.ssid_in[0] = 0;
        w.ssid_len = 0;
    }
    w.pass[0] = 0;
    w.pass_len = 0;
    ed_ui_invalidate();
}

/* ---------------- keyboard ---------------- */

static int build_keys(key_t *ks)
{
    int n = 0;
    int y0 = 236;
    const int h = 42;
    const int step = 46;
    const int gx = 8;
    /* row 0 */
    if (w.layer == 0) {
        static const char *r0 = "qwertyuiop";
        for (int i = 0; r0[i]; i++, n++) {
            key_t *k = &ks[n];
            memset(k, 0, sizeof(*k));
            k->x = gx + i * step;
            k->y = y0;
            k->w = 42;
            k->h = h;
            k->kind = K_CHAR;
            k->code = r0[i];
        }
        static const char *r1 = "asdfghjkl";
        int total = 9 * 42 + 8 * 4;
        int sx = (ED_SCREEN_W - total) / 2;
        for (int i = 0; r1[i]; i++, n++) {
            key_t *k = &ks[n];
            memset(k, 0, sizeof(*k));
            k->x = sx + i * step;
            k->y = y0 + 50;
            k->w = 42;
            k->h = h;
            k->kind = K_CHAR;
            k->code = r1[i];
        }
        /* row 2: shift + zxcvbnm + backspace */
        int ry = y0 + 100;
        key_t *sh = &ks[n++];
        memset(sh, 0, sizeof(*sh));
        sh->x = 15;
        sh->y = ry;
        sh->w = 58;
        sh->h = h;
        sh->kind = K_SHIFT;
        sh->label = "大写";
        sh->active = w.shift;
        static const char *r2 = "zxcvbnm";
        for (int i = 0; r2[i]; i++, n++) {
            key_t *k = &ks[n];
            memset(k, 0, sizeof(*k));
            k->x = 81 + i * step;
            k->y = ry;
            k->w = 42;
            k->h = h;
            k->kind = K_CHAR;
            k->code = r2[i];
        }
        key_t *bk = &ks[n++];
        memset(bk, 0, sizeof(*bk));
        bk->x = 407;
        bk->y = ry;
        bk->w = 58;
        bk->h = h;
        bk->kind = K_BACK;
        bk->label = "退格";
    } else {
        static const char *r0 = "1234567890";
        for (int i = 0; r0[i]; i++, n++) {
            key_t *k = &ks[n];
            memset(k, 0, sizeof(*k));
            k->x = gx + i * step;
            k->y = y0;
            k->w = 42;
            k->h = h;
            k->kind = K_CHAR;
            k->code = r0[i];
        }
        static const char *r1 = "-_=+/:;()@";
        for (int i = 0; r1[i]; i++, n++) {
            key_t *k = &ks[n];
            memset(k, 0, sizeof(*k));
            k->x = gx + i * step;
            k->y = y0 + 50;
            k->w = 42;
            k->h = h;
            k->kind = K_CHAR;
            k->code = r1[i];
        }
        int ry = y0 + 100;
        static const char *r2 = "#%&*!?+";
        for (int i = 0; r2[i]; i++, n++) {
            key_t *k = &ks[n];
            memset(k, 0, sizeof(*k));
            k->x = 48 + i * step;
            k->y = ry;
            k->w = 42;
            k->h = h;
            k->kind = K_CHAR;
            k->code = r2[i];
        }
        key_t *bk = &ks[n++];
        memset(bk, 0, sizeof(*bk));
        bk->x = 374;
        bk->y = ry;
        bk->w = 58;
        bk->h = h;
        bk->kind = K_BACK;
        bk->label = "退格";
    }
    /* bottom row */
    int by = y0 + 150;
    key_t *ly = &ks[n++];
    memset(ly, 0, sizeof(*ly));
    ly->x = 30;
    ly->y = by;
    ly->w = 66;
    ly->h = h;
    ly->kind = K_LAYER;
    ly->label = w.layer == 0 ? "?123" : "ABC";
    key_t *cm = &ks[n++];
    memset(cm, 0, sizeof(*cm));
    cm->x = 102;
    cm->y = by;
    cm->w = 40;
    cm->h = h;
    cm->kind = K_CHAR;
    cm->code = ',';
    key_t *sp = &ks[n++];
    memset(sp, 0, sizeof(*sp));
    sp->x = 148;
    sp->y = by;
    sp->w = 150;
    sp->h = h;
    sp->kind = K_SPACE;
    sp->label = "空格";
    key_t *dt = &ks[n++];
    memset(dt, 0, sizeof(*dt));
    dt->x = 304;
    dt->y = by;
    dt->w = 40;
    dt->h = h;
    dt->kind = K_CHAR;
    dt->code = '.';
    key_t *cn = &ks[n++];
    memset(cn, 0, sizeof(*cn));
    cn->x = 350;
    cn->y = by;
    cn->w = 100;
    cn->h = h;
    cn->kind = K_CONNECT;
    cn->label = (w.manual && w.field == 0) ? "下一步" : "连接";
    cn->accent = true;
    return n;
}

static char *active_buf(int *len)
{
    if (w.manual && w.field == 0) {
        *len = w.ssid_len;
        return w.ssid_in;
    }
    *len = w.pass_len;
    return w.pass;
}

static int active_cap(void)
{
    if (w.manual && w.field == 0) return (int)sizeof(w.ssid_in) - 1;
    return (int)sizeof(w.pass) - 1;
}

static void start_connect(const char *ssid, const char *pass)
{
    char name[33];
    char passb[72];
    snprintf(name, sizeof(name), "%s", ssid ? ssid : "");
    snprintf(passb, sizeof(passb), "%s", pass ? pass : "");
    snprintf(w.sel_ssid, sizeof(w.sel_ssid), "%s", name);
    snprintf(w.pass, sizeof(w.pass), "%s", passb);
    w.pass_len = (int)strlen(w.pass);
    w.connecting = true;
    w.conn_ms = 0;
    w.conn_err[0] = 0;
    w.pressed_key = -1;
    if (!ed_sys.sta_connect || ed_sys.sta_connect(w.sel_ssid, w.pass) != 0) {
        w.connecting = false;
        snprintf(w.conn_err, sizeof(w.conn_err), "连接请求失败，请重试");
    }
    ed_ui_invalidate();
}

static void key_action(const key_t *k)
{
    if (w.connecting) return;
    if (k->kind == K_CHAR) {
        int len = 0;
        char *buf = active_buf(&len);
        if (len < active_cap()) {
            char c = k->code;
            if (w.shift && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
            buf[len++] = c;
            buf[len] = 0;
            if (w.manual && w.field == 0) w.ssid_len = len;
            else w.pass_len = len;
            w.conn_err[0] = 0;
        }
        if (w.shift) w.shift = false;
    } else if (k->kind == K_SHIFT) {
        w.shift = !w.shift;
    } else if (k->kind == K_LAYER) {
        w.layer = w.layer ? 0 : 1;
        w.shift = false;
    } else if (k->kind == K_BACK) {
        int len = 0;
        char *buf = active_buf(&len);
        if (len > 0) {
            buf[--len] = 0;
            if (w.manual && w.field == 0) w.ssid_len = len;
            else w.pass_len = len;
        }
        w.conn_err[0] = 0;
    } else if (k->kind == K_SPACE) {
        int len = 0;
        char *buf = active_buf(&len);
        if (len < active_cap()) {
            buf[len++] = ' ';
            buf[len] = 0;
            if (w.manual && w.field == 0) w.ssid_len = len;
            else w.pass_len = len;
        }
    } else if (k->kind == K_CONNECT) {
        if (w.manual && w.field == 0) {
            if (w.ssid_len == 0) {
                ed_ui_toast("请输入网络名称");
                return;
            }
            w.field = 1;
            w.pass[0] = 0;
            w.pass_len = 0;
            w.layer = 0;
            w.shift = false;
            w.conn_err[0] = 0;
        } else {
            if (w.pass_len == 0) {
                ed_ui_toast("请输入 Wi-Fi 密码");
                return;
            }
            if (w.pass_len < 8) {
                snprintf(w.conn_err, sizeof(w.conn_err), "密码至少需要 8 位");
                ed_ui_invalidate();
                return;
            }
            start_connect(w.sel_ssid, w.pass);
        }
    }
    ed_ui_invalidate();
}

static int key_hit(int x, int y)
{
    key_t ks[48];
    int n = build_keys(ks);
    for (int i = 0; i < n; i++) {
        if (ed_hit(x, y, ks[i].x, ks[i].y, ks[i].w, ks[i].h)) return i;
    }
    return -1;
}

/* ---------------- drawing: overview ---------------- */

static void draw_header(ed_canvas_t *cv, const char *title, const char *right, bool back)
{
    ed_fill_rect(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, W_HDR - ED_CONTENT_Y, ed_rgb(W_CARD));
    ed_fill_rect(cv, 0, W_HDR - 1, ED_SCREEN_W, 1, ed_rgb(W_LINE));
    ed_canvas_reset_clip(cv);
    if (back) ed_icon_draw(cv, "back", 16, ED_CONTENT_Y + 13, 24, ed_rgb(W_TEXT), 255);
    ed_text_draw(cv, back ? 52 : 20, ED_CONTENT_Y + 12, wf20(), ed_rgb(W_TEXT), title);
    if (right) ed_text_draw_right(cv, 460, ED_CONTENT_Y + 16, wf16(), ed_rgb(W_MUTED), right);
    ed_canvas_set_clip(cv, 0, W_HDR, ED_SCREEN_W, ED_CONTENT_BOTTOM - W_HDR);
}

static void draw_overview(ed_canvas_t *cv)
{
    const ed_font_t *t16 = wf16(), *t20 = wf20();
    bool sta = ed_sys.sta_connected && ed_sys.sta_connected();
    const char *ssid = (ed_sys.sta_ssid && ed_sys.sta_ssid()) ? ed_sys.sta_ssid() : "";
    const char *sip = (ed_sys.sta_ip && ed_sys.sta_ip()) ? ed_sys.sta_ip() : "";

    /* primary: home Wi-Fi card */
    int y = W_HDR + 10;
    draw_soft_card(cv, 16, y, 448, 92, 14);
    ed_fill_circle(cv, 50, y + 46, 20, ed_rgb(W_ACCENT_SOFT));
    ed_icon_draw_center(cv, "wifi", 50, y + 46, 22, ed_rgb(W_ACCENT), 255);
    ed_text_draw(cv, 84, y + 14, t16, ed_rgb(W_MUTED), "家庭 Wi-Fi");
    ed_fill_circle(cv, 89, y + 40, 4, ed_rgb(sta ? W_GREEN : 0xB7B1A8));
    char line[96];
    if (sta) snprintf(line, sizeof(line), "已连接 %s", ssid[0] ? ssid : "Wi-Fi");
    else snprintf(line, sizeof(line), "未连接");
    ellipsis_draw(cv, 100, y + 29, t20, ed_rgb(W_TEXT), line, 280);
    char sub[96];
    if (sta) snprintf(sub, sizeof(sub), "%s · 在线书城可用", sip[0] ? sip : "");
    else snprintf(sub, sizeof(sub), "点击选择网络并输入密码连接");
    ellipsis_draw(cv, 84, y + 60, t16, ed_rgb(W_MUTED), sub, 330);
    ed_text_draw_right(cv, 446, y + 35, t16, ed_rgb(W_ACCENT), "配置");

    /* hotspot card */
    y += 92 + 12;
    draw_soft_card(cv, 16, y, 448, 130, 14);
    ed_text_draw(cv, 30, y + 12, t16, ed_rgb(W_MUTED), "设备热点 · 用于文件传输");
    const char *ap_ssid = (ed_sys.wifi_ssid && ed_sys.wifi_ssid()) ? ed_sys.wifi_ssid() : "ESP-Droid";
    const char *ap_ip = (ed_sys.wifi_ip && ed_sys.wifi_ip()) ? ed_sys.wifi_ip() : "192.168.4.1";
    const char *st_txt = w.ap_state == 2 ? "运行中" : (w.ap_state == 1 ? "启动中" : "未启动");
    ed_color_t st_col = w.ap_state == 2 ? ed_rgb(W_GREEN) : (w.ap_state == 1 ? ed_rgb(W_AMBER) : ed_rgb(W_MUTED));
    ed_text_draw_right(cv, 446, y + 12, t16, st_col, st_txt);
    static const char *labels[3] = {"热点名称", "连接密码", "管理地址"};
    char url[64];
    snprintf(url, sizeof(url), "http://%s", ap_ip);
    const char *vals[3] = {ap_ssid, "12345678", url};
    for (int i = 0; i < 3; i++) {
        int ry = y + 42 + i * 26;
        ed_text_draw(cv, 30, ry, t16, ed_rgb(W_MUTED), labels[i]);
        ed_text_draw_right(cv, 446, ry, t16, ed_rgb(W_TEXT), vals[i]);
    }

    /* tips card */
    y += 130 + 12;
    draw_soft_card(cv, 16, y, 448, 104, 14);
    ed_text_draw(cv, 30, y + 12, t16, ed_rgb(W_MUTED), "使用提示");
    ed_text_draw_ellipsis(cv, 30, y + 40, t16, ed_rgb(0x4A4640), "手机连接热点后，浏览器打开管理地址上传 APK", 416);
    ed_text_draw_ellipsis(cv, 30, y + 68, t16, ed_rgb(0x4A4640), "离开本页会自动关闭热点，家庭 Wi-Fi 保持连接", 416);
}

/* ---------------- drawing: Wi-Fi list ---------------- */

static void draw_list(ed_canvas_t *cv)
{
    const ed_font_t *t16 = wf16(), *t20 = wf20();
    clamp_list_scroll();
    bool sta = ed_sys.sta_connected && ed_sys.sta_connected();
    const char *cur_ssid = (ed_sys.sta_ssid && ed_sys.sta_ssid()) ? ed_sys.sta_ssid() : "";

    if (w.scan_state == WS_SCANNING) {
        int dots = (int)((w.elapsed / 300) % 4);
        char msg[48] = "正在扫描附近网络";
        for (int i = 0; i < dots; i++) strncat(msg, ".", sizeof(msg) - strlen(msg) - 1);
        ed_text_draw(cv, 24, W_HDR + 12, t16, ed_rgb(W_MUTED), msg);
        for (int i = 0; i < 4; i++) {
            int y = W_HDR + 44 + i * 68;
            bool shimmer = ((w.elapsed / 180 + i) % 2) == 0;
            ed_fill_round_rect(cv, 16, y, 448, 58, 14, ed_rgb(shimmer ? 0xEFECE6 : 0xEAE6DF));
            ed_fill_circle(cv, 48, y + 29, 16, ed_rgb(shimmer ? 0xE4DFD7 : 0xE0DBD2));
            ed_fill_round_rect(cv, 78, y + 16, 150 + (i % 2) * 40, 10, 5, ed_rgb(shimmer ? 0xE4DFD7 : 0xE0DBD2));
            ed_fill_round_rect(cv, 78, y + 34, 96, 8, 4, ed_rgb(shimmer ? 0xE7E2DA : 0xE2DDD5));
        }
        return;
    }
    if (w.scan_state == WS_ERR) {
        draw_soft_card(cv, 16, W_HDR + 28, 448, 160, 16);
        ed_fill_circle(cv, 240, W_HDR + 78, 22, ed_rgb(0xF5E9E4));
        ed_icon_draw_center(cv, "wifi", 240, W_HDR + 78, 24, ed_rgb(W_RED), 255);
        ed_text_draw_center(cv, 240, W_HDR + 112, t20, ed_rgb(W_TEXT), "扫描失败");
        int rc = ed_ui_scan_result();
        if (rc < 0) {
            char code[64];
            snprintf(code, sizeof(code), "请稍后重试（错误码 0x%X）", -rc);
            ed_text_draw_center(cv, 240, W_HDR + 142, t16, ed_rgb(W_MUTED), code);
        } else {
            ed_text_draw_center(cv, 240, W_HDR + 142, t16, ed_rgb(W_MUTED), "请稍后重试");
        }
        ed_fill_round_rect(cv, 160, W_HDR + 216, 160, 40, 10, ed_rgb(W_ACCENT));
        ed_text_draw_center(cv, 240, W_HDR + 216 + (40 - t16->line_height) / 2, t16, ed_rgb(0xFFFFFF), "重新扫描");
        return;
    }

    int count = 0;
    const ed_wifi_ap_t *aps = ed_ui_scan_aps(&count);
    if (w.scan_state == WS_IDLE || count == 0) {
        if (w.scan_state == WS_DONE && count == 0) {
            ed_text_draw_center(cv, 240, W_HDR + 64, t20, ed_rgb(W_TEXT), "未发现可用网络");
            ed_text_draw_center(cv, 240, W_HDR + 96, t16, ed_rgb(W_MUTED), "可以点击下方手动添加网络");
        }
    }

    int base = W_HDR - w.scroll;
    int list_y = base + 36;
    if (count > 0) {
        int h = count * 64;
        ed_fill_round_rect(cv, 16, list_y, 448, h, 14, ed_rgb(W_CARD));
        ed_stroke_round_rect(cv, 16, list_y, 448, h, 14, 1, ed_rgb(W_LINE), 255);
        for (int i = 0; i < count; i++) {
            const ed_wifi_ap_t *ap = &aps[i];
            int ry = list_y + i * 64;
            if (ry + 64 < W_HDR || ry > ED_CONTENT_BOTTOM) continue;
            bool is_cur = sta && strcmp(ap->ssid, cur_ssid) == 0;
            ed_color_t icon_col = ap->rssi >= -55 ? ed_rgb(0x4A4640)
                                : (ap->rssi >= -70 ? ed_rgb(0x77726A) : ed_rgb(0xA9A399));
            ed_fill_circle(cv, 48, ry + 32, 17, ed_rgb(is_cur ? W_ACCENT_SOFT : 0xF3F1ED));
            ed_icon_draw_center(cv, "wifi", 48, ry + 32, 20, is_cur ? ed_rgb(W_ACCENT) : icon_col, 255);
            ellipsis_draw(cv, 76, ry + 8, t20, ed_rgb(W_TEXT), ap->ssid, 300);
            char sub[64];
            const char *sig = ap->rssi >= -55 ? "信号强" : (ap->rssi >= -70 ? "信号中等" : "信号弱");
            if (is_cur) snprintf(sub, sizeof(sub), "已连接 · %s", sig);
            else if (ap->auth) snprintf(sub, sizeof(sub), "加密网络 · %s", sig);
            else snprintf(sub, sizeof(sub), "开放网络 · %s", sig);
            ed_text_draw(cv, 76, ry + 35, t16, ed_rgb(is_cur ? W_GREEN : W_MUTED), sub);
            if (is_cur) ed_icon_draw(cv, "check", 428, ry + 21, 22, ed_rgb(W_ACCENT), 255);
            else if (ap->auth) ed_icon_draw(cv, "lock", 432, ry + 22, 18, ed_rgb(0xB0AAA0), 255);
            if (i < count - 1) ed_fill_rect(cv, 76, ry + 63, 372, 1, ed_rgb(W_LINE));
        }
    }

    /* manual add */
    int my = base + 36 + count * 64 + 12;
    if (my + 56 > W_HDR - 10 && my < ED_CONTENT_BOTTOM) {
        ed_fill_round_rect(cv, 16, my, 448, 56, 14, ed_rgb(W_CARD));
        ed_stroke_round_rect(cv, 16, my, 448, 56, 14, 1, ed_rgb(W_LINE), 255);
        ed_fill_circle(cv, 48, my + 28, 15, ed_rgb(W_ACCENT_SOFT));
        ed_icon_draw_center(cv, "plus", 48, my + 28, 18, ed_rgb(W_ACCENT), 255);
        ed_text_draw(cv, 76, my + 15, t20, ed_rgb(W_TEXT), "手动添加网络");
        ed_icon_draw(cv, "arrow_right", 432, my + 16, 24, ed_rgb(0xB0AAA0), 255);
    }
}

/* ---------------- drawing: password page ---------------- */

static void draw_input_box(ed_canvas_t *cv, int x, int y, int w_, int h_, const char *text, int len,
                           bool last_field_ssid, const char *placeholder, const char *icon)
{
    const ed_font_t *t20 = wf20();
    ed_fill_round_rect(cv, x, y + 1, w_, h_, 10, ed_rgb(0xE4DFD7));
    ed_fill_round_rect(cv, x, y, w_, h_, 10, ed_rgb(W_CARD));
    ed_stroke_round_rect(cv, x, y, w_, h_, 10, 2, ed_rgb(W_ACCENT), 255);
    int tx = x + 14;
    if (icon) {
        ed_icon_draw_center(cv, icon, x + 24, y + h_ / 2, 20, ed_rgb(W_MUTED), 255);
        tx = x + 42;
    }
    int ty = y + (h_ - t20->line_height) / 2;
    int maxw = w_ - (tx - x) - 16;
    if (len > 0) {
        ed_text_draw_ellipsis(cv, tx, ty, t20, ed_rgb(W_TEXT), text, maxw);
        int tw = ed_text_width(t20, text);
        if (tw > maxw) tw = maxw;
        if ((w.elapsed / 440) % 2 == 0) {
            ed_fill_rect(cv, tx + tw + 2, y + 10, 2, h_ - 20, ed_rgb(W_ACCENT));
        }
    } else {
        if ((w.elapsed / 440) % 2 == 0) {
            ed_fill_rect(cv, tx, y + 10, 2, h_ - 20, ed_rgb(W_ACCENT));
        }
        ed_text_draw(cv, tx + 10, ty, t20, ed_rgb(0xB0AAA0), placeholder);
    }
    (void)last_field_ssid;
}

static void draw_pass(ed_canvas_t *cv)
{
    const ed_font_t *t16 = wf16(), *t20 = wf20();
    bool ssid_field = w.manual && w.field == 0;
    if (ssid_field) {
        ed_text_draw(cv, 30, W_HDR + 10, t16, ed_rgb(W_MUTED), "网络名称（手动输入）");
        draw_input_box(cv, 28, W_HDR + 36, 424, 48, w.ssid_in, w.ssid_len, true, "输入 Wi-Fi 名称", "wifi");
    } else {
        ed_text_draw(cv, 30, W_HDR + 10, t16, ed_rgb(W_MUTED), "连接到");
        ellipsis_draw(cv, 30, W_HDR + 30, t20, ed_rgb(W_TEXT), w.sel_ssid, 360);
        if (!w.manual && w.sel_auth) {
            ed_icon_draw(cv, "lock", 430, W_HDR + 34, 18, ed_rgb(W_MUTED), 255);
        }
        draw_input_box(cv, 28, W_HDR + 66, 424, 46, w.pass, w.pass_len, false, "输入 Wi-Fi 密码", "lock");
    }
    /* hint / status line */
    int hy = W_HDR + 122;
    if (w.connecting) {
        int dots = (int)((w.conn_ms / 280) % 4);
        char line[96] = "正在连接";
        for (int i = 0; i < dots; i++) strncat(line, ".", sizeof(line) - strlen(line) - 1);
        ed_text_draw(cv, 30, hy, t16, ed_rgb(W_ACCENT), line);
    } else if (w.conn_err[0]) {
        ellipsis_draw(cv, 30, hy, t16, ed_rgb(W_RED), w.conn_err, 420);
    } else if (ssid_field) {
        ed_text_draw(cv, 30, hy, t16, ed_rgb(W_MUTED), "输入名称后点击下一步");
    } else {
        ed_text_draw(cv, 30, hy, t16, ed_rgb(W_MUTED), "输入密码后点击连接，至少 8 位");
    }
    ed_fill_rect(cv, 0, W_HDR + 146, ED_SCREEN_W, 1, ed_rgb(W_LINE));
}

static void draw_keyboard(ed_canvas_t *cv)
{
    key_t ks[48];
    int n = build_keys(ks);
    const ed_font_t *t16 = wf16(), *t20 = wf20();
    for (int i = 0; i < n; i++) {
        const key_t *k = &ks[i];
        bool pressed = (w.pressed_key == i);
        int dy = pressed ? 1 : 0;
        ed_color_t bg, fg;
        if (k->accent) {
            bg = ed_rgb(pressed ? 0xC94320 : W_ACCENT);
            fg = ed_rgb(0xFFFFFF);
        } else if (k->kind == K_SHIFT || k->kind == K_LAYER) {
            bg = ed_rgb(pressed ? 0xD7D2C9 : (k->active ? W_ACCENT_SOFT : 0xE8E4DD));
            fg = ed_rgb(k->active ? W_ACCENT : W_TEXT);
        } else {
            bg = ed_rgb(pressed ? 0xE2DDD5 : W_CARD);
            fg = ed_rgb(W_TEXT);
        }
        if (!pressed && !k->accent) {
            ed_fill_round_rect(cv, k->x, k->y + 2, k->w, k->h, 7, ed_rgb(0xDDD8D0));
        }
        ed_fill_round_rect(cv, k->x, k->y + dy, k->w, k->h, 7, bg);
        if (k->kind == K_CHAR) {
            char tmp[2];
            char c = k->code;
            if (w.shift && c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
            tmp[0] = c;
            tmp[1] = 0;
            int tw = ed_text_width(t20, tmp);
            ed_text_draw(cv, k->x + (k->w - tw) / 2, k->y + dy + (k->h - t20->line_height) / 2, t20, fg, tmp);
        } else {
            int tw = ed_text_width(t16, k->label);
            ed_text_draw(cv, k->x + (k->w - tw) / 2, k->y + dy + (k->h - t16->line_height) / 2, t16, fg, k->label);
        }
    }
}

/* ---------------- drawing entry ---------------- */

static void wireless_draw(ed_canvas_t *cv)
{
    ed_fill(cv, ed_rgb(W_BG));
    if (w.page == WP_OVERVIEW) {
        ed_canvas_set_clip(cv, 0, W_HDR, ED_SCREEN_W, ED_CONTENT_BOTTOM - W_HDR);
        draw_overview(cv);
        draw_header(cv, "网络与传输", "Wi-Fi · 文件传输", false);
    } else if (w.page == WP_LIST) {
        ed_canvas_set_clip(cv, 0, W_HDR, ED_SCREEN_W, ED_CONTENT_BOTTOM - W_HDR);
        draw_list(cv);
        draw_header(cv, "选择网络", NULL, true);
        ed_canvas_reset_clip(cv);
        ed_icon_draw(cv, "refresh", 428, ED_CONTENT_Y + 13, 24, ed_rgb(W_ACCENT), 255);
        ed_canvas_set_clip(cv, 0, W_HDR, ED_SCREEN_W, ED_CONTENT_BOTTOM - W_HDR);
    } else {
        ed_canvas_set_clip(cv, 0, W_HDR, ED_SCREEN_W, ED_CONTENT_BOTTOM - W_HDR);
        draw_pass(cv);
        draw_keyboard(cv);
        draw_header(cv, (w.manual && w.field == 0) ? "手动添加网络" : "连接网络", NULL, true);
    }
    if (w.page_anim < 150) {
        int a = (int)((150 - w.page_anim) * 70 / 150);
        ed_canvas_set_clip(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H);
        ed_fill_rect_a(cv, 0, W_HDR, ED_SCREEN_W, ED_CONTENT_BOTTOM - W_HDR, ed_rgb(0x000000), (uint8_t)a);
    }
}

/* ---------------- touch ---------------- */

static void tap_ap_row(const ed_wifi_ap_t *ap)
{
    bool sta = ed_sys.sta_connected && ed_sys.sta_connected();
    const char *cur = (ed_sys.sta_ssid && ed_sys.sta_ssid()) ? ed_sys.sta_ssid() : "";
    if (sta && strcmp(ap->ssid, cur) == 0) {
        ed_ui_toast("已连接到 %s", ap->ssid);
        return;
    }
    if (!ap->auth) {
        open_password_for(ap->ssid, 0, false);
        start_connect(w.sel_ssid, "");
        return;
    }
    open_password_for(ap->ssid, ap->auth, false);
}

static bool wifi_back(void)
{
    if (w.connecting) return true;
    if (w.page == WP_PASS) {
        if (w.manual && w.field == 1) {
            w.field = 0;
            w.layer = 0;
            w.shift = false;
            w.pressed_key = -1;
            w.conn_err[0] = 0;
            ed_ui_invalidate();
            return true;
        }
        w.page = WP_LIST;
        w.page_dir = -1;
        w.page_anim = 0;
        w.conn_err[0] = 0;
        w.pressed_key = -1;
        w.scroll = 0;
        w.vel = 0;
        ed_ui_invalidate();
        return true;
    }
    if (w.page == WP_LIST) {
        if (w.direct) return false;
        go_overview();
        return true;
    }
    return false;
}

static void wireless_touch(int x, int y, int phase)
{
    if (y < W_HDR) {
        if (phase != ED_TOUCH_UP) return;
        if (w.page != WP_OVERVIEW && x < 70) {
            if (!wifi_back()) ed_ui_home();
        } else if (w.page == WP_LIST && x > 405) {
            if (w.scan_state != WS_SCANNING) start_scan();
        }
        return;
    }
    if (w.page == WP_OVERVIEW) {
        if (phase == ED_TOUCH_UP) {
            int wy = W_HDR + 10;
            if (ed_hit(x, y, 16, wy, 448, 92)) {
                go_list();
            } else if (ed_hit(x, y, 16, wy + 104, 448, 130) && w.ap_state != 2) {
                try_start_ap();
                ed_ui_invalidate();
            }
        }
        return;
    }
    if (w.page == WP_PASS) {
        if (w.connecting) return;
        if (phase == ED_TOUCH_DOWN) {
            w.pressed_key = key_hit(x, y);
            ed_ui_invalidate();
        } else if (phase == ED_TOUCH_MOVE) {
            int k = key_hit(x, y);
            if (k != w.pressed_key) {
                w.pressed_key = k;
                ed_ui_invalidate();
            }
        } else if (phase == ED_TOUCH_UP) {
            int pk = w.pressed_key;
            w.pressed_key = -1;
            int k = key_hit(x, y);
            if (pk >= 0 && k == pk) {
                key_t ks[48];
                build_keys(ks);
                key_action(&ks[pk]);
            }
            ed_ui_invalidate();
        }
        return;
    }
    /* list page scroll + taps */
    if (phase == ED_TOUCH_DOWN) {
        w.down_x = x;
        w.down_y = y;
        w.down_scroll = w.scroll;
        w.moved = false;
        w.dragging = true;
        w.vel = 0;
        w.vel_acc = 0;
    } else if (phase == ED_TOUCH_MOVE) {
        if (!w.dragging) return;
        int dy = y - w.down_y;
        if (abs(dy) > 8) w.moved = true;
        if (w.moved) {
            int prev = w.scroll;
            int ns = w.down_scroll - dy;
            if (ns < 0) ns = 0;
            if (ns > w.max_scroll) ns = w.max_scroll;
            w.scroll = ns;
            w.vel = ns - prev;
            if (w.vel > 28) w.vel = 28;
            if (w.vel < -28) w.vel = -28;
            if (w.scroll != prev) ed_ui_invalidate();
        }
    } else if (phase == ED_TOUCH_UP) {
        w.dragging = false;
        if (w.moved || abs(x - w.down_x) > 12) {
            w.vel_acc = 0;
            if (!w.moved) w.vel = 0;
            return;
        }
        w.vel = 0;
        if (w.scan_state == WS_SCANNING) return;
        int local = (y - W_HDR) + w.scroll;
        if (w.scan_state == WS_ERR) {
            if (ed_hit(x, y, 160, W_HDR + 216 - w.scroll, 160, 40)) start_scan();
            return;
        }
        int count = 0;
        const ed_wifi_ap_t *aps = ed_ui_scan_aps(&count);
        if (local >= 36 && local < 36 + count * 64) {
            int idx = (local - 36) / 64;
            if (idx >= 0 && idx < count) {
                tap_ap_row(&aps[idx]);
                return;
            }
        }
        int my = 36 + count * 64 + 12;
        if (local >= my && local < my + 56) {
            open_password_for(NULL, 1, true);
        }
    }
}

static void wireless_enter(const ed_app_t *app, const char *arg)
{
    (void)app;
    bool direct = arg && strcmp(arg, "wifi") == 0;
    w.direct = direct;
    w.page = direct ? WP_LIST : WP_OVERVIEW;
    w.page_dir = 1;
    w.page_anim = 150;
    w.anim_acc = 0;
    w.elapsed = 0;
    w.ap_state = 0;
    w.ap_elapsed = 0;
    w.scan_state = WS_IDLE;
    w.scroll = 0;
    w.max_scroll = 0;
    w.dragging = false;
    w.moved = false;
    w.vel = 0;
    w.vel_acc = 0;
    w.manual = false;
    w.field = 1;
    w.sel_ssid[0] = 0;
    w.sel_auth = 0;
    w.ssid_in[0] = 0;
    w.ssid_len = 0;
    w.pass[0] = 0;
    w.pass_len = 0;
    w.layer = 0;
    w.shift = false;
    w.pressed_key = -1;
    w.connecting = false;
    w.conn_ms = 0;
    w.conn_err[0] = 0;
    try_start_ap();
    if (w.page == WP_LIST) start_scan();
    ed_ui_invalidate();
}

static void wireless_exit(void)
{
    if (ed_sys.wifi_stop) ed_sys.wifi_stop();
    w.ap_state = 0;
    w.connecting = false;
    w.pressed_key = -1;
}

static void wireless_tick(uint32_t dt)
{
    bool anim = false;
    w.elapsed += dt;
    if (w.page_anim < 150) {
        w.page_anim += dt;
        if (w.page_anim > 150) w.page_anim = 150;
        anim = true;
    }
    if (w.page == WP_OVERVIEW) {
        if (w.ap_state == 1) {
            w.ap_elapsed += dt;
            bool active = ed_sys.wifi_active && ed_sys.wifi_active();
            if (active) w.ap_state = 2;
            else if (w.ap_elapsed > 8000) w.ap_state = 3;
            anim = true;
        } else if (w.ap_state == 2 && ed_sys.wifi_active && !ed_sys.wifi_active()) {
            w.ap_state = 3;
            anim = true;
        }
    }
    if (w.page == WP_LIST) {
        if (w.scan_state == WS_SCANNING) anim = true;
        if (!w.dragging && w.vel != 0) {
            w.vel_acc += (int)dt;
            while (w.vel_acc >= 16) {
                w.vel_acc -= 16;
                int prev = w.scroll;
                w.scroll += w.vel;
                if (w.scroll < 0) {
                    w.scroll = 0;
                    w.vel = 0;
                } else if (w.scroll > w.max_scroll) {
                    w.scroll = w.max_scroll;
                    w.vel = 0;
                }
                w.vel = w.vel * 86 / 100;
                if (abs(w.vel) < 1) w.vel = 0;
                if (w.scroll != prev) anim = true;
            }
        }
    }
    if (w.page == WP_PASS) {
        anim = true;
        if (w.connecting) {
            w.conn_ms += dt;
            bool ok = ed_sys.sta_connected && ed_sys.sta_connected();
            const char *cs = (ed_sys.sta_ssid && ed_sys.sta_ssid()) ? ed_sys.sta_ssid() : "";
            if (ok && strcmp(cs, w.sel_ssid) == 0) {
                w.connecting = false;
                ed_ui_toast("已连接到 %s", w.sel_ssid);
                go_list();
                return;
            }
            if (w.conn_ms > 12000) {
                w.connecting = false;
                snprintf(w.conn_err, sizeof(w.conn_err), "连接超时，请检查密码后重试");
            }
        }
    }
    if (anim) {
        w.anim_acc += dt;
        if (w.anim_acc >= 70) {
            w.anim_acc = 0;
            ed_ui_invalidate();
        }
    }
}

const ed_app_ui_t ed_ui_wireless = {
    .id = "wireless",
    .enter = wireless_enter,
    .exit = wireless_exit,
    .draw = wireless_draw,
    .touch = wireless_touch,
    .tick = wireless_tick,
    .back = wifi_back,
};
