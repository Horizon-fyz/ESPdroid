/* 应用管理 — APK 安装 / 兼容层状态 / 应用详情 */
#include "ed_ui.h"

#include "ed_apk.h"
#include "ed_apps.h"
#include "ed_sys.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#ifdef ESP_PLATFORM
#include "esp_attr.h"
#include "esp_heap_caps.h"
#endif
#ifndef EXT_RAM_BSS_ATTR
#define EXT_RAM_BSS_ATTR
#endif

#define M_HEADER_BOTTOM 90
#define M_BG 0xF4F2EE
#define M_TEXT 0x1C1B19
#define M_MUTED 0x78736C
#define M_CARD 0xFFFFFF
#define M_ACCENT 0xE8502A
#define M_LINE 0xE8E4DD
#define M_FILE_MAX 16

typedef struct {
    int page; /* 0 list, 1 detail */
    char sel_pkg[96];
    int scroll, max_scroll;
    int down_x, down_y, down_scroll;
    bool moved, dragging;
    int file_count;
    char files[M_FILE_MAX][96];
    int file_sizes[M_FILE_MAX];
    int gen;
    uint8_t *icon_buf;
} mgr_state_t;

static EXT_RAM_BSS_ATTR mgr_state_t m;

static uint8_t *mgr_icon_ensure(void)
{
    if (!m.icon_buf) {
#ifdef ESP_PLATFORM
        m.icon_buf = (uint8_t *)heap_caps_malloc(ED_ICON_BYTES, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
        m.icon_buf = (uint8_t *)malloc(ED_ICON_BYTES);
#endif
    }
    return m.icon_buf;
}

static void manager_exit(void)
{
    if (m.icon_buf) {
#ifdef ESP_PLATFORM
        heap_caps_free(m.icon_buf);
#else
        free(m.icon_buf);
#endif
        m.icon_buf = NULL;
    }
}

static const ed_font_t *mf16(void) { return ed_font_get(16); }
static const ed_font_t *mf20(void) { return ed_font_get(20); }
static const ed_font_t *mf24(void) { return ed_font_get(24); }

static void scan_files(void)
{
    m.file_count = 0;
    if (!ed_sys.upload_dir[0]) return;
    DIR *d = opendir(ed_sys.upload_dir);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && m.file_count < M_FILE_MAX) {
        size_t len = strlen(de->d_name);
        if (len < 5 || strcasecmp(de->d_name + len - 4, ".apk") != 0) continue;
        snprintf(m.files[m.file_count], sizeof(m.files[0]), "%s", de->d_name);
        char path[256];
        ed_path_join(path, sizeof(path), ed_sys.upload_dir, de->d_name);
        struct stat st;
        m.file_sizes[m.file_count] = (stat(path, &st) == 0) ? (int)st.st_size : 0;
        m.file_count++;
    }
    closedir(d);
}

static void fmt_size(int bytes, char *out, int outsz)
{
    if (bytes >= 1024 * 1024) snprintf(out, outsz, "%.1f MB", bytes / (1024.0 * 1024.0));
    else if (bytes >= 1024) snprintf(out, outsz, "%.1f KB", bytes / 1024.0);
    else snprintf(out, outsz, "%d B", bytes);
}

static int list_content_height(void)
{
    int h = 142;
    int apps = ed_apps_count();
    h += apps * 84 + 8;
    h += 12 + 34;
    if (m.file_count == 0) h += 56;
    else h += m.file_count * 70 + 8;
    h += 54 + 16;
    return h;
}

static int detail_content_height(void)
{
    return 10 + 168 + 12 + 34 + 11 * 40 + 20 + 48 + 24;
}

static void clamp_scroll(void)
{
    int content = (m.page == 0) ? list_content_height() : detail_content_height();
    int max = content - (ED_CONTENT_BOTTOM - M_HEADER_BOTTOM);
    if (max < 0) max = 0;
    m.max_scroll = max;
    if (m.scroll > max) m.scroll = max;
    if (m.scroll < 0) m.scroll = 0;
}

static void draw_badge(ed_canvas_t *cv, int rx, int y, const ed_app_t *a)
{
    const ed_font_t *f = mf16();
    const char *txt = a->compat ? "Android 兼容" : "暂未适配";
    ed_color_t fg = a->compat ? ed_rgb(M_ACCENT) : ed_rgb(0x8A8A94);
    ed_color_t bg = a->compat ? ed_rgb(0xFFEDE6) : ed_rgb(0xEFEFF2);
    int w = ed_text_width(f, txt) + 20;
    ed_fill_round_rect(cv, rx - w, y, w, 26, 13, bg);
    ed_text_draw(cv, rx - w + 10, y + (26 - f->line_height) / 2, f, fg, txt);
}

static void draw_header(ed_canvas_t *cv)
{
    ed_fill_rect(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, M_HEADER_BOTTOM - ED_CONTENT_Y, ed_rgb(M_CARD));
    ed_fill_rect(cv, 0, M_HEADER_BOTTOM - 1, ED_SCREEN_W, 1, ed_rgb(M_LINE));
    if (m.page == 0) {
        ed_text_draw(cv, 20, ED_CONTENT_Y + 8, mf24(), ed_rgb(M_TEXT), "应用管理");
        ed_text_draw_right(cv, 460, ED_CONTENT_Y + 34, mf16(), ed_rgb(M_MUTED), "Android 兼容层");
    } else {
        ed_icon_draw(cv, "back", 16, ED_CONTENT_Y + 17, 24, ed_rgb(M_TEXT), 255);
        ed_text_draw(cv, 52, ED_CONTENT_Y + 14, mf20(), ed_rgb(M_TEXT), "应用详情");
    }
}

static void draw_list(ed_canvas_t *cv)
{
    const ed_font_t *t16 = mf16(), *t20 = mf20();
    int base = M_HEADER_BOTTOM - m.scroll;
    /* compat engine card */
    int y = base + 10;
    ed_fill_round_rect(cv, 16, y, 448, 110, 16, ed_rgb(M_CARD));
    ed_fill_round_rect(cv, 32, y + 16, 40, 40, 12, ed_rgb(0xFFEDE6));
    ed_icon_draw_center(cv, "info", 52, y + 36, 24, ed_rgb(M_ACCENT), 255);
    ed_text_draw(cv, 84, y + 22, t20, ed_rgb(M_TEXT), "Android 兼容引擎");
    int apps = ed_apps_count();
    int compatible = 0;
    for (int i = 0; i < apps; i++) {
        const ed_app_t *a = ed_apps_get(i);
        if (a && a->compat) compatible++;
    }
    char line[128];
    snprintf(line, sizeof(line), "已解析 %d 个应用，%d 个具备兼容执行器。", apps, compatible);
    ed_text_draw_ellipsis(cv, 32, y + 62, t16, ed_rgb(0x5A5A64), line, 416);
    ed_text_draw_ellipsis(cv, 32, y + 86, t16, ed_rgb(M_MUTED), "已适配：番茄免费小说（com.dragon.read）", 416);

    /* installed apps */
    y = base + 134;
    ed_text_draw(cv, 20, y, t20, ed_rgb(M_TEXT), "已安装应用");
    char cnt[32];
    snprintf(cnt, sizeof(cnt), "%d 个", apps);
    ed_text_draw_right(cv, 460, y + 4, t16, ed_rgb(M_MUTED), cnt);
    y += 36;
    for (int i = 0; i < apps; i++) {
        const ed_app_t *a = ed_apps_get(i);
        if (!a) continue;
        ed_fill_round_rect(cv, 16, y, 448, 76, 16, ed_rgb(M_CARD));
        uint8_t *ib = a->has_icon ? mgr_icon_ensure() : NULL;
        if (ib && ed_apps_load_icon(a->package, ib)) {
            ed_appicon_draw_raw(cv, ib, 28, y + 12, 52);
        } else {
            ed_appicon_draw(cv, a->executor[0] && strcmp(a->executor, "fanqie") == 0 ? "tomato" : "apk",
                            28, y + 12, 52);
        }
        ed_text_draw_ellipsis(cv, 92, y + 10, t20, ed_rgb(M_TEXT), a->label, 230);
        ed_text_draw_ellipsis(cv, 92, y + 40, t16, ed_rgb(M_MUTED), a->package, 230);
        draw_badge(cv, 440, y + 25, a);
        ed_icon_draw(cv, "arrow_right", 450, y + 26, 24, ed_rgb(0xC8C8CE), 255);
        y += 84;
    }
    /* apk files */
    y = base + 134 + 36 + apps * 84 + 8;
    ed_text_draw(cv, 20, y, t20, ed_rgb(M_TEXT), "APK 文件");
    snprintf(cnt, sizeof(cnt), "upload 目录 %d 个", m.file_count);
    ed_text_draw_right(cv, 460, y + 4, t16, ed_rgb(M_MUTED), cnt);
    y += 36;
    if (m.file_count == 0) {
        ed_fill_round_rect(cv, 16, y, 448, 48, 14, ed_rgb(0xECEEF3));
        ed_text_draw_center(cv, 240, y + 12, t16, ed_rgb(0x8A8A94), "暂无 APK 文件，请通过『无线传输』上传");
        y += 56;
    } else {
        for (int i = 0; i < m.file_count; i++) {
            ed_fill_round_rect(cv, 16, y, 448, 62, 14, ed_rgb(M_CARD));
            ed_appicon_draw(cv, "apk", 26, y + 11, 40);
            ed_text_draw_ellipsis(cv, 78, y + 8, t16, ed_rgb(M_TEXT), m.files[i], 270);
            char sz[24];
            fmt_size(m.file_sizes[i], sz, sizeof(sz));
            ed_text_draw(cv, 78, y + 32, t16, ed_rgb(M_MUTED), sz);
            ed_fill_round_rect(cv, 380, y + 14, 74, 34, 17, ed_rgb(M_ACCENT));
            ed_text_draw_center(cv, 417, y + 14 + (34 - t16->line_height) / 2, t16, ed_rgb(0xFFFFFF), "安装");
            y += 70;
        }
        y += 8;
    }
    ed_text_draw_center(cv, 240, y + 10, t16, ed_rgb(M_MUTED), "上传入口：无线传输 > 浏览器打开 192.168.4.1");
}

static void draw_detail(ed_canvas_t *cv)
{
    const ed_app_t *a = ed_apps_find(m.sel_pkg);
    const ed_font_t *t16 = mf16(), *t20 = mf20(), *t24 = mf24();
    if (!a) {
        ed_text_draw_center(cv, 240, 220, t20, ed_rgb(M_MUTED), "应用不存在或已卸载");
        return;
    }
    int base = M_HEADER_BOTTOM - m.scroll;
    int y = base + 10;
    ed_fill_round_rect(cv, 16, y, 448, 168, 20, ed_rgb(M_CARD));
    uint8_t *ib = a->has_icon ? mgr_icon_ensure() : NULL;
    if (ib && ed_apps_load_icon(a->package, ib)) {
        ed_appicon_draw_raw(cv, ib, 36, y + 26, 76);
    } else {
        ed_appicon_draw(cv, a->executor[0] && strcmp(a->executor, "fanqie") == 0 ? "tomato" : "apk",
                        36, y + 26, 76);
    }
    ed_text_draw_ellipsis(cv, 132, y + 26, t24, ed_rgb(M_TEXT), a->label, 300);
    ed_text_draw_ellipsis(cv, 132, y + 62, t16, ed_rgb(M_MUTED), a->package, 300);
    char ver[80];
    snprintf(ver, sizeof(ver), "版本 %s", a->version);
    ed_text_draw_ellipsis(cv, 132, y + 88, t16, ed_rgb(0x5A5A64), ver, 300);
    draw_badge(cv, 456, y + 122, a);
    if (a->source[0] && strcmp(a->source, "seed") == 0) {
        ed_text_draw(cv, 132, y + 126, t16, ed_rgb(M_MUTED), "预置兼容包");
    } else {
        ed_text_draw(cv, 132, y + 126, t16, ed_rgb(M_MUTED), "来自 APK 解析安装");
    }

    y += 168 + 12;
    int rows = 11;
    ed_fill_round_rect(cv, 16, y, 448, 34 + rows * 40, 20, ed_rgb(M_CARD));
    int ry = y + 12;
    ed_text_draw(cv, 32, ry, t20, ed_rgb(M_TEXT), "应用信息");
    ry += 36;
    char abi_txt[64];
    snprintf(abi_txt, sizeof(abi_txt), "%.20s", a->abi[0] ? a->abi : "未知");
    char vc[32];
    snprintf(vc, sizeof(vc), "%s%s%d", a->version, a->version_code ? " · " : "", a->version_code);
    char sdk[48];
    snprintf(sdk, sizeof(sdk), "%d / %d", a->min_sdk, a->target_sdk);
    char pc[48];
    snprintf(pc, sizeof(pc), "%d 项 / %d 个", a->perm_count, a->activity_count);
    char sz[32];
    fmt_size(a->apk_size, sz, sizeof(sz));
    const char *keys[11] = {"兼容执行器", "安装来源", "版本", "APK 大小", "最低 / 目标 SDK",
                            "权限 / Activity", "入口 Activity", "原生 ABI", "DEX 字节码", "软件包", "兼容状态"};
    const char *vals[11] = {ed_apps_executor_name(a->executor),
                            strcmp(a->source, "apk") == 0 ? "APK 解析安装" : "系统预置",
                            vc, sz, sdk, pc,
                            a->main_activity[0] ? a->main_activity : "未检测到",
                            abi_txt, a->dex_present ? "包含 classes.dex" : "未检测到",
                            a->package, a->compat ? "可运行（等效执行器）" : "仅解析，暂不可执行"};
    for (int i = 0; i < rows; i++) {
        if (i > 0) ed_fill_rect(cv, 32, ry, 416, 1, ed_rgb(M_LINE));
        ed_text_draw(cv, 32, ry + 9, t16, ed_rgb(M_MUTED), keys[i]);
        ed_text_draw_ellipsis(cv, 176, ry + 9, t16, ed_rgb(M_TEXT), vals[i], 260);
        ry += 40;
    }
    y += 34 + rows * 40 + 20;
    /* action buttons */
    bool seed = strcmp(a->source, "seed") == 0;
    ed_fill_round_rect(cv, 16, y, 214, 48, 24, ed_rgb(M_ACCENT));
    ed_text_draw_center(cv, 123, y + (48 - t20->line_height) / 2, t20, ed_rgb(0xFFFFFF), "打开应用");
    ed_fill_round_rect(cv, 250, y, 214, 48, 24, ed_rgb(M_CARD));
    ed_stroke_round_rect(cv, 250, y, 214, 48, 24, 2, ed_rgb(0xE5484D), 255);
    ed_text_draw_center(cv, 357, y + (48 - t20->line_height) / 2, t20, ed_rgb(0xE5484D), seed ? "重置应用" : "卸载应用");
    /* note */
    y += 48 + 14;
    const char *note = a->compat
        ? "兼容说明：该 APK 已完成清单/资源解析，并由内置等效执行器提供阅读体验。"
        : "兼容说明：APK 已解析并安装，当前系统尚未提供该应用的执行器。";
    ed_fill_round_rect(cv, 16, y, 448, 52, 14, ed_rgb(0xECEEF3));
    ed_text_draw_ellipsis(cv, 32, y + 14, t16, ed_rgb(0x6A6A74), note, 416);
}

static void manager_draw(ed_canvas_t *cv)
{
    ed_fill(cv, ed_rgb(M_BG));
    clamp_scroll();
    ed_canvas_set_clip(cv, 0, M_HEADER_BOTTOM, ED_SCREEN_W, ED_CONTENT_BOTTOM - M_HEADER_BOTTOM);
    if (m.page == 0) draw_list(cv);
    else draw_detail(cv);
    ed_canvas_set_clip(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H);
    draw_header(cv);
}

static void open_connected_app(const ed_app_t *a)
{
    if (!a) return;
    const char *ui = (a->executor[0] && strcmp(a->executor, "fanqie") == 0) ? "fanqie" : "unsupported";
    ed_ui_launch(ui, a, NULL);
}

static void manager_touch(int x, int y, int phase)
{
    if (y < M_HEADER_BOTTOM) {
        if (phase == ED_TOUCH_UP && m.page == 1 && x < 70) {
            m.page = 0;
            m.scroll = 0;
            clamp_scroll();
            ed_ui_invalidate();
        }
        return;
    }
    if (phase == ED_TOUCH_DOWN) {
        m.down_x = x;
        m.down_y = y;
        m.down_scroll = m.scroll;
        m.moved = false;
        m.dragging = true;
    } else if (phase == ED_TOUCH_MOVE) {
        if (!m.dragging) return;
        int dy = y - m.down_y;
        if (abs(dy) > 8) m.moved = true;
        if (m.moved) {
            int ns = m.down_scroll - dy;
            if (ns < 0) ns = 0;
            if (ns > m.max_scroll) ns = m.max_scroll;
            if (ns != m.scroll) {
                m.scroll = ns;
                ed_ui_invalidate();
            }
        }
    } else if (phase == ED_TOUCH_UP) {
        m.dragging = false;
        if (m.moved || abs(x - m.down_x) > 12) return;
        int local = (y - M_HEADER_BOTTOM) + m.scroll;
        if (m.page == 0) {
            int apps = ed_apps_count();
            int row_start = 134 + 36;
            if (local >= row_start && local < row_start + apps * 84) {
                int idx = (local - row_start) / 84;
                const ed_app_t *a = ed_apps_get(idx);
                if (a) {
                    snprintf(m.sel_pkg, sizeof(m.sel_pkg), "%s", a->package);
                    m.page = 1;
                    m.scroll = 0;
                    clamp_scroll();
                    ed_ui_invalidate();
                }
                return;
            }
            int file_start = row_start + apps * 84 + 8 + 34;
            if (m.file_count > 0 && local >= file_start && local < file_start + m.file_count * 70) {
                int idx = (local - file_start) / 70;
                if (idx >= 0 && idx < m.file_count) {
                    ed_ui_request_install(m.files[idx]);
                }
            }
        } else {
            int y0 = 10 + 168 + 12;
            int rows = 11;
            int btn_y = y0 + 34 + rows * 40 + 20;
            if (local >= btn_y && local < btn_y + 48) {
                const ed_app_t *a = ed_apps_find(m.sel_pkg);
                if (!a) return;
                if (x >= 16 && x < 230) {
                    ed_app_t copy = *a;
                    open_connected_app(&copy);
                } else if (x >= 250 && x < 464) {
                    char pkg[96];
                    snprintf(pkg, sizeof(pkg), "%s", a->package);
                    bool is_seed = strcmp(a->source, "seed") == 0;
                    ed_apps_uninstall(pkg);
                    ed_apps_refresh();
                    ed_ui_launcher_refresh();
                    scan_files();
                    m.gen = ed_apps_generation();
                    ed_ui_toast(is_seed ? "已重置为预置兼容版" : "已卸载应用");
                    m.page = 0;
                    m.scroll = 0;
                    clamp_scroll();
                    ed_ui_invalidate();
                }
            }
        }
    }
}

static void manager_enter(const ed_app_t *app, const char *arg)
{
    (void)app;
    (void)arg;
    ed_apps_refresh();
    scan_files();
    m.page = 0;
    m.scroll = 0;
    m.dragging = false;
    m.gen = ed_apps_generation();
    clamp_scroll();
    ed_ui_invalidate();
}

static void manager_tick(uint32_t dt)
{
    (void)dt;
    if (m.gen != ed_apps_generation()) {
        scan_files();
        m.gen = ed_apps_generation();
        clamp_scroll();
        ed_ui_invalidate();
    }
}

static bool manager_back(void)
{
    if (m.page == 1) {
        m.page = 0;
        m.scroll = 0;
        ed_ui_invalidate();
        return true;
    }
    return false;
}

const ed_app_ui_t ed_ui_manager = {
    .id = "manager",
    .enter = manager_enter,
    .exit = manager_exit,
    .draw = manager_draw,
    .touch = manager_touch,
    .tick = manager_tick,
    .back = manager_back,
};
