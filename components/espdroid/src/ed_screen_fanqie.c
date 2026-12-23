/* 番茄免费小说 — 兼容执行器（com.dragon.read，番茄阅读引擎）
   在线书城通过 ESP32-S31 Wi-Fi 搜索小说、加载目录并在线阅读；书架仅保存在线收藏。 */
#include "ed_ui.h"

#include "ed_apps.h"
#include "ed_online.h"
#include "ed_pinyin.h"
#include "ed_sys.h"
#include "ed_txtbook.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

#ifndef ESP_PLATFORM
#ifndef ED_NO_PSRAM
#define ED_NO_PSRAM 1
#endif
#endif

#define FQ_COLOR 0xE8502A
#define FQ_COLOR_DARK 0xB83A1A
#define FQ_COLOR_LIGHT 0xFF8A68
#define FQ_BG 0xF4F2EE
#define FQ_TEXT 0x1C1B19
#define FQ_MUTED 0x78736C
#define FQ_CARD 0xFFFFFF
#define FQ_LINE 0xE8E4DD
#define FQ_SOFT 0xFBE9E2
#define FQ_TRACK 0xECE8E1

#define FQ_HEADER_BOTTOM 84
#define FQ_TABBAR_Y 386
#define FQ_PAGE_MS 200
#define FQ_SHEET_H 244

enum { FQ_HOME = 0, FQ_DETAIL, FQ_READER, FQ_CATALOG, FQ_SEARCH };
enum { TAB_SHELF = 0, TAB_STORE, TAB_MINE };
enum { SEARCH_IDLE = 0, SEARCH_LOADING, SEARCH_DONE, SEARCH_ERROR };

static const char *const HOT_KEYWORDS[] = {
    "十日终焉", "斗破苍穹", "凡人修仙传", "诡秘之主", "庆余年",
    "大奉打更人", "遮天", "完美世界", "宿命之环", "剑来",
};
#define HOT_COUNT ((int)(sizeof(HOT_KEYWORDS) / sizeof(HOT_KEYWORDS[0])))

typedef struct {
    uint32_t off;
    uint16_t len;
    uint16_t indent;
} fq_line_t;

typedef struct {
    int page;
    int tab;
    bool online;
    char book_id[24];
    char local_file[128];
    uint32_t shelf_scan_ms;
    int chapter;
    int page_in_ch;
    bool menu_open;
    int font_px;
    int theme;
    int light_theme;
    int brightness;
    bool sheet_open;
    int sheet_p;
    bool sheet_drag;
    bool layout_dirty;
    bool catalog_from_reader;
    int scroll;
    int max_scroll;
    bool dragging;
    int down_x, down_y, last_y;
    int down_scroll;
    bool moved;
    int pressed;
    fq_line_t *lines;
    int line_count, line_cap;
    int lines_per_page;
    int layout_chapter, layout_font;
    bool layout_online;
    char layout_id[128];
    const char *cur_text;
    int cur_text_len;
    const char *cur_title;
    int cur_title_len;
    int reader_top, reader_bottom;
    time_t enter_time;
    bool in_reader_timing;
    time_t reader_start;
    /* reader swipe tracking */
    int tx, ty, tdx, tdy;
    /* online search / loading states */
    int search_state;
    char query[48];
    bool search_kb_open;
    char py[12];
    int cand_page;
    int kb_layer;
    bool cat_loading;
    bool reader_loading;
    char reader_error[200];
    /* motion */
    uint32_t anim_ms;
    int tab_anim;      /* tenths, 0..20 */
    int scroll_vel;
    int vel_acc;
    int menu_p;        /* 0..100 menu reveal */
    int page_slide;    /* -1, 0, +1 */
    uint32_t page_ms;
    uint16_t *page_snap;
    uint16_t *last_fb;
    int next_x, next_y, next_w, next_h;
} fq_state_t;

static fq_state_t s;

static void clamp_scroll(void);
static void fanqie_tick(uint32_t dt);
static void stop_inertia(void)
{
    s.scroll_vel = 0;
    s.vel_acc = 0;
}

static void slide_page(int dir)
{
    s.page_slide = dir;
    s.page_ms = 0;
}

static const ed_font_t *f16(void) { return ed_font_get(16); }
static const ed_font_t *f20(void) { return ed_font_get(20); }
static const ed_font_t *f24(void) { return ed_font_get(24); }

/* ---------------- theme ---------------- */

static const char *const THEME_NAMES[4] = {"原色", "护眼", "夜间", "羊皮纸"};

static uint32_t theme_swatch(int i)
{
    switch (i) {
    case 1: return 0xE3ECDD;
    case 2: return 0x121315;
    case 3: return 0xEFE1CB;
    default: return 0xF8F3E7;
    }
}

static void theme_colors(ed_color_t *bg, ed_color_t *fg, ed_color_t *muted)
{
    switch (s.theme) {
    case 2:
        *bg = ed_rgb(0x121315);
        *fg = ed_rgb(0xBFBEB9);
        *muted = ed_rgb(0x73726D);
        break;
    case 1:
        *bg = ed_rgb(0xE3ECDD);
        *fg = ed_rgb(0x2B3A2A);
        *muted = ed_rgb(0x71806B);
        break;
    case 3:
        *bg = ed_rgb(0xEFE1CB);
        *fg = ed_rgb(0x3B3021);
        *muted = ed_rgb(0x8B7A62);
        break;
    default:
        *bg = ed_rgb(0xF8F3E7);
        *fg = ed_rgb(0x27231E);
        *muted = ed_rgb(0x8E877C);
        break;
    }
}

static void theme_sheet_colors(ed_color_t *card, ed_color_t *text, ed_color_t *muted, ed_color_t *line)
{
    if (s.theme == 2) {
        *card = ed_rgb(0x1E1F22);
        *text = ed_rgb(0xE6E5E0);
        *muted = ed_rgb(0x8E8D88);
        *line = ed_rgb(0x2C2D31);
    } else {
        *card = ed_rgb(0xFFFFFF);
        *text = ed_rgb(0x27231E);
        *muted = ed_rgb(0x8E877C);
        *line = ed_rgb(0xECE7DD);
    }
}

/* ---------------- progress helpers ---------------- */

static bool online_has_progress(const ed_online_book_t *b)
{
    return b && b->last_chapter >= 0;
}

static uint32_t local_hash(const char *fn)
{
    uint32_t h = 2166136261u;
    for (const unsigned char *p = (const unsigned char *)(fn ? fn : ""); *p; p++) {
        h ^= *p;
        h *= 16777619u;
    }
    return h;
}

static bool local_has_progress(const char *fn)
{
    if (!fn || !fn[0]) return false;
    char k[32];
    snprintf(k, sizeof(k), "lt_ch_%08x", (unsigned)local_hash(fn));
    return ed_prefs_get_int(k, -1) >= 0;
}

static int local_saved_chapter(const char *fn)
{
    char k[32];
    snprintf(k, sizeof(k), "lt_ch_%08x", (unsigned)local_hash(fn));
    int ch = ed_prefs_get_int(k, 0);
    return ch < 0 ? 0 : ch;
}

static int local_saved_page(const char *fn)
{
    char k[32];
    snprintf(k, sizeof(k), "lt_pg_%08x", (unsigned)local_hash(fn));
    int pg = ed_prefs_get_int(k, 0);
    return pg < 0 ? 0 : pg;
}

static void save_progress(void)
{
    if (s.online) {
        if (!s.book_id[0]) return;
        ed_online_shelf_set_progress(s.book_id, s.chapter, s.page_in_ch < 0 ? 0 : s.page_in_ch);
        char ref[40];
        snprintf(ref, sizeof(ref), "o:%s", s.book_id);
        ed_prefs_set("fq_last_id", ref);
    } else if (s.local_file[0]) {
        uint32_t h = local_hash(s.local_file);
        char k[32];
        snprintf(k, sizeof(k), "lt_ch_%08x", (unsigned)h);
        ed_prefs_set_int(k, s.chapter);
        snprintf(k, sizeof(k), "lt_pg_%08x", (unsigned)h);
        ed_prefs_set_int(k, s.page_in_ch < 0 ? 0 : s.page_in_ch);
    }
}

/* Resolve the "continue reading" reference. Returns true when an online book matches. */
static bool last_ref(char *id_out, int *ch_out, int *pg_out)
{
    const char *ref = ed_prefs_get("fq_last_id", "");
    if (ref[0] != 'o' || ref[1] != ':') return false;
    snprintf(id_out, 24, "%s", ref + 2);
    int idx = ed_online_shelf_find(id_out);
    if (idx < 0) return false;
    const ed_online_book_t *b = ed_online_shelf_get(idx);
    *ch_out = (b && b->last_chapter >= 0) ? b->last_chapter : 0;
    *pg_out = b ? b->last_page : 0;
    return true;
}

/* ---------------- current book helpers ---------------- */

static int cur_total_chapters(void)
{
    if (!s.online) return ed_txt_chapter_count();
    const ed_online_book_t *b = ed_online_cur();
    if (!b) return 0;
    int t = b->chapter_total;
    if (t <= 0) t = ed_online_cat_count();
    return t;
}

static const char *cur_title_text(void)
{
    if (!s.online) return ed_txt_selected() ? ed_txt_book_title() : "";
    const ed_online_book_t *b = ed_online_cur();
    return b ? b->title : "";
}

static void cur_chapter_label(int ch, char *out, int outsz)
{
    if (!s.online) {
        const char *t = ed_txt_chapter_title(ch);
        if (t && t[0]) {
            snprintf(out, outsz, "%s", t);
            return;
        }
        snprintf(out, outsz, "第 %d 章", ch + 1);
        return;
    }
    const ed_online_chapter_t *c = ed_online_cat_get(ch);
    if (c && c->title[0]) {
        snprintf(out, outsz, "%s", c->title);
        return;
    }
    snprintf(out, outsz, "第 %d 章", ch + 1);
}

/* ---------------- layout ---------------- */

static bool is_closing_punct(uint32_t cp)
{
    switch (cp) {
    case 0xFF0C: case 0x3002: case 0x3001: case 0xFF1B: case 0xFF1A:
    case 0xFF01: case 0xFF1F: case 0xFF09: case 0x300B: case 0x300D:
    case 0x201D: case 0x2019: case 0x2026: case 0x3011: case 0x300F:
    case 0x3009: case 0x3007: case ',': case '.': case ';': case ':':
    case '!': case '?': case ')':
        return true;
    default:
        return false;
    }
}

static bool push_line(uint32_t off, uint16_t len, uint16_t indent)
{
    if (s.line_count >= s.line_cap) {
        int ncap = s.line_cap ? s.line_cap * 2 : 128;
        if (ncap > 20000) return false;
        fq_line_t *nl = (fq_line_t *)realloc(s.lines, (size_t)ncap * sizeof(fq_line_t));
        if (!nl) return false;
        s.lines = nl;
        s.line_cap = ncap;
    }
    s.lines[s.line_count].off = off;
    s.lines[s.line_count].len = len;
    s.lines[s.line_count].indent = indent;
    s.line_count++;
    return true;
}

static void layout_build(void)
{
    const ed_font_t *font = ed_font_get(s.font_px);
    s.cur_text = NULL;
    s.cur_text_len = 0;
    s.cur_title = NULL;
    s.cur_title_len = 0;
    if (s.online) {
        s.cur_title = ed_online_text_title();
        s.cur_text = ed_online_text();
    } else {
        ed_txt_load_chapter(s.chapter);
        s.cur_title = ed_txt_chapter_title(s.chapter);
        s.cur_text = ed_txt_text();
    }
    if (!s.cur_title) s.cur_title = "";
    s.cur_title_len = (int)strlen(s.cur_title);
    if (!s.cur_text) s.cur_text = "";
    s.cur_text_len = (int)strlen(s.cur_text);
    s.line_count = 0;
    int margin = 24;
    int max_w = ED_SCREEN_W - margin * 2;
    int line_h = (font ? font->line_height : 28) + (s.font_px >= 24 ? 10 : 8);
    s.reader_top = ED_CONTENT_Y + 44;
    s.reader_bottom = ED_CONTENT_BOTTOM - 42;
    s.lines_per_page = (s.reader_bottom - s.reader_top) / line_h;
    if (s.lines_per_page < 1) s.lines_per_page = 1;
    if (!s.cur_text || s.cur_text_len <= 0) {
        push_line(0, 0, 0);
    } else {
        int char_w = ed_font_glyph_advance(font, 0x4E2D);
        int i = 0;
        uint32_t line_start = 0;
        int line_w = 0;
        int indent = 0;
        bool para_start = true;
        int guard = 0;
        while (i < s.cur_text_len && guard++ < 400000) {
            const char *p = s.cur_text + i;
            const char *nx = p;
            uint32_t cp = ed_utf8_next(&nx);
            int nb = (int)(nx - p);
            if (cp == 0 || nb <= 0) break;
            if (cp == '\r') {
                i += nb;
                if (line_start == (uint32_t)i - nb) line_start = (uint32_t)i;
                continue;
            }
            if (cp == '\n') {
                if (!push_line(line_start, (uint16_t)(i - line_start), (uint16_t)indent)) break;
                i += nb;
                line_start = (uint32_t)i;
                line_w = 0;
                indent = 0;
                para_start = true;
                continue;
            }
            if (para_start) {
                /* 原文自带的全角/半角行首空白与排版缩进重复，先统一去掉，只用固定的两字缩进 */
                if (cp == ' ' || cp == '\t' || cp == 0x3000 || cp == 0x00A0) {
                    i += nb;
                    line_start = (uint32_t)i;
                    continue;
                }
                indent = char_w * 2;
                line_w = indent;
                para_start = false;
            }
            int w = ed_font_glyph_advance(font, cp);
            if (line_w + w > max_w && i > (int)line_start) {
                if (is_closing_punct(cp)) {
                    i += nb;
                }
                if (!push_line(line_start, (uint16_t)(i - line_start), (uint16_t)indent)) break;
                line_start = (uint32_t)i;
                line_w = 0;
                indent = 0;
                if (is_closing_punct(cp) && i > (int)line_start) continue;
                if (i >= s.cur_text_len) break;
            }
            i += nb;
            line_w += w;
        }
        if (i > (int)line_start) {
            push_line(line_start, (uint16_t)(i - line_start), (uint16_t)indent);
        }
    }
    if (s.line_count == 0) push_line(0, 0, 0);
    int total = (s.line_count + s.lines_per_page - 1) / s.lines_per_page;
    if (total < 1) total = 1;
    if (s.page_in_ch < 0) s.page_in_ch = total - 1;
    if (s.page_in_ch >= total) s.page_in_ch = total - 1;
    if (s.page_in_ch < 0) s.page_in_ch = 0;
    s.layout_chapter = s.chapter;
    s.layout_font = s.font_px;
    s.layout_online = s.online;
    snprintf(s.layout_id, sizeof(s.layout_id), "%s", s.online ? s.book_id : s.local_file);
    s.layout_dirty = false;
}

static int total_pages(void)
{
    if (s.lines_per_page <= 0) return 1;
    int t = (s.line_count + s.lines_per_page - 1) / s.lines_per_page;
    return t < 1 ? 1 : t;
}

static void ensure_layout(void)
{
    bool id_changed = strcmp(s.layout_id, s.online ? s.book_id : s.local_file) != 0;
    if (s.layout_dirty || s.layout_online != s.online || id_changed ||
        s.layout_chapter != s.chapter || s.layout_font != s.font_px) {
        layout_build();
    }
}

/* ---------------- online actions ---------------- */

static void online_begin_chapter_load(void)
{
    s.reader_error[0] = 0;
    if (ed_online_load_chapter_cached(s.book_id, s.chapter)) {
        s.reader_loading = false;
        s.layout_dirty = true;
        return;
    }
    s.reader_loading = true;
    ed_ui_request_net(ED_NET_CHAPTER, s.book_id, s.chapter);
    ed_ui_invalidate();
}

static void open_online_reader(const char *id, int chapter, int page)
{
    if (!id || !ed_online_select(id)) {
        ed_ui_toast("无法打开该书籍");
        return;
    }
    s.online = true;
    snprintf(s.book_id, sizeof(s.book_id), "%s", id);
    int total = cur_total_chapters();
    if (chapter < 0) chapter = 0;
    if (total > 0 && chapter >= total) chapter = total - 1;
    s.chapter = chapter;
    s.page_in_ch = page < 0 ? 0 : page;
    s.page = FQ_READER;
    s.menu_open = false;
    s.menu_p = 0;
    s.sheet_open = false;
    s.sheet_p = 0;
    s.next_w = 0;
    s.layout_dirty = true;
    s.page_slide = 0;
    s.page_ms = FQ_PAGE_MS;
    save_progress();
    online_begin_chapter_load();
    if (!s.in_reader_timing) {
        s.in_reader_timing = true;
        s.reader_start = time(NULL);
    }
    ed_ui_invalidate();
}

static void open_online_detail(const char *id)
{
    if (!id || !ed_online_select(id)) {
        ed_ui_toast("无法打开该书籍");
        return;
    }
    s.online = true;
    snprintf(s.book_id, sizeof(s.book_id), "%s", id);
    s.page = FQ_DETAIL;
    s.scroll = 0;
    s.menu_open = false;
    s.menu_p = 0;
    s.page_slide = 0;
    s.page_ms = 150;
    stop_inertia();
    s.cat_loading = false;
    if (ed_online_cat_count() == 0) {
        s.cat_loading = true;
        ed_ui_request_net(ED_NET_OPEN_BOOK, s.book_id, 0);
    }
    clamp_scroll();
    ed_ui_invalidate();
}

static void open_local_detail(const char *filename)
{
    if (!filename || !filename[0]) return;
    if (ed_txt_count() == 0) ed_txt_scan();
    if (!ed_txt_open(filename)) {
        ed_ui_toast("%s", ed_txt_last_error());
        return;
    }
    s.online = false;
    snprintf(s.local_file, sizeof(s.local_file), "%s", filename);
    s.book_id[0] = 0;
    s.page = FQ_DETAIL;
    s.scroll = 0;
    s.menu_open = false;
    s.menu_p = 0;
    s.sheet_open = false;
    s.sheet_p = 0;
    s.page_slide = 0;
    s.page_ms = FQ_PAGE_MS;
    s.layout_dirty = true;
    s.cat_loading = false;
    stop_inertia();
    clamp_scroll();
    ed_ui_invalidate();
}

static void open_local_reader(const char *filename, int chapter, int page)
{
    if (!filename || !filename[0]) return;
    if (!ed_txt_selected() || strcmp(ed_txt_filename(), filename) != 0) {
        if (ed_txt_count() == 0) ed_txt_scan();
        if (!ed_txt_open(filename)) {
            ed_ui_toast("%s", ed_txt_last_error());
            return;
        }
    }
    s.online = false;
    snprintf(s.local_file, sizeof(s.local_file), "%s", filename);
    s.book_id[0] = 0;
    int total = ed_txt_chapter_count();
    if (chapter < 0) chapter = 0;
    if (total > 0 && chapter >= total) chapter = total - 1;
    s.chapter = chapter;
    s.page_in_ch = page < 0 ? 0 : page;
    s.page = FQ_READER;
    s.menu_open = false;
    s.menu_p = 0;
    s.sheet_open = false;
    s.sheet_p = 0;
    s.next_w = 0;
    s.layout_dirty = true;
    s.page_slide = 0;
    s.page_ms = FQ_PAGE_MS;
    s.reader_loading = false;
    s.reader_error[0] = 0;
    if (!ed_txt_load_chapter(s.chapter)) snprintf(s.reader_error, sizeof(s.reader_error), "章节读取失败");
    else save_progress();
    ensure_layout();
    if (!s.in_reader_timing) {
        s.in_reader_timing = true;
        s.reader_start = time(NULL);
    }
    ed_ui_invalidate();
}

static void open_search_page(void)
{
    stop_inertia();
    s.page = FQ_SEARCH;
    s.scroll = 0;
    s.search_kb_open = false;
    s.py[0] = 0;
    s.cand_page = 0;
    s.kb_layer = 0;
    const char *kw = ed_online_keyword();
    snprintf(s.query, sizeof(s.query), "%s", kw ? kw : "");
    s.search_state = (kw && kw[0] && ed_online_result_count() > 0) ? SEARCH_DONE : SEARCH_IDLE;
    clamp_scroll();
    ed_ui_invalidate();
}

/* search history stored in prefs "fq_hist" separated by '|' */
static int load_history(char hist[6][48])
{
    const char *h = ed_prefs_get("fq_hist", "");
    char buf[160];
    snprintf(buf, sizeof(buf), "%s", h);
    int n = 0;
    char *p = buf;
    while (n < 6 && p && *p) {
        char *bar = strchr(p, '|');
        if (bar) *bar = 0;
        if (*p) snprintf(hist[n++], 48, "%s", p);
        if (!bar) break;
        p = bar + 1;
    }
    return n;
}

static void hist_add(const char *kw)
{
    if (!kw || !kw[0]) return;
    char cur[6][48];
    int n = load_history(cur);
    const char *items[7];
    int cnt = 0;
    items[cnt++] = kw;
    for (int i = 0; i < n && cnt < 6; i++) {
        if (strcmp(cur[i], kw) != 0) items[cnt++] = cur[i];
    }
    char out[160];
    int used = 0;
    out[0] = 0;
    for (int i = 0; i < cnt; i++) {
        int l = (int)strlen(items[i]);
        int add = l + (i ? 1 : 0);
        if (used + add > 150) break;
        if (i) out[used++] = '|';
        memcpy(out + used, items[i], (size_t)l);
        used += l;
    }
    out[used] = 0;
    ed_prefs_set("fq_hist", out);
}

static void start_search(const char *kw)
{
    if (!kw || !kw[0]) {
        ed_ui_toast("关键词不能为空");
        return;
    }
    char clean[48];
    int n = 0;
    const char *p = kw;
    while (*p == ' ') p++;
    while (*p && n < (int)sizeof(clean) - 1) clean[n++] = *p++;
    while (n > 0 && clean[n - 1] == ' ') n--;
    clean[n] = 0;
    if (!clean[0]) return;
    snprintf(s.query, sizeof(s.query), "%s", clean);
    s.search_state = SEARCH_LOADING;
    s.scroll = 0;
    hist_add(clean);
    ed_ui_invalidate();
    ed_ui_request_net(ED_NET_SEARCH, clean, 0);
}

/* ---------------- on-device pinyin search keyboard ---------------- */

enum { SK_CHAR = 0, SK_BACK, SK_SPACE, SK_LAYER, SK_SEARCH };

typedef struct {
    int x, y, w, h;
    int kind;
    char code;
    const char *label;
    bool accent;
} skey_t;

static bool utf8_cp_to_str(uint32_t cp, char out[5])
{
    if (cp == 0) { out[0] = 0; return false; }
    if (cp < 0x80) {
        out[0] = (char)cp; out[1] = 0; return true;
    }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        out[2] = 0;
        return true;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        out[3] = 0;
        return true;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    out[4] = 0;
    return true;
}

static bool query_append_cp(uint32_t cp)
{
    char tmp[5];
    if (!utf8_cp_to_str(cp, tmp)) return false;
    size_t len = strlen(s.query), add = strlen(tmp);
    if (len + add >= sizeof(s.query)) return false;
    memcpy(s.query + len, tmp, add + 1);
    return true;
}

static bool query_append_ascii(char c)
{
    size_t len = strlen(s.query);
    if (len + 1 >= sizeof(s.query)) return false;
    s.query[len] = c;
    s.query[len + 1] = 0;
    return true;
}

static void search_keyboard_open(void)
{
    s.search_kb_open = true;
    s.py[0] = 0;
    s.cand_page = 0;
    s.kb_layer = 0;
    ed_ui_invalidate();
}

static void search_keyboard_close(void)
{
    s.search_kb_open = false;
    s.py[0] = 0;
    s.cand_page = 0;
    ed_ui_invalidate();
}

static int search_cand_total(void)
{
    return s.py[0] ? ed_pinyin_count(s.py) : 0;
}

static void search_kb_commit(int index)
{
    uint32_t cp = ed_pinyin_at(s.py, index);
    if (!cp) return;
    if (!query_append_cp(cp)) {
        ed_ui_toast("关键词过长");
        return;
    }
    s.py[0] = 0;
    s.cand_page = 0;
    ed_ui_invalidate();
}

static int search_kb_build(skey_t *ks)
{
    int n = 0;
    const int y0 = 204;
    const int h = 46;
    if (s.kb_layer == 0) {
        static const char *r0 = "qwertyuiop";
        for (int i = 0; r0[i]; i++, n++) {
            skey_t *k = &ks[n];
            memset(k, 0, sizeof(*k));
            k->x = 12 + i * 46; k->y = y0; k->w = 42; k->h = h;
            k->kind = SK_CHAR; k->code = r0[i];
        }
        static const char *r1 = "asdfghjkl";
        int total = 9 * 42 + 8 * 4;
        int sx = (ED_SCREEN_W - total) / 2;
        for (int i = 0; r1[i]; i++, n++) {
            skey_t *k = &ks[n];
            memset(k, 0, sizeof(*k));
            k->x = sx + i * 46; k->y = y0 + 52; k->w = 42; k->h = h;
            k->kind = SK_CHAR; k->code = r1[i];
        }
        static const char *r2 = "zxcvbnm";
        for (int i = 0; r2[i]; i++, n++) {
            skey_t *k = &ks[n];
            memset(k, 0, sizeof(*k));
            k->x = 20 + i * 46; k->y = y0 + 104; k->w = 42; k->h = h;
            k->kind = SK_CHAR; k->code = r2[i];
        }
        skey_t *bk = &ks[n++];
        memset(bk, 0, sizeof(*bk));
        bk->x = 350; bk->y = y0 + 104; bk->w = 118; bk->h = h;
        bk->kind = SK_BACK; bk->label = "退格";
    } else {
        static const char *r0 = "1234567890";
        for (int i = 0; r0[i]; i++, n++) {
            skey_t *k = &ks[n];
            memset(k, 0, sizeof(*k));
            k->x = 12 + i * 46; k->y = y0; k->w = 42; k->h = h;
            k->kind = SK_CHAR; k->code = r0[i];
        }
        static const char *r1 = "-_=+/:;()@";
        for (int i = 0; r1[i]; i++, n++) {
            skey_t *k = &ks[n];
            memset(k, 0, sizeof(*k));
            k->x = 12 + i * 46; k->y = y0 + 52; k->w = 42; k->h = h;
            k->kind = SK_CHAR; k->code = r1[i];
        }
        static const char *r2 = "#%&*!?+";
        for (int i = 0; r2[i]; i++, n++) {
            skey_t *k = &ks[n];
            memset(k, 0, sizeof(*k));
            k->x = 20 + i * 46; k->y = y0 + 104; k->w = 42; k->h = h;
            k->kind = SK_CHAR; k->code = r2[i];
        }
        skey_t *bk = &ks[n++];
        memset(bk, 0, sizeof(*bk));
        bk->x = 350; bk->y = y0 + 104; bk->w = 118; bk->h = h;
        bk->kind = SK_BACK; bk->label = "退格";
    }
    const int by = y0 + 156;
    skey_t *ly = &ks[n++];
    memset(ly, 0, sizeof(*ly));
    ly->x = 12; ly->y = by; ly->w = 64; ly->h = h;
    ly->kind = SK_LAYER; ly->label = s.kb_layer ? "ABC" : "?123";
    skey_t *cm = &ks[n++];
    memset(cm, 0, sizeof(*cm));
    cm->x = 80; cm->y = by; cm->w = 36; cm->h = h;
    cm->kind = SK_CHAR; cm->code = ',';
    skey_t *sp = &ks[n++];
    memset(sp, 0, sizeof(*sp));
    sp->x = 120; sp->y = by; sp->w = 148; sp->h = h;
    sp->kind = SK_SPACE; sp->label = "空格";
    skey_t *dt = &ks[n++];
    memset(dt, 0, sizeof(*dt));
    dt->x = 272; dt->y = by; dt->w = 36; dt->h = h;
    dt->kind = SK_CHAR; dt->code = '.';
    skey_t *go = &ks[n++];
    memset(go, 0, sizeof(*go));
    go->x = 312; go->y = by; go->w = 156; go->h = h;
    go->kind = SK_SEARCH; go->label = "搜索"; go->accent = true;
    return n;
}

static void draw_search_keyboard(ed_canvas_t *cv)
{
    const ed_font_t *t16 = f16(), *t20 = f20(), *t24 = f24();
    ed_fill(cv, ed_rgb(FQ_BG));
    ed_canvas_set_clip(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H);

    /* header */
    ed_fill_rect(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, FQ_HEADER_BOTTOM - ED_CONTENT_Y, ed_rgb(FQ_CARD));
    ed_fill_rect(cv, 0, FQ_HEADER_BOTTOM - 1, ED_SCREEN_W, 1, ed_rgb(FQ_LINE));
    ed_icon_draw(cv, "back", 16, ED_CONTENT_Y + 17, 24, ed_rgb(FQ_TEXT), 255);
    ed_text_draw(cv, 52, ED_CONTENT_Y + 16, t20, ed_rgb(FQ_TEXT), "搜索书名 / 作者");
    ed_text_draw_right(cv, 460, ED_CONTENT_Y + 20, t16, ed_rgb(FQ_COLOR), "拼音输入");

    /* input box */
    ed_fill_round_rect(cv, 16, 90, 448, 48, 14, ed_rgb(FQ_CARD));
    ed_stroke_round_rect(cv, 16, 90, 448, 48, 14, 1, ed_rgb(FQ_LINE), 255);
    ed_icon_draw(cv, "search", 30, 102, 22, ed_rgb(FQ_MUTED), 255);
    if (!s.query[0] && !s.py[0]) {
        ed_text_draw(cv, 62, 100, t20, ed_rgb(FQ_MUTED), "输入书名或作者");
    } else {
        int qw = ed_text_width(t20, s.query);
        if (qw > 220) {
            ed_text_draw_ellipsis(cv, 62, 100, t20, ed_rgb(FQ_TEXT), s.query, 220);
            qw = 220;
        } else if (s.query[0]) {
            ed_text_draw(cv, 62, 100, t20, ed_rgb(FQ_TEXT), s.query);
        }
        if (s.py[0]) {
            int px = 62 + qw + 6;
            if (px > 400) px = 400;
            int room = 408 - px;
            if (room < 10) room = 10;
            ed_text_draw_ellipsis(cv, px, 100, t20, ed_rgb(FQ_COLOR), s.py, room);
            int pw = ed_text_width(t20, s.py);
            if (pw > room) pw = room;
            ed_fill_rect(cv, px, 127, pw, 2, ed_rgb(FQ_COLOR));
        }
    }
    if (s.query[0] || s.py[0]) {
        ed_fill_circle(cv, 440, 114, 12, ed_rgb(0xE5E1D9));
        ed_icon_draw_center(cv, "close", 440, 114, 14, ed_rgb(FQ_MUTED), 255);
    }

    /* candidates */
    ed_fill_round_rect(cv, 16, 142, 448, 46, 12, ed_rgb(FQ_CARD));
    ed_stroke_round_rect(cv, 16, 142, 448, 46, 12, 1, ed_rgb(FQ_LINE), 255);
    int total = search_cand_total();
    if (!s.py[0]) {
        ed_text_draw(cv, 30, 154, t16, ed_rgb(FQ_MUTED), "输入拼音如 fan，点选候选字");
    } else if (total <= 0) {
        ed_text_draw(cv, 30, 154, t16, ed_rgb(0xD1432A), "无匹配拼音，检查拼写（ü 用 v）");
    } else {
        int pages = (total + 5) / 6;
        if (s.cand_page >= pages) s.cand_page = pages - 1;
        if (s.cand_page < 0) s.cand_page = 0;
        bool can_prev = s.cand_page > 0;
        bool can_next = s.cand_page + 1 < pages;
        ed_icon_draw_center(cv, "arrow_left", 38, 165, 20,
                            ed_rgb(can_prev ? FQ_COLOR : 0xCFCAC2), 255);
        ed_icon_draw_center(cv, "arrow_right", 442, 165, 20,
                            ed_rgb(can_next ? FQ_COLOR : 0xCFCAC2), 255);
        for (int i = 0; i < 6; i++) {
            int idx = s.cand_page * 6 + i;
            if (idx >= total) break;
            uint32_t cp = ed_pinyin_at(s.py, idx);
            char tmp[5];
            if (utf8_cp_to_str(cp, tmp)) {
                ed_text_draw_center(cv, 91 + i * 58, 147, t24, ed_rgb(FQ_TEXT), tmp);
            }
        }
    }

    /* keys */
    skey_t ks[48];
    int n = search_kb_build(ks);
    for (int i = 0; i < n; i++) {
        skey_t *k = &ks[i];
        ed_color_t bg = k->accent ? ed_rgb(FQ_COLOR) : ed_rgb(FQ_CARD);
        ed_fill_round_rect(cv, k->x, k->y, k->w, k->h, 8, bg);
        if (!k->accent) ed_stroke_round_rect(cv, k->x, k->y, k->w, k->h, 8, 1, ed_rgb(FQ_LINE), 255);
        char one[2] = {0, 0};
        const char *label = k->label;
        if (k->kind == SK_CHAR) {
            one[0] = k->code;
            label = one;
        }
        ed_color_t fg = ed_rgb(k->accent ? 0xFFFFFF : FQ_TEXT);
        ed_text_draw_center(cv, k->x + k->w / 2, k->y + (k->h - t20->line_height) / 2, t20, fg, label);
    }
}

static void search_kb_touch(int x, int y, int phase)
{
    if (phase != ED_TOUCH_UP) return;
    if (y < FQ_HEADER_BOTTOM) {
        if (x < 70) search_keyboard_close();
        return;
    }
    if (y >= 90 && y < 138) {
        if ((s.query[0] || s.py[0]) && x >= 418) {
            s.query[0] = 0;
            s.py[0] = 0;
            s.cand_page = 0;
            ed_ui_invalidate();
        }
        return;
    }
    if (y >= 142 && y < 188) {
        int total = search_cand_total();
        if (total > 0) {
            int pages = (total + 5) / 6;
            if (s.cand_page >= pages) s.cand_page = pages - 1;
            if (x >= 16 && x < 60) {
                if (s.cand_page > 0) { s.cand_page--; ed_ui_invalidate(); }
                return;
            }
            if (x >= 420 && x < 464) {
                if (s.cand_page + 1 < pages) { s.cand_page++; ed_ui_invalidate(); }
                return;
            }
            if (x >= 62 && x < 414) {
                int slot = (x - 62) / 58;
                int idx = s.cand_page * 6 + slot;
                if (slot >= 0 && slot < 6 && idx < total) search_kb_commit(idx);
            }
        }
        return;
    }
    skey_t ks[48];
    int n = search_kb_build(ks);
    for (int i = 0; i < n; i++) {
        skey_t *k = &ks[i];
        if (!ed_hit(x, y, k->x, k->y, k->w, k->h)) continue;
        switch (k->kind) {
        case SK_CHAR:
            if (s.kb_layer == 0) {
                int len = (int)strlen(s.py);
                if (len < 7) {
                    s.py[len] = k->code;
                    s.py[len + 1] = 0;
                    s.cand_page = 0;
                } else {
                    ed_ui_toast("拼音过长");
                }
            } else if (!query_append_ascii(k->code)) {
                ed_ui_toast("关键词过长");
            }
            break;
        case SK_BACK:
            if (s.py[0]) {
                s.py[strlen(s.py) - 1] = 0;
                s.cand_page = 0;
            } else {
                int len = (int)strlen(s.query);
                if (len > 0) {
                    int i = len - 1;
                    while (i > 0 && ((unsigned char)s.query[i] & 0xC0) == 0x80) i--;
                    s.query[i] = 0;
                }
            }
            break;
        case SK_SPACE:
            if (s.py[0]) {
                if (search_cand_total() > 0) {
                    search_kb_commit(0);
                    return;
                }
                ed_ui_toast("无匹配拼音");
                return;
            }
            if (!query_append_ascii(' ')) ed_ui_toast("关键词过长");
            break;
        case SK_LAYER:
            s.kb_layer = s.kb_layer ? 0 : 1;
            break;
        case SK_SEARCH:
            if (s.py[0]) {
                if (search_cand_total() > 0) {
                    search_kb_commit(0);
                } else {
                    ed_ui_toast("无匹配拼音");
                    return;
                }
            }
            if (!s.query[0]) {
                ed_ui_toast("请输入关键词");
                return;
            }
            search_keyboard_close();
            start_search(s.query);
            return;
        }
        ed_ui_invalidate();
        return;
    }
}

static void open_result(int idx)
{
    const ed_online_meta_t *m = ed_online_result(idx);
    if (!m) return;
    if (ed_online_shelf_add(m) < 0) {
        ed_ui_toast("书架已满，无法添加");
        return;
    }
    open_online_detail(m->id);
}

void ed_fanqie_net_done(int kind, int ok)
{
    if (kind == ED_NET_SEARCH) {
        s.search_state = ok ? SEARCH_DONE : SEARCH_ERROR;
        ed_ui_invalidate();
    } else if (kind == ED_NET_OPEN_BOOK) {
        s.cat_loading = false;
        ed_ui_invalidate();
    } else if (kind == ED_NET_MORE) {
        s.cat_loading = false;
        if (!ok) ed_ui_toast("%s", ed_online_last_error());
        ed_ui_invalidate();
    } else if (kind == ED_NET_CHAPTER) {
        if (s.page == FQ_READER && s.online) {
            s.reader_loading = false;
            if (ok) {
                s.reader_error[0] = 0;
                s.layout_dirty = true;
            } else {
                snprintf(s.reader_error, sizeof(s.reader_error), "%s", ed_online_last_error());
                s.page_slide = 0;
                s.page_ms = FQ_PAGE_MS;
            }
            ed_ui_invalidate();
        }
    }
}

/* ---------------- reader navigation ---------------- */

static uint16_t *fq_snap_buffer(void)
{
    if (!s.page_snap) {
#ifdef ESP_PLATFORM
        s.page_snap = (uint16_t *)heap_caps_malloc(ED_SCREEN_W * ED_SCREEN_H * sizeof(uint16_t),
                                                   MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
        s.page_snap = (uint16_t *)malloc(ED_SCREEN_W * ED_SCREEN_H * sizeof(uint16_t));
#endif
    }
    return s.page_snap;
}

static void fq_snap_page(void)
{
    uint16_t *buf = fq_snap_buffer();
    if (buf && s.last_fb) {
        memcpy(buf, s.last_fb, ED_SCREEN_W * ED_SCREEN_H * sizeof(uint16_t));
    }
}

static void reader_goto_chapter(int ch, int page, int slide_dir)
{
    if (slide_dir != 0) fq_snap_page();
    s.chapter = ch;
    s.page_in_ch = page;
    s.layout_dirty = true;
    s.menu_open = false;
    s.sheet_open = false;
    if (slide_dir != 0) slide_page(slide_dir);
    else {
        s.page_slide = 0;
        s.page_ms = FQ_PAGE_MS;
    }
    stop_inertia();
    save_progress();
    if (s.online) {
        online_begin_chapter_load();
    } else {
        s.reader_loading = false;
        s.reader_error[0] = 0;
        if (!ed_txt_load_chapter(s.chapter)) {
            snprintf(s.reader_error, sizeof(s.reader_error), "章节读取失败");
            s.page_slide = 0;
            s.page_ms = FQ_PAGE_MS;
        } else {
            ensure_layout();
        }
    }
    ed_ui_invalidate();
}

static void reader_next_page(void)
{
    if (s.reader_loading || s.reader_error[0]) return;
    ensure_layout();
    int total = total_pages();
    if (s.page_in_ch + 1 < total) {
        fq_snap_page();
        s.page_in_ch++;
        slide_page(1);
        save_progress();
        ed_ui_invalidate();
    } else if (s.chapter + 1 < cur_total_chapters()) {
        reader_goto_chapter(s.chapter + 1, 0, 1);
    } else {
        ed_ui_toast("已经是最后一章了");
    }
}

static void reader_prev_page(void)
{
    if (s.reader_loading || s.reader_error[0]) return;
    ensure_layout();
    if (s.page_in_ch > 0) {
        fq_snap_page();
        s.page_in_ch--;
        slide_page(-1);
        save_progress();
        ed_ui_invalidate();
    } else if (s.chapter > 0) {
        reader_goto_chapter(s.chapter - 1, -1, -1);
    } else {
        ed_ui_toast("已经是第一章了");
    }
}

static void reader_next_chapter(void)
{
    if (s.reader_loading) return;
    if (s.chapter + 1 >= cur_total_chapters()) {
        ed_ui_toast("已经是最后一章了");
        return;
    }
    reader_goto_chapter(s.chapter + 1, 0, 1);
}

static void reader_prev_chapter(void)
{
    if (s.reader_loading) return;
    if (s.chapter <= 0) {
        ed_ui_toast("已经是第一章了");
        return;
    }
    reader_goto_chapter(s.chapter - 1, 0, -1);
}

static void change_font_size(int idx)
{
    static const int sizes[3] = {16, 20, 24};
    if (idx < 0) idx = 0;
    if (idx > 2) idx = 2;
    if (s.font_px == sizes[idx]) return;
    ensure_layout();
    int ratio_num = s.page_in_ch * s.lines_per_page;
    int ratio_den = s.line_count > 0 ? s.line_count : 1;
    s.font_px = sizes[idx];
    ed_prefs_set_int("fq_font", s.font_px);
    s.layout_dirty = true;
    layout_build();
    int new_first = (int)((long long)ratio_num * s.line_count / ratio_den);
    s.page_in_ch = new_first / (s.lines_per_page > 0 ? s.lines_per_page : 1);
    int total = total_pages();
    if (s.page_in_ch >= total) s.page_in_ch = total - 1;
    if (s.page_in_ch < 0) s.page_in_ch = 0;
    save_progress();
    ed_ui_invalidate();
}

static void toggle_night_theme(void)
{
    if (s.theme == 2) {
        s.theme = (s.light_theme >= 0 && s.light_theme != 2) ? s.light_theme : 0;
    } else {
        s.light_theme = s.theme;
        s.theme = 2;
    }
    ed_prefs_set_int("fq_theme", s.theme);
    ed_prefs_set_int("fq_light_theme", s.light_theme);
    ed_ui_invalidate();
}

static void set_reader_theme(int theme)
{
    if (theme < 0) theme = 0;
    if (theme > 3) theme = 3;
    s.theme = theme;
    if (theme != 2) s.light_theme = theme;
    ed_prefs_set_int("fq_theme", s.theme);
    ed_prefs_set_int("fq_light_theme", s.light_theme);
    ed_ui_invalidate();
}

static void set_reader_brightness(int pct)
{
    if (pct < 5) pct = 5;
    if (pct > 100) pct = 100;
    s.brightness = pct;
    if (ed_sys.set_brightness) ed_sys.set_brightness(pct);
}

/* ---------------- generic drawing helpers ---------------- */

static int draw_wrapped(ed_canvas_t *cv, int x, int y, int maxw, const ed_font_t *f, ed_color_t color,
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
        if (bytes > 0) {
            ed_text_draw_bytes(cv, x, cur_y, f, color, line_start, bytes);
        }
        cur_y += line_h;
        lines++;
        p = q;
        if (*p == '\n') p++;
        if (w == 0 && *p == 0) break;
    }
    return lines * line_h;
}

static void draw_chip(ed_canvas_t *cv, int x, int y, const char *text, ed_color_t fg, ed_color_t bg)
{
    const ed_font_t *f = f16();
    int w = ed_text_width(f, text) + 18;
    ed_fill_round_rect(cv, x, y, w, 24, 6, bg);
    ed_text_draw(cv, x + 9, y + (24 - f->line_height) / 2, f, fg, text);
}

/* ---------------- chip flow (hot keywords / history) ---------------- */

static int chip_width(const char *text)
{
    return ed_text_width(f16(), text) + 24;
}

static int chip_flow_height(const char **items, int n, int maxw)
{
    int x = 0, rows = 1;
    for (int i = 0; i < n; i++) {
        int w = chip_width(items[i]);
        if (x > 0 && x + w > maxw) {
            x = 0;
            rows++;
        }
        x += w + 8;
    }
    return rows * 36;
}

/* y0 is in content-relative coordinates (already scrolled) */
static void chip_flow_draw(ed_canvas_t *cv, int x0, int y0, int maxw, const char **items, int n, bool hot)
{
    const ed_font_t *f = f16();
    int x = x0, y = y0;
    for (int i = 0; i < n; i++) {
        int w = chip_width(items[i]);
        if (x > x0 && x - x0 + w > maxw) {
            x = x0;
            y += 36;
        }
        ed_fill_round_rect(cv, x, y, w, 30, 15, ed_rgb(hot ? FQ_CARD : 0xECE9E3));
        if (hot) ed_stroke_round_rect(cv, x, y, w, 30, 15, 1, ed_rgb(FQ_LINE), 255);
        ed_text_draw(cv, x + 12, y + (30 - f->line_height) / 2, f,
                     ed_rgb(hot ? 0x4A4540 : 0x5A554E), items[i]);
        x += w + 8;
    }
}

static int chip_flow_hit(int x, int y_rel, int x0, int y0, int maxw, const char **items, int n)
{
    int cx = x0, cy = y0;
    for (int i = 0; i < n; i++) {
        int w = chip_width(items[i]);
        if (cx > x0 && cx - x0 + w > maxw) {
            cx = x0;
            cy += 36;
        }
        if (ed_hit(x, y_rel, cx, cy, w, 30)) return i;
        cx += w + 8;
    }
    return -1;
}

/* ---------------- home: shelf ---------------- */

static int shelf_total(void)
{
    return ed_online_shelf_count() + ed_txt_count();
}

static int shelf_rows(int count)
{
    return (count + 2) / 3;
}

static int shelf_content_height(void)
{
    int count = shelf_total();
    int rows = shelf_rows(count);
    return 136 + rows * 186 + 28;
}

static void draw_shelf(ed_canvas_t *cv)
{
    const ed_font_t *t16 = f16(), *t20 = f20();
    char last_id[24] = {0};
    int last_ch = 0, last_pg = 0;
    bool has_last = last_ref(last_id, &last_ch, &last_pg);
    const ed_online_book_t *b = NULL;
    if (has_last) {
        int idx = ed_online_shelf_find(last_id);
        if (idx >= 0) b = ed_online_shelf_get(idx);
    }
    int card_y = FQ_HEADER_BOTTOM + 6 - s.scroll;
    ed_fill_round_rect(cv, 16, card_y, 448, 84, 14, ed_rgb(FQ_CARD));
    ed_stroke_round_rect(cv, 16, card_y, 448, 84, 14, 1, ed_rgb(FQ_LINE), 255);
    if (b) {
        uint32_t ctop = FQ_COLOR, cbot = FQ_COLOR_DARK;
        ed_online_colors(b->id, &ctop, &cbot);
        ed_draw_cover(cv, 28, card_y + 10, 48, 64, 8, ctop, cbot, b->title, NULL, false);
        ed_text_draw(cv, 90, card_y + 8, t16, ed_rgb(FQ_COLOR), "继续阅读");
        ed_text_draw_ellipsis(cv, 90, card_y + 26, t20, ed_rgb(FQ_TEXT), b->title, 200);
        int cur_ch = b->last_chapter >= 0 ? b->last_chapter : 0;
        char sub[96];
        snprintf(sub, sizeof(sub), "第 %d 章 · 第 %d 页", cur_ch + 1, b->last_page + 1);
        ed_text_draw_ellipsis(cv, 250, card_y + 28, t16, ed_rgb(FQ_MUTED), sub, 190);
        int total_c = b->chapter_total > 0 ? b->chapter_total : 1;
        int pct = (cur_ch + 1) * 100 / total_c;
        if (pct > 100) pct = 100;
        ed_fill_round_rect(cv, 90, card_y + 62, 240, 4, 2, ed_rgb(FQ_TRACK));
        ed_fill_round_rect(cv, 90, card_y + 62, 240 * pct / 100 + 2, 4, 2, ed_rgb(FQ_COLOR));
        char pt[24];
        snprintf(pt, sizeof(pt), "%d%%", pct);
        ed_text_draw(cv, 340, card_y + 52, t16, ed_rgb(FQ_MUTED), pt);
        ed_icon_draw(cv, "arrow_right", 414, card_y + 30, 24, ed_rgb(0xB0AAA0), 255);
    } else if (ed_txt_count() > 0) {
        ed_text_draw(cv, 36, card_y + 16, t20, ed_rgb(FQ_TEXT), "本地小说已就绪");
        char sub[96];
        snprintf(sub, sizeof(sub), "手机网页上传了 %d 本 TXT，点击下方封面离线阅读", ed_txt_count());
        ed_text_draw_ellipsis(cv, 36, card_y + 46, t16, ed_rgb(FQ_MUTED), sub, 410);
    } else {
        ed_text_draw(cv, 36, card_y + 16, t20, ed_rgb(FQ_TEXT), "书架还是空的");
        ed_text_draw(cv, 36, card_y + 46, t16, ed_rgb(FQ_MUTED), "去书城搜索一本想读的小说，或网页上传 TXT");
        ed_text_draw_right(cv, 428, card_y + 30, t16, ed_rgb(FQ_COLOR), "去书城");
        ed_icon_draw(cv, "arrow_right", 436, card_y + 26, 24, ed_rgb(FQ_COLOR), 255);
    }

    int sec_y = FQ_HEADER_BOTTOM + 104 - s.scroll;
    ed_text_draw(cv, 20, sec_y, t20, ed_rgb(FQ_TEXT), "我的书架");
    char cnt[32];
    snprintf(cnt, sizeof(cnt), "共 %d 本", shelf_total());
    ed_text_draw_right(cv, 460, sec_y + 3, t16, ed_rgb(FQ_MUTED), cnt);
    int total = shelf_total();
    int base_y = FQ_HEADER_BOTTOM + 136 - s.scroll;
    if (total == 0) {
        ed_text_draw_center(cv, 240, base_y + 80, t16, ed_rgb(FQ_MUTED), "书架空空的，去书城搜索一本小说吧");
        return;
    }
    int online_n = ed_online_shelf_count();
    for (int i = 0; i < total; i++) {
        int col = i % 3, row = i / 3;
        int x = 60 + col * 128;
        int y = base_y + row * 186;
        if (y > ED_SCREEN_H || y + 186 < FQ_HEADER_BOTTOM) continue;
        ed_fill_round_rect_a(cv, x + 2, y + 4, 104, 140, 10, ed_rgb(0x000000), 18);
        if (i < online_n) {
            const ed_online_book_t *bk = ed_online_shelf_get(i);
            if (!bk) continue;
            uint32_t ctop = FQ_COLOR, cbot = FQ_COLOR_DARK;
            ed_online_colors(bk->id, &ctop, &cbot);
            ed_draw_cover(cv, x, y, 104, 140, 10, ctop, cbot, bk->title, bk->author, true);
            ed_text_draw_ellipsis(cv, x + 4, y + 145, t16, ed_rgb(FQ_TEXT), bk->title, 96);
            char pg[32];
            if (online_has_progress(bk)) {
                int pct = (bk->last_chapter + 1) * 100 / (bk->chapter_total > 0 ? bk->chapter_total : 1);
                if (pct > 100) pct = 100;
                snprintf(pg, sizeof(pg), "已读 %d%%", pct);
                int mw = ed_text_width(t16, pg);
                ed_text_draw(cv, x + (104 - mw) / 2, y + 166, t16, ed_rgb(FQ_COLOR), pg);
            } else {
                ed_text_draw_center(cv, x + 52, y + 166, t16, ed_rgb(FQ_MUTED), "未阅读");
            }
        } else {
            const ed_txt_book_t *lb = ed_txt_get(i - online_n);
            if (!lb) continue;
            uint32_t ctop = FQ_COLOR, cbot = FQ_COLOR_DARK;
            ed_online_colors(lb->filename, &ctop, &cbot);
            ed_draw_cover(cv, x, y, 104, 140, 10, ctop, cbot, lb->title, lb->author, true);
            ed_text_draw_ellipsis(cv, x + 4, y + 145, t16, ed_rgb(FQ_TEXT), lb->title, 96);
            ed_text_draw_center(cv, x + 52, y + 166, t16,
                                local_has_progress(lb->filename) ? ed_rgb(FQ_COLOR) : ed_rgb(FQ_MUTED),
                                local_has_progress(lb->filename) ? "本地 · 已读" : "本地 TXT");
        }
    }
}

/* ---------------- home: store / 书城 ---------------- */

typedef struct {
    int search_y;
    int offline_y;
    int hot_title_y, hot_y;
    int hist_title_y, hist_y;
    int res_title_y, res_y;
    int total_h;
} store_layout_t;

static void store_layout_calc(store_layout_t *L)
{
    int y = 8;
    L->search_y = y;
    y += 58 + 10;
    L->offline_y = -1;
    if (!ed_online_online()) {
        L->offline_y = y;
        y += 86 + 10;
    }
    L->hot_title_y = y;
    y += 28;
    L->hot_y = y;
    {
        const char *items[HOT_COUNT];
        for (int i = 0; i < HOT_COUNT; i++) items[i] = HOT_KEYWORDS[i];
        y += chip_flow_height(items, HOT_COUNT, 416) + 10;
    }
    char hist[6][48];
    int hn = load_history(hist);
    L->hist_title_y = -1;
    L->hist_y = -1;
    if (hn > 0) {
        const char *items[6];
        for (int i = 0; i < hn; i++) items[i] = hist[i];
        L->hist_title_y = y;
        y += 28;
        L->hist_y = y;
        y += chip_flow_height(items, hn, 416) + 10;
    }
    int rn = ed_online_result_count();
    L->res_title_y = -1;
    L->res_y = -1;
    if (rn > 0) {
        L->res_title_y = y;
        y += 30;
        L->res_y = y;
        y += rn * 100 + 8;
    }
    L->total_h = y + 22;
}

static void draw_result_row(ed_canvas_t *cv, int y, const ed_online_meta_t *m)
{
    const ed_font_t *t16 = f16(), *t20 = f20();
    uint32_t ctop = FQ_COLOR, cbot = FQ_COLOR_DARK;
    ed_online_colors(m->id, &ctop, &cbot);
    ed_draw_cover(cv, 20, y + 8, 58, 80, 8, ctop, cbot, m->title, NULL, false);
    ed_text_draw_ellipsis(cv, 94, y + 6, t20, ed_rgb(FQ_TEXT), m->title, 268);
    if (m->score[0]) {
        char sc[24];
        snprintf(sc, sizeof(sc), "%s 分", m->score);
        ed_text_draw_right(cv, 460, y + 9, t16, ed_rgb(FQ_COLOR), sc);
    }
    char meta[128];
    if (m->category[0]) snprintf(meta, sizeof(meta), "%s · %s", m->author, m->category);
    else snprintf(meta, sizeof(meta), "%s", m->author);
    ed_text_draw_ellipsis(cv, 94, y + 34, t16, ed_rgb(FQ_MUTED), meta, 366);
    ed_text_draw_ellipsis(cv, 94, y + 60, t16, ed_rgb(0x6A655E), m->intro, 366);
    ed_fill_rect(cv, 94, y + 98, 370, 1, ed_rgb(FQ_LINE));
}

static void draw_store(ed_canvas_t *cv)
{
    const ed_font_t *t16 = f16(), *t20 = f20();
    store_layout_t L;
    store_layout_calc(&L);
    int base = FQ_HEADER_BOTTOM - s.scroll;

    /* search box */
    int sy = base + L.search_y;
    ed_fill_round_rect(cv, 16, sy + 2, 448, 54, 14, ed_rgb(0xECE9E2));
    ed_icon_draw(cv, "search", 32, sy + 17, 22, ed_rgb(FQ_MUTED), 255);
    const char *kw = ed_online_keyword();
    if (kw && kw[0]) ed_text_draw_ellipsis(cv, 64, sy + 17, t16, ed_rgb(FQ_TEXT), kw, 306);
    else ed_text_draw(cv, 64, sy + 17, t16, ed_rgb(FQ_MUTED), "搜索书名或作者");
    ed_fill_round_rect(cv, 390, sy + 11, 64, 36, 10, ed_rgb(FQ_COLOR));
    ed_text_draw_center(cv, 422, sy + 11 + (36 - t16->line_height) / 2, t16, ed_rgb(0xFFFFFF), "搜索");

    /* offline banner */
    if (L.offline_y >= 0) {
        int oy = base + L.offline_y;
        ed_fill_round_rect(cv, 16, oy, 448, 86, 14, ed_rgb(0xFBF1DF));
        ed_stroke_round_rect(cv, 16, oy, 448, 86, 14, 1, ed_rgb(0xEFE0C3), 255);
        ed_fill_circle(cv, 52, oy + 43, 20, ed_rgb(0xF5E2C2));
        ed_icon_draw_center(cv, "wifi", 52, oy + 43, 22, ed_rgb(0xB97A1E), 255);
        ed_text_draw(cv, 84, oy + 14, t20, ed_rgb(0x6F4A16), "未连接家庭 Wi-Fi");
        ed_text_draw_ellipsis(cv, 84, oy + 46, t16, ed_rgb(0x9A7A45), "点击选择网络，输入密码即可在线搜书", 344);
        ed_icon_draw(cv, "arrow_right", 428, oy + 31, 24, ed_rgb(0xB97A1E), 255);
    }

    /* hot keywords */
    ed_text_draw(cv, 20, base + L.hot_title_y, t20, ed_rgb(FQ_TEXT), "热门搜索");
    {
        const char *items[HOT_COUNT];
        for (int i = 0; i < HOT_COUNT; i++) items[i] = HOT_KEYWORDS[i];
        chip_flow_draw(cv, 20, base + L.hot_y, 416, items, HOT_COUNT, true);
    }

    /* history */
    if (L.hist_y >= 0) {
        char hist[6][48];
        int hn = load_history(hist);
        const char *items[6];
        for (int i = 0; i < hn; i++) items[i] = hist[i];
        ed_text_draw(cv, 20, base + L.hist_title_y, t20, ed_rgb(FQ_TEXT), "搜索历史");
        chip_flow_draw(cv, 20, base + L.hist_y, 416, items, hn, false);
    }

    /* last search results */
    if (L.res_y >= 0) {
        int rn = ed_online_result_count();
        char title[96];
        snprintf(title, sizeof(title), "搜索结果 · %s", ed_online_keyword());
        ed_text_draw_ellipsis(cv, 20, base + L.res_title_y, t20, ed_rgb(FQ_TEXT), title, 330);
        char cnt[32];
        snprintf(cnt, sizeof(cnt), "共 %d 本", rn);
        ed_text_draw_right(cv, 460, base + L.res_title_y + 3, t16, ed_rgb(FQ_MUTED), cnt);
        for (int i = 0; i < rn; i++) {
            const ed_online_meta_t *m = ed_online_result(i);
            if (m) draw_result_row(cv, base + L.res_y + i * 100, m);
        }
    }

}

/* ---------------- home: mine / 我的 ---------------- */

static int mine_content_height(void)
{
    return 6 + 84 + 12 + 64 + 12 + 144 + 12 + 116 + 16;
}

static void draw_mine(ed_canvas_t *cv)
{
    const ed_font_t *t16 = f16(), *t20 = f20(), *t24 = f24();
    int y = FQ_HEADER_BOTTOM + 6 - s.scroll;

    /* profile */
    ed_fill_round_rect(cv, 16, y, 448, 84, 14, ed_rgb(FQ_CARD));
    ed_stroke_round_rect(cv, 16, y, 448, 84, 14, 1, ed_rgb(FQ_LINE), 255);
    ed_fill_circle(cv, 60, y + 42, 24, ed_rgb(FQ_SOFT));
    ed_text_draw_center(cv, 60, y + 42 - t24->line_height / 2, t24, ed_rgb(FQ_COLOR), "番");
    ed_text_draw(cv, 98, y + 16, t20, ed_rgb(FQ_TEXT), "番茄读者");
    ed_text_draw(cv, 98, y + 44, t16, ed_rgb(FQ_MUTED), "ESP-Droid 在线阅读版");
    ed_appicon_draw(cv, "tomato", 408, y + 22, 40);

    /* stats */
    y += 84 + 12;
    ed_fill_round_rect(cv, 16, y, 448, 64, 14, ed_rgb(FQ_CARD));
    ed_stroke_round_rect(cv, 16, y, 448, 64, 14, 1, ed_rgb(FQ_LINE), 255);
    int books = shelf_total();
    int minutes = ed_prefs_get_int("fq_read_min", 0);
    int chs = 0;
    for (int i = 0; i < ed_online_shelf_count(); i++) {
        const ed_online_book_t *b = ed_online_shelf_get(i);
        if (b && online_has_progress(b)) chs += b->last_chapter + 1;
    }
    char b1[16], b2[16], b3[16];
    snprintf(b1, sizeof(b1), "%d", books);
    snprintf(b2, sizeof(b2), "%d", minutes);
    snprintf(b3, sizeof(b3), "%d", chs);
    const char *nums[3] = {b1, b2, b3};
    const char *labs[3] = {"书架藏书", "阅读分钟", "累计章回"};
    for (int i = 0; i < 3; i++) {
        int cx = 90 + i * 150;
        int nw = ed_text_width(t24, nums[i]);
        ed_text_draw(cv, cx - nw / 2, y + 4, t24, ed_rgb(FQ_TEXT), nums[i]);
        int lw = ed_text_width(t16, labs[i]);
        ed_text_draw(cv, cx - lw / 2, y + 34, t16, ed_rgb(FQ_MUTED), labs[i]);
        if (i > 0) ed_fill_rect(cv, cx - 75, y + 18, 1, 28, ed_rgb(FQ_LINE));
    }

    /* settings */
    y += 64 + 12;
    ed_fill_round_rect(cv, 16, y, 448, 144, 14, ed_rgb(FQ_CARD));
    ed_stroke_round_rect(cv, 16, y, 448, 144, 14, 1, ed_rgb(FQ_LINE), 255);
    static const char *themes[4] = {"原色", "护眼", "夜间", "羊皮纸"};
    const char *fvals[3] = {"小号 16", "中号 20", "大号 24"};
    int fsz = s.font_px <= 16 ? 0 : (s.font_px <= 20 ? 1 : 2);
    int tidx = s.theme < 0 ? 0 : (s.theme > 3 ? 3 : s.theme);
    const char *rows[3][2] = {
        {"阅读主题", themes[tidx]},
        {"正文字号", fvals[fsz]},
        {"阅读记录", "清除进度"},
    };
    const char *ricons[3] = {s.theme == 2 ? "moon" : "sun", "font", "trash"};
    for (int i = 0; i < 3; i++) {
        int ry = y + i * 48;
        if (i > 0) ed_fill_rect(cv, 32, ry, 416, 1, ed_rgb(FQ_LINE));
        ed_icon_draw(cv, ricons[i], 32, ry + 12, 22, ed_rgb(FQ_COLOR), 255);
        ed_text_draw(cv, 66, ry + 12, t20, ed_rgb(FQ_TEXT), rows[i][0]);
        ed_text_draw_right(cv, 440, ry + 15, t16, ed_rgb(FQ_MUTED), rows[i][1]);
        ed_icon_draw(cv, "arrow_right", 446, ry + 12, 22, ed_rgb(0xB8B2A9), 255);
    }

    /* about */
    y += 144 + 12;
    ed_fill_round_rect(cv, 16, y, 448, 116, 14, ed_rgb(FQ_CARD));
    ed_stroke_round_rect(cv, 16, y, 448, 116, 14, 1, ed_rgb(FQ_LINE), 255);
    ed_text_draw(cv, 32, y + 12, t20, ed_rgb(FQ_TEXT), "关于");
    draw_wrapped(cv, 32, y + 42, 416, t16, ed_rgb(FQ_MUTED),
                 "兼容番茄免费小说阅读体验：连接 Wi-Fi 后可在书城搜索并在线阅读；手机网页上传的 UTF-8 TXT 会自动分章加入书架，离线也能阅读。",
                 3, 23);
}

/* ---------------- search page ---------------- */

typedef struct {
    int input_y;
    int hint_y;
    int content_y;
    int status_y;   /* loading / error / empty / result title */
    int status_h;
    int res_y;
    int res_count;
    int hot_title_y, hot_y;
    int hist_title_y, hist_y;
    int total_h;
} search_layout_t;

static void search_layout_calc(search_layout_t *L)
{
    int y = 8;
    L->input_y = y;
    y += 52;
    L->hint_y = y + 2;
    y += 34;
    L->content_y = y;
    L->status_y = y;
    L->status_h = 0;
    L->res_y = -1;
    L->res_count = 0;
    if (s.search_state == SEARCH_LOADING) {
        L->status_h = 128;
        y += L->status_h;
    } else if (s.search_state == SEARCH_ERROR) {
        L->status_h = 150;
        y += L->status_h;
    } else if (s.search_state == SEARCH_DONE) {
        int rn = ed_online_result_count();
        if (rn > 0) {
            L->status_h = 30;
            y += L->status_h;
            L->res_y = y;
            L->res_count = rn;
            y += rn * 100 + 8;
        } else {
            L->status_h = 64;
            y += L->status_h;
        }
    }
    L->hot_title_y = y;
    y += 28;
    L->hot_y = y;
    {
        const char *items[HOT_COUNT];
        for (int i = 0; i < HOT_COUNT; i++) items[i] = HOT_KEYWORDS[i];
        y += chip_flow_height(items, HOT_COUNT, 416) + 10;
    }
    char hist[6][48];
    int hn = load_history(hist);
    L->hist_title_y = -1;
    L->hist_y = -1;
    if (hn > 0) {
        const char *items[6];
        for (int i = 0; i < hn; i++) items[i] = hist[i];
        L->hist_title_y = y;
        y += 28;
        L->hist_y = y;
        y += chip_flow_height(items, hn, 416) + 10;
    }
    L->total_h = y + 22;
}

static void search_ip_hint(char *out, int outsz)
{
    snprintf(out, outsz, "点击输入框，使用内置拼音键盘搜索书名或作者");
}

static void draw_search(ed_canvas_t *cv)
{
    const ed_font_t *t16 = f16(), *t20 = f20();
    search_layout_t L;
    search_layout_calc(&L);
    int base = FQ_HEADER_BOTTOM - s.scroll;

    /* input box */
    int iy = base + L.input_y;
    ed_fill_round_rect(cv, 16, iy, 448, 52, 14, ed_rgb(0xECE9E2));
    ed_icon_draw(cv, "search", 32, iy + 14, 22, ed_rgb(FQ_MUTED), 255);
    if (s.query[0]) ed_text_draw_ellipsis(cv, 64, iy + 14, t20, ed_rgb(FQ_TEXT), s.query, 370);
    else ed_text_draw(cv, 64, iy + 14, t20, ed_rgb(FQ_MUTED), "搜索书名或作者");
    char hint[128];
    search_ip_hint(hint, sizeof(hint));
    ed_text_draw_ellipsis(cv, 22, base + L.hint_y, t16, ed_rgb(FQ_MUTED), hint, 436);

    int sy = base + L.status_y;
    if (s.search_state == SEARCH_LOADING) {
        ed_fill_round_rect(cv, 16, sy + 4, 448, 112, 14, ed_rgb(FQ_CARD));
        ed_stroke_round_rect(cv, 16, sy + 4, 448, 112, 14, 1, ed_rgb(FQ_LINE), 255);
        int dots = (int)((s.anim_ms / 280) % 4);
        char msg[48] = "正在搜索";
        for (int i = 0; i < dots; i++) strncat(msg, ".", sizeof(msg) - strlen(msg) - 1);
        ed_text_draw_center(cv, 240, sy + 34, t20, ed_rgb(FQ_TEXT), msg);
        char sub[96];
        snprintf(sub, sizeof(sub), "关键词：%s", s.query);
        ed_text_draw_ellipsis(cv, 48, sy + 72, t16, ed_rgb(FQ_MUTED), sub, 384);
    } else if (s.search_state == SEARCH_ERROR) {
        ed_fill_round_rect(cv, 16, sy + 4, 448, 136, 14, ed_rgb(FQ_CARD));
        ed_stroke_round_rect(cv, 16, sy + 4, 448, 136, 14, 1, ed_rgb(FQ_LINE), 255);
        ed_text_draw(cv, 32, sy + 14, t20, ed_rgb(0xD1432A), "搜索失败");
        ed_draw_wrapped(cv, 32, sy + 44, 416, t16, ed_rgb(0x6A655E), ed_online_last_error(), 2, 22);
        ed_fill_round_rect(cv, 150, sy + 96, 180, 36, 10, ed_rgb(FQ_COLOR));
        ed_text_draw_center(cv, 240, sy + 96 + (36 - t16->line_height) / 2, t16, ed_rgb(0xFFFFFF), "重新搜索");
    } else if (s.search_state == SEARCH_DONE) {
        int rn = ed_online_result_count();
        if (rn > 0) {
            char title[96];
            snprintf(title, sizeof(title), "搜索结果 · %s", ed_online_keyword());
            ed_text_draw_ellipsis(cv, 20, sy, t20, ed_rgb(FQ_TEXT), title, 330);
            char cnt[32];
            snprintf(cnt, sizeof(cnt), "共 %d 本", rn);
            ed_text_draw_right(cv, 460, sy + 3, t16, ed_rgb(FQ_MUTED), cnt);
            for (int i = 0; i < rn; i++) {
                const ed_online_meta_t *m = ed_online_result(i);
                if (m) draw_result_row(cv, base + L.res_y + i * 100, m);
            }
        } else {
            ed_fill_round_rect(cv, 16, sy + 4, 448, 52, 14, ed_rgb(FQ_CARD));
            ed_stroke_round_rect(cv, 16, sy + 4, 448, 52, 14, 1, ed_rgb(FQ_LINE), 255);
            char msg[96];
            snprintf(msg, sizeof(msg), "没有找到「%s」相关书籍，换个关键词试试", ed_online_keyword());
            ed_text_draw_ellipsis(cv, 32, sy + 4 + (52 - t16->line_height) / 2, t16, ed_rgb(FQ_MUTED), msg, 416);
        }
    }

    /* hot keywords */
    ed_text_draw(cv, 20, base + L.hot_title_y, t20, ed_rgb(FQ_TEXT), "热门搜索");
    {
        const char *items[HOT_COUNT];
        for (int i = 0; i < HOT_COUNT; i++) items[i] = HOT_KEYWORDS[i];
        chip_flow_draw(cv, 20, base + L.hot_y, 416, items, HOT_COUNT, true);
    }
    if (L.hist_y >= 0) {
        char hist[6][48];
        int hn = load_history(hist);
        const char *items[6];
        for (int i = 0; i < hn; i++) items[i] = hist[i];
        ed_text_draw(cv, 20, base + L.hist_title_y, t20, ed_rgb(FQ_TEXT), "搜索历史");
        chip_flow_draw(cv, 20, base + L.hist_y, 416, items, hn, false);
    }
}

/* ---------------- detail ---------------- */

static int detail_content_height(void)
{
    int n = s.online ? ed_online_cat_count() : ed_txt_chapter_count();
    return 396 + (n > 0 ? n : 1) * 46 + 34;
}

static int catalog_content_height(void)
{
    int n = s.online ? ed_online_cat_count() : ed_txt_chapter_count();
    if (n <= 0) return 150;
    return 8 + n * 48 + ((s.online && ed_online_cat_has_more()) ? 56 : 0) + 24;
}

static int search_content_height(void)
{
    search_layout_t L;
    search_layout_calc(&L);
    return L.total_h;
}

static int chrome_content_height(void)
{
    switch (s.page) {
    case FQ_HOME:
        if (s.tab == TAB_SHELF) return shelf_content_height();
        if (s.tab == TAB_STORE) {
            store_layout_t L;
            store_layout_calc(&L);
            return L.total_h;
        }
        return mine_content_height();
    case FQ_DETAIL: return detail_content_height();
    case FQ_CATALOG: return catalog_content_height();
    case FQ_SEARCH: return search_content_height();
    default: return 0;
    }
}

static void clamp_scroll(void)
{
    int visible = (s.page == FQ_HOME) ? (FQ_TABBAR_Y - FQ_HEADER_BOTTOM) : (ED_CONTENT_BOTTOM - FQ_HEADER_BOTTOM);
    int max = chrome_content_height() - visible;
    if (max < 0) max = 0;
    s.max_scroll = max;
    if (s.scroll > max) s.scroll = max;
    if (s.scroll < 0) s.scroll = 0;
}

static void draw_detail(ed_canvas_t *cv)
{
    const ed_font_t *t16 = f16(), *t20 = f20(), *t24 = f24();
    const ed_online_book_t *b = s.online ? ed_online_cur() : NULL;
    if (s.online && !b) return;
    if (!s.online && !ed_txt_selected()) return;
    const char *title = s.online ? b->title : ed_txt_book_title();
    const char *author = s.online ? b->author : ed_txt_book_author();
    const char *intro = s.online ? b->intro : ed_txt_book_intro();
    const char *category = s.online ? b->category : "本地 TXT";
    int total_ch = s.online ? b->chapter_total : ed_txt_chapter_count();
    const char *idkey = s.online ? b->id : ed_txt_filename();
    uint32_t ctop = FQ_COLOR, cbot = FQ_COLOR_DARK;
    ed_online_colors(idkey, &ctop, &cbot);
    int base = FQ_HEADER_BOTTOM - s.scroll;
    ed_draw_cover(cv, 24, base + 10, 120, 160, 10, ctop, cbot, title, author, true);
    ed_text_draw_ellipsis(cv, 164, base + 14, t24, ed_rgb(FQ_TEXT), title, 292);
    ed_text_draw_ellipsis(cv, 164, base + 48, t16, ed_rgb(FQ_MUTED), author, 292);
    if (category[0]) draw_chip(cv, 164, base + 78, category, ed_rgb(FQ_COLOR), ed_rgb(FQ_SOFT));
    char info[64];
    if (s.online) {
        if (total_ch > 0) snprintf(info, sizeof(info), "在线书城 · 共 %d 章", total_ch);
        else snprintf(info, sizeof(info), "在线书城 · 连载中");
    } else {
        snprintf(info, sizeof(info), "本地导入 · 共 %d 章", total_ch);
    }
    ed_text_draw(cv, 164, base + 114, t16, ed_rgb(FQ_MUTED), info);
    char sc[40];
    if (s.online) {
        if (b->score[0]) snprintf(sc, sizeof(sc), "★ %s 分 · 在线可读", b->score);
        else snprintf(sc, sizeof(sc), "★ 在线书城 · 免费阅读");
    } else {
        snprintf(sc, sizeof(sc), "★ 本地 TXT · 离线可读");
    }
    ed_text_draw_ellipsis(cv, 164, base + 142, t16, ed_rgb(FQ_COLOR), sc, 292);
    draw_wrapped(cv, 24, base + 192, 432, t16, ed_rgb(0x6A655E), intro[0] ? intro : "暂无简介", 4, 24);
    int by = base + 300;
    ed_fill_round_rect(cv, 24, by, 208, 48, 12, ed_rgb(0xEAE6DF));
    ed_text_draw_center(cv, 128, by + (48 - t20->line_height) / 2, t20, ed_rgb(FQ_TEXT), "查看目录");
    ed_fill_round_rect(cv, 248, by, 208, 48, 12, ed_rgb(FQ_COLOR));
    bool has_prog = s.online ? online_has_progress(b) : local_has_progress(ed_txt_filename());
    ed_text_draw_center(cv, 352, by + (48 - t20->line_height) / 2, t20, ed_rgb(0xFFFFFF),
                        has_prog ? "继续阅读" : "开始阅读");
    ed_text_draw(cv, 24, base + 364, t20, ed_rgb(FQ_TEXT), "目录");
    char cnt[32];
    if (total_ch > 0) snprintf(cnt, sizeof(cnt), "共 %d 章", total_ch);
    else snprintf(cnt, sizeof(cnt), "在线目录");
    ed_text_draw_right(cv, 456, base + 367, t16, ed_rgb(FQ_MUTED), cnt);
    int cc = s.online ? ed_online_cat_count() : ed_txt_chapter_count();
    if (cc == 0) {
        if (s.cat_loading) {
            ed_text_draw_center(cv, 240, base + 396 + 14, t16, ed_rgb(FQ_MUTED), "正在加载目录…");
        } else {
            ed_fill_round_rect(cv, 24, base + 396, 432, 46, 12, ed_rgb(FQ_SOFT));
            ed_text_draw_center(cv, 240, base + 396 + 10, t16, ed_rgb(FQ_COLOR), "目录加载失败，点击重试");
        }
        return;
    }
    int last = s.online ? (online_has_progress(b) ? b->last_chapter : -1)
                        : (local_has_progress(ed_txt_filename()) ? local_saved_chapter(ed_txt_filename()) : -1);
    for (int i = 0; i < cc; i++) {
        const char *ctitle = NULL;
        bool locked = false;
        if (s.online) {
            const ed_online_chapter_t *c = ed_online_cat_get(i);
            if (!c) continue;
            ctitle = c->title;
            locked = c->locked;
        } else {
            ctitle = ed_txt_chapter_title(i);
        }
        int ry = base + 396 + i * 46;
        if (ry > ED_SCREEN_H || ry + 46 < FQ_HEADER_BOTTOM) continue;
        if (i == last) {
            ed_text_draw_ellipsis(cv, 24, ry + 10, t16, ed_rgb(FQ_COLOR), ctitle, 380);
            ed_fill_circle(cv, 448, ry + 22, 4, ed_rgb(FQ_COLOR));
        } else {
            ed_text_draw_ellipsis(cv, 24, ry + 10, t16, ed_rgb(FQ_TEXT), ctitle, locked ? 392 : 416);
        }
        if (locked) ed_icon_draw(cv, "lock", 426, ry + 12, 20, ed_rgb(0xC98A2E), 255);
        if (i < cc - 1) ed_fill_rect(cv, 24, ry + 45, 432, 1, ed_rgb(FQ_LINE));
    }
}

static void draw_catalog(ed_canvas_t *cv)
{
    const ed_font_t *t16 = f16();
    int base = FQ_HEADER_BOTTOM + 8 - s.scroll;
    const ed_online_book_t *b = s.online ? ed_online_cur() : NULL;
    if (s.online && !b) return;
    if (!s.online && !ed_txt_selected()) return;
    int cc = s.online ? ed_online_cat_count() : ed_txt_chapter_count();
    if (cc == 0) {
        if (s.online && s.cat_loading) {
            ed_text_draw_center(cv, 240, base + 34, t16, ed_rgb(FQ_MUTED), "正在加载目录…");
        } else if (s.online) {
            ed_fill_round_rect(cv, 24, base + 8, 432, 46, 14, ed_rgb(FQ_SOFT));
            ed_text_draw_center(cv, 240, base + 20, t16, ed_rgb(FQ_COLOR), "点击加载目录");
        }
        return;
    }
    int cur;
    if (s.catalog_from_reader) cur = s.chapter;
    else if (s.online) cur = online_has_progress(b) ? b->last_chapter : -1;
    else cur = local_has_progress(ed_txt_filename()) ? local_saved_chapter(ed_txt_filename()) : -1;
    for (int i = 0; i < cc; i++) {
        const char *ctitle = NULL;
        bool locked = false;
        if (s.online) {
            const ed_online_chapter_t *c = ed_online_cat_get(i);
            if (!c) continue;
            ctitle = c->title;
            locked = c->locked;
        } else {
            ctitle = ed_txt_chapter_title(i);
        }
        int ry = base + i * 48;
        if (ry > ED_SCREEN_H || ry + 48 < FQ_HEADER_BOTTOM) continue;
        if (i == cur) {
            ed_fill_round_rect(cv, 16, ry + 2, 448, 42, 10, ed_rgb(FQ_SOFT));
            ed_text_draw_ellipsis(cv, 28, ry + 12, t16, ed_rgb(FQ_COLOR), ctitle, 372);
            ed_icon_draw(cv, "bookmark", 420, ry + 11, 24, ed_rgb(FQ_COLOR), 255);
        } else {
            ed_text_draw_ellipsis(cv, 28, ry + 12, t16, ed_rgb(FQ_TEXT), ctitle, locked ? 400 : 420);
        }
        if (locked) ed_icon_draw(cv, "lock", 434, ry + 14, 20, ed_rgb(0xC98A2E), 255);
        ed_fill_rect(cv, 24, ry + 47, 432, 1, ed_rgb(FQ_LINE));
    }
    if (s.online && ed_online_cat_has_more()) {
        int ly = base + cc * 48;
        if (s.cat_loading) {
            ed_text_draw_center(cv, 240, ly + 12, t16, ed_rgb(FQ_MUTED), "正在加载更多章节…");
        } else {
            ed_fill_round_rect(cv, 60, ly + 2, 360, 42, 21, ed_rgb(FQ_SOFT));
            ed_text_draw_center(cv, 240, ly + 12, t16, ed_rgb(FQ_COLOR), "加载更多章节");
        }
    }
}

/* ---------------- reader ---------------- */

static int reader_line_height(void)
{
    const ed_font_t *font = ed_font_get(s.font_px);
    return (font ? font->line_height : 28) + (s.font_px >= 24 ? 10 : 8);
}

static void draw_reader_page(ed_canvas_t *cv)
{
    ed_color_t bg, fg, muted;
    theme_colors(&bg, &fg, &muted);
    ed_fill_rect(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H, bg);
    const ed_font_t *t16 = f16(), *font = ed_font_get(s.font_px);
    char label[140];
    if (s.cur_title && s.cur_title_len > 0) {
        int n = s.cur_title_len < 110 ? s.cur_title_len : 110;
        snprintf(label, sizeof(label), "%.*s", n, s.cur_title);
    } else {
        cur_chapter_label(s.chapter, label, sizeof(label));
    }
    ed_text_draw_ellipsis(cv, 24, ED_CONTENT_Y + 10, t16, muted, label, 432);
    int line_h = reader_line_height();
    int first = s.page_in_ch * s.lines_per_page;
    int y = s.reader_top;
    for (int i = 0; i < s.lines_per_page; i++) {
        int li = first + i;
        if (li >= s.line_count) break;
        fq_line_t *ln = &s.lines[li];
        if (ln->len > 0 && s.cur_text) {
            ed_text_draw_bytes(cv, 24 + ln->indent, y, font, fg, s.cur_text + ln->off, ln->len);
        }
        y += line_h;
    }
    int total = total_pages();
    bool last_page = (s.page_in_ch == total - 1);
    if (last_page) {
        int used = s.line_count - first;
        if (used < 0) used = 0;
        if (used > s.lines_per_page) used = s.lines_per_page;
        int end_y = s.reader_top + used * line_h;
        if (end_y + 26 <= s.reader_bottom) {
            ed_text_draw_center(cv, 240, end_y + 2, t16, muted, "本章完");
        }
        if (end_y + 70 <= s.reader_bottom) {
            int bx = 160, by = end_y + 26, bw = 160, bh = 40;
            ed_fill_round_rect(cv, bx, by, bw, bh, 20, ed_rgb(FQ_COLOR));
            ed_text_draw_center(cv, 240, by + (bh - t16->line_height) / 2, t16, ed_rgb(0xFFFFFF), "下一章");
            s.next_x = bx;
            s.next_y = by;
            s.next_w = bw;
            s.next_h = bh;
        }
    }
    int chapters = cur_total_chapters();
    if (chapters <= 0) chapters = 1;
    int pct = (s.chapter * 100 + (s.page_in_ch * 100) / total) / chapters;
    if (pct > 100) pct = 100;
    int fy = ED_CONTENT_BOTTOM - 32;
    char left[48];
    snprintf(left, sizeof(left), "第 %d/%d 页", s.page_in_ch + 1, total);
    ed_text_draw(cv, 24, fy, t16, muted, left);
    if (last_page) {
        ed_text_draw_right(cv, 456, fy, t16, ed_rgb(FQ_COLOR), "下一章");
        if (s.next_w == 0) {
            s.next_x = 356;
            s.next_y = fy - 4;
            s.next_w = 102;
            s.next_h = 30;
        }
    } else {
        char right[16];
        snprintf(right, sizeof(right), "%d%%", pct);
        ed_text_draw_right(cv, 456, fy, t16, muted, right);
    }
    int bar_y = ED_CONTENT_BOTTOM - 10;
    ed_fill_round_rect(cv, 24, bar_y, 432, 3, 1, ed_rgb(FQ_LINE));
    int bar_w = 432 * pct / 100;
    if (bar_w > 0) ed_fill_round_rect(cv, 24, bar_y, bar_w < 3 ? 3 : bar_w, 3, 1, ed_rgb(FQ_COLOR));
}

static int sheet_base_y(void)
{
    return ED_CONTENT_BOTTOM - FQ_SHEET_H;
}

static int font_stop_x(int idx)
{
    return 148 + idx * 90;
}

static void draw_settings_sheet(ed_canvas_t *cv)
{
    if (s.sheet_p <= 0) return;
    const ed_font_t *t16 = f16(), *t20 = f20();
    ed_color_t card, text, muted, line;
    theme_sheet_colors(&card, &text, &muted, &line);
    ed_color_t surface = (s.theme == 2) ? ed_rgb(0x2A2C31) : ed_rgb(0xF4F0E8);
    ed_canvas_set_clip(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H);
    ed_fill_rect_a(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H, ed_rgb(0x000000),
                   (uint8_t)(40 * s.sheet_p / 100));
    int sy = ED_CONTENT_BOTTOM - FQ_SHEET_H * s.sheet_p / 100;
    ed_fill_round_rect(cv, 0, sy, ED_SCREEN_W, FQ_SHEET_H + 28, 22, card);
    ed_text_draw(cv, 24, sy + 12, t20, text, "阅读设置");
    ed_icon_draw(cv, "close", 436, sy + 14, 22, muted, 255);
    ed_fill_rect(cv, 24, sy + 46, 432, 1, line);

    /* font size row */
    ed_text_draw(cv, 24, sy + 66, t16, muted, "字号");
    ed_fill_round_rect(cv, 88, sy + 56, 46, 36, 10, surface);
    ed_text_draw_center(cv, 111, sy + 56 + (36 - t16->line_height) / 2, t16, text, "A-");
    ed_fill_round_rect(cv, 340, sy + 56, 46, 36, 10, surface);
    ed_text_draw_center(cv, 363, sy + 56 + (36 - t16->line_height) / 2, t16, text, "A+");
    int fsz = s.font_px <= 16 ? 0 : (s.font_px <= 20 ? 1 : 2);
    int kx = font_stop_x(fsz);
    ed_fill_round_rect(cv, 148, sy + 72, 180, 4, 2, line);
    ed_fill_round_rect(cv, 148, sy + 72, kx - 148 + 2, 4, 2, ed_rgb(FQ_COLOR));
    for (int i = 0; i < 3; i++) {
        ed_fill_circle(cv, font_stop_x(i), sy + 74, i == fsz ? 6 : 3, ed_rgb(FQ_COLOR));
    }
    ed_fill_circle(cv, kx, sy + 74, 9, ed_rgb(FQ_COLOR));
    ed_fill_circle(cv, kx, sy + 74, 4, card);
    char fsv[16];
    snprintf(fsv, sizeof(fsv), "%d", s.font_px);
    ed_text_draw_right(cv, 456, sy + 66, t16, muted, fsv);

    /* background themes */
    ed_text_draw(cv, 24, sy + 112, t16, muted, "背景");
    static const int centers[4] = {112, 200, 288, 376};
    for (int i = 0; i < 4; i++) {
        int cx = centers[i];
        int cy = sy + 126;
        ed_color_t sw = ed_rgb(theme_swatch(i));
        if (i == s.theme) {
            ed_fill_circle(cv, cx, cy, 20, ed_rgb(FQ_COLOR));
            ed_fill_circle(cv, cx, cy, 17, sw);
            ed_icon_draw_center(cv, "check", cx, cy, 14, i == 2 ? ed_rgb(0xFFFFFF) : ed_rgb(0x27231E), 255);
        } else {
            ed_fill_circle(cv, cx, cy, 19, line);
            ed_fill_circle(cv, cx, cy, 17, sw);
        }
        ed_text_draw_center(cv, cx, sy + 150, t16, i == s.theme ? ed_rgb(FQ_COLOR) : muted, THEME_NAMES[i]);
    }
    ed_fill_rect(cv, 24, sy + 182, 432, 1, line);

    /* brightness row */
    ed_text_draw(cv, 24, sy + 198, t16, muted, "亮度");
    ed_icon_draw(cv, "sun", 68, sy + 195, 18, muted, 255);
    int btrack_x = 96, btrack_w = 244;
    int bratio = (s.brightness - 5) * 100 / 95;
    if (bratio < 0) bratio = 0;
    if (bratio > 100) bratio = 100;
    int bx = btrack_x + btrack_w * bratio / 100;
    ed_fill_round_rect(cv, btrack_x, sy + 206, btrack_w, 4, 2, line);
    ed_fill_round_rect(cv, btrack_x, sy + 206, bx - btrack_x + 2, 4, 2, ed_rgb(FQ_COLOR));
    ed_fill_circle(cv, bx, sy + 208, 9, ed_rgb(FQ_COLOR));
    ed_fill_circle(cv, bx, sy + 208, 4, card);
    char bpct[16];
    snprintf(bpct, sizeof(bpct), "%d%%", s.brightness);
    ed_text_draw_right(cv, 456, sy + 198, t16, muted, bpct);
    ed_canvas_reset_clip(cv);
}

static void draw_reader_chrome(ed_canvas_t *cv)
{
    const ed_font_t *t16 = f16(), *t20 = f20();
    int mp = s.menu_p;
    if (mp > 0) {
        ed_canvas_set_clip(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H);
        ed_fill_rect_a(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H, ed_rgb(0x000000),
                       (uint8_t)(65 * mp / 100));
        int ty = ED_CONTENT_Y - (100 - mp) * 58 / 100;
        ed_fill_rect(cv, 0, ty, ED_SCREEN_W, 58, ed_rgb(0x1B1B1D));
        ed_icon_draw(cv, "back", 14, ty + 17, 24, ed_rgb(0xFFFFFF), 245);
        ed_text_draw_ellipsis(cv, 50, ty + 7, t20, ed_rgb(0xFFFFFF), cur_title_text(), 366);
        char chlab[128];
        cur_chapter_label(s.chapter, chlab, sizeof(chlab));
        ed_text_draw_ellipsis(cv, 50, ty + 32, t16, ed_rgb(0x9E9EA6), chlab, 360);
        ed_icon_draw(cv, "gear", 434, ty + 17, 24, ed_rgb(0xFFFFFF), 245);

        int by = ED_CONTENT_BOTTOM - 72 * mp / 100;
        ed_fill_rect(cv, 0, by, ED_SCREEN_W, 72, ed_rgb(0x1B1B1D));
        static const char *icons[4] = {"catalog", "moon", "font", "gear"};
        static const char *labels[4] = {"目录", "夜间", "字号", "设置"};
        icons[1] = (s.theme == 2) ? "sun" : "moon";
        labels[1] = (s.theme == 2) ? "日间" : "夜间";
        for (int i = 0; i < 4; i++) {
            int cx = 60 + i * 120;
            ed_icon_draw_center(cv, icons[i], cx, by + 24, 24, ed_rgb(0xFFFFFF), 245);
            ed_text_draw_center(cv, cx, by + 42, t16, ed_rgb(0xC8C8D0), labels[i]);
        }
        ed_canvas_reset_clip(cv);
    }
    draw_settings_sheet(cv);
}

static void draw_reader(ed_canvas_t *cv)
{
    ed_color_t bg, fg, muted;
    theme_colors(&bg, &fg, &muted);
    s.next_x = s.next_y = s.next_w = s.next_h = 0;
    const ed_font_t *t16 = f16(), *t20 = f20();
    if (s.reader_loading) {
        ed_fill_rect(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H, bg);
        char label[140];
        cur_chapter_label(s.chapter, label, sizeof(label));
        ed_text_draw_ellipsis(cv, 24, ED_CONTENT_Y + 10, t16, muted, label, 432);
        char dots[20] = "正在加载章节";
        int n = (int)((s.anim_ms / 350) % 4);
        for (int i = 0; i < n; i++) strcat(dots, ".");
        ed_text_draw_center(cv, 240, 208, t20, fg, dots);
        ed_text_draw_center(cv, 240, 244, t16, muted, "番茄小说 · 在线书城");
        return;
    }
    if (s.reader_error[0]) {
        ed_fill_rect(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H, bg);
        char label[140];
        cur_chapter_label(s.chapter, label, sizeof(label));
        ed_text_draw_ellipsis(cv, 24, ED_CONTENT_Y + 10, t16, muted, label, 432);
        ed_text_draw_center(cv, 240, 148, t20, fg, "章节加载失败");
        ed_draw_wrapped(cv, 40, 186, 400, t16, muted, s.reader_error, 3, 24);
        ed_fill_round_rect(cv, 120, 290, 240, 46, 23, ed_rgb(FQ_COLOR));
        ed_text_draw_center(cv, 240, 290 + (46 - t20->line_height) / 2, t20, ed_rgb(0xFFFFFF), "重新加载");
        ed_text_draw_center(cv, 240, 356, t16, ed_rgb(FQ_COLOR), "返回详情");
        ed_text_draw_center(cv, 240, 394, t16, muted,
                            s.online ? "锁定章节可在手机网页保存 Cookie 后重试" : "请检查 TXT 文件或重新上传");
        return;
    }
    ensure_layout();
    draw_reader_page(cv);
    if (s.page_slide != 0 && s.page_ms < FQ_PAGE_MS && s.page_snap) {
        int t = (int)(s.page_ms * 1000 / FQ_PAGE_MS);
        int ease = 1000 - (1000 - t) * (1000 - t) / 1000;
        int off = ED_SCREEN_W * ease / 1000;
        if (off < 0) off = 0;
        if (off > ED_SCREEN_W) off = ED_SCREEN_W;
        if (off < ED_SCREEN_W && cv->fb) {
            int width = ED_SCREEN_W - off;
            for (int y = ED_CONTENT_Y; y < ED_CONTENT_BOTTOM; y++) {
                uint16_t *dst = cv->fb + y * ED_SCREEN_W;
                uint16_t *old = s.page_snap + y * ED_SCREEN_W;
                if (s.page_slide > 0) {
                    memcpy(dst, old + off, (size_t)width * sizeof(uint16_t));
                } else {
                    memcpy(dst + off, old, (size_t)width * sizeof(uint16_t));
                }
            }
            int seam = (s.page_slide > 0) ? width : off;
            if (seam > 0 && seam < ED_SCREEN_W) {
                ed_fill_rect_a(cv, seam - 1, ED_CONTENT_Y, 2, ED_CONTENT_H, ed_rgb(0x000000), 45);
            }
        }
        return;
    }
    draw_reader_chrome(cv);
}

/* ---------------- drawing entry ---------------- */

static void draw_header(ed_canvas_t *cv)
{
    const ed_font_t *t20 = f20();
    ed_canvas_reset_clip(cv);
    ed_fill_rect(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, FQ_HEADER_BOTTOM - ED_CONTENT_Y, ed_rgb(FQ_CARD));
    ed_fill_rect(cv, 0, FQ_HEADER_BOTTOM - 1, ED_SCREEN_W, 1, ed_rgb(FQ_LINE));
    int ty = ED_CONTENT_Y + 16;
    if (s.page == FQ_HOME) {
        ed_icon_draw(cv, "book", 20, ED_CONTENT_Y + 17, 24, ed_rgb(FQ_COLOR), 255);
        ed_text_draw(cv, 54, ty, t20, ed_rgb(FQ_TEXT), "番茄免费小说");
        ed_icon_draw(cv, "search", 436, ED_CONTENT_Y + 17, 24, ed_rgb(FQ_TEXT), 255);
    } else if (s.page == FQ_DETAIL) {
        ed_icon_draw(cv, "back", 16, ED_CONTENT_Y + 17, 24, ed_rgb(FQ_TEXT), 255);
        ed_text_draw(cv, 52, ty, t20, ed_rgb(FQ_TEXT), "书籍详情");
    } else if (s.page == FQ_CATALOG) {
        ed_icon_draw(cv, "back", 16, ED_CONTENT_Y + 17, 24, ed_rgb(FQ_TEXT), 255);
        char title[96];
        snprintf(title, sizeof(title), "目录 · %s", cur_title_text());
        ed_text_draw_ellipsis(cv, 52, ty, t20, ed_rgb(FQ_TEXT), title, 400);
    } else if (s.page == FQ_SEARCH) {
        ed_icon_draw(cv, "back", 16, ED_CONTENT_Y + 17, 24, ed_rgb(FQ_TEXT), 255);
        ed_text_draw(cv, 52, ty, t20, ed_rgb(FQ_TEXT), "搜索书籍");
        ed_text_draw_right(cv, 460, ED_CONTENT_Y + 20, f16(), ed_rgb(FQ_COLOR), "在线书城");
    }
}

static void draw_tabbar(ed_canvas_t *cv)
{
    const ed_font_t *t16 = f16();
    ed_fill_rect(cv, 0, FQ_TABBAR_Y, ED_SCREEN_W, ED_CONTENT_BOTTOM - FQ_TABBAR_Y, ed_rgb(FQ_CARD));
    ed_fill_rect(cv, 0, FQ_TABBAR_Y, ED_SCREEN_W, 1, ed_rgb(FQ_LINE));
    static const char *icons[3] = {"book", "star", "user"};
    static const char *labels[3] = {"书架", "书城", "我的"};
    for (int i = 0; i < 3; i++) {
        int cx = 80 + i * 160;
        ed_color_t c = (s.tab == i) ? ed_rgb(FQ_COLOR) : ed_rgb(0x9A958D);
        ed_icon_draw_center(cv, icons[i], cx, FQ_TABBAR_Y + 19, 22, c, 255);
        ed_text_draw_center(cv, cx, FQ_TABBAR_Y + 32, t16, c, labels[i]);
    }
    int ix = 80 + s.tab_anim * 16 - 10;
    ed_fill_round_rect(cv, ix, FQ_TABBAR_Y + 2, 20, 3, 2, ed_rgb(FQ_COLOR));
}

static void fanqie_draw(ed_canvas_t *cv)
{
    s.last_fb = cv->fb;
    ed_color_t bg = ed_rgb(FQ_BG);
    if (s.page == FQ_READER) {
        ed_color_t tbg, tfg, tmuted;
        theme_colors(&tbg, &tfg, &tmuted);
        bg = tbg;
    }
    ed_fill(cv, ed_rgb(FQ_BG));
    if (s.page == FQ_SEARCH && s.search_kb_open) {
        draw_search_keyboard(cv);
        return;
    }
    if (s.page == FQ_READER) {
        draw_reader(cv);
        return;
    }
    /* content under header */
    int clip_bottom = (s.page == FQ_HOME) ? FQ_TABBAR_Y : ED_CONTENT_BOTTOM;
    ed_canvas_set_clip(cv, 0, FQ_HEADER_BOTTOM, ED_SCREEN_W, clip_bottom - FQ_HEADER_BOTTOM);
    ed_fill_rect(cv, 0, FQ_HEADER_BOTTOM, ED_SCREEN_W, clip_bottom - FQ_HEADER_BOTTOM, bg);
    clamp_scroll();
    if (s.page == FQ_HOME) {
        if (s.tab == TAB_SHELF) draw_shelf(cv);
        else if (s.tab == TAB_STORE) draw_store(cv);
        else draw_mine(cv);
    } else if (s.page == FQ_DETAIL) {
        draw_detail(cv);
    } else if (s.page == FQ_CATALOG) {
        draw_catalog(cv);
    } else if (s.page == FQ_SEARCH) {
        draw_search(cv);
    }
    ed_canvas_set_clip(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H);
    draw_header(cv);
    if (s.page == FQ_HOME) draw_tabbar(cv);
}

/* ---------------- touch handling ---------------- */

static bool header_back(void)
{
    if (s.page == FQ_CATALOG) {
        if (s.catalog_from_reader) {
            s.page = FQ_READER;
        } else {
            s.page = FQ_DETAIL;
            s.scroll = 0;
        }
        clamp_scroll();
        ed_ui_invalidate();
        return true;
    }
    if (s.page == FQ_DETAIL) {
        s.page = FQ_HOME;
        s.tab = s.online ? TAB_STORE : TAB_SHELF;
        s.scroll = 0;
        clamp_scroll();
        ed_ui_invalidate();
        return true;
    }
    if (s.page == FQ_SEARCH) {
        s.page = FQ_HOME;
        s.tab = TAB_STORE;
        s.scroll = 0;
        clamp_scroll();
        ed_ui_invalidate();
        return true;
    }
    return false;
}

static void fq_touch(int x, int y, int phase)
{
    if (s.page == FQ_SEARCH && s.search_kb_open) {
        search_kb_touch(x, y, phase);
        return;
    }
    if (s.page == FQ_READER) {
        if (s.reader_loading) return;
        if (s.reader_error[0]) {
            if (phase == ED_TOUCH_UP) {
                if (ed_hit(x, y, 120, 290, 240, 46)) {
                    if (s.online) {
                        online_begin_chapter_load();
                    } else {
                        s.reader_error[0] = 0;
                        if (!ed_txt_load_chapter(s.chapter)) {
                            snprintf(s.reader_error, sizeof(s.reader_error), "章节读取失败");
                        } else {
                            s.layout_dirty = true;
                        }
                        ed_ui_invalidate();
                    }
                } else if (ed_hit(x, y, 140, 340, 200, 44)) {
                    s.page = FQ_DETAIL;
                    s.scroll = 0;
                    clamp_scroll();
                    ed_ui_invalidate();
                }
            }
            return;
        }
        if (s.sheet_open || s.sheet_p > 0) {
            int sy = sheet_base_y();
            if (phase == ED_TOUCH_DOWN) {
                if (y >= sy && y <= ED_CONTENT_BOTTOM) {
                    if (y >= sy + 190 && y <= sy + 232 && x >= 86 && x <= 356) {
                        s.sheet_drag = true;
                        int pct = 5 + (x - 96) * 95 / 244;
                        set_reader_brightness(pct);
                    }
                } else {
                    s.sheet_open = false;
                    s.sheet_drag = false;
                    ed_ui_invalidate();
                }
            } else if (phase == ED_TOUCH_MOVE) {
                if (s.sheet_drag) {
                    int pct = 5 + (x - 96) * 95 / 244;
                    set_reader_brightness(pct);
                }
            } else if (phase == ED_TOUCH_UP) {
                bool dragging = s.sheet_drag;
                s.sheet_drag = false;
                if (dragging) return;
                if (y < sy || y > ED_CONTENT_BOTTOM) return;
                if (y >= sy + 4 && y <= sy + 46 && x >= 414) {
                    s.sheet_open = false;
                    ed_ui_invalidate();
                    return;
                }
                if (y >= sy + 52 && y <= sy + 96) {
                    int idx = (s.font_px <= 16) ? 0 : (s.font_px <= 20 ? 1 : 2);
                    if (x >= 84 && x <= 138) {
                        change_font_size(idx - 1);
                        return;
                    }
                    if (x >= 336 && x <= 390) {
                        change_font_size(idx + 1);
                        return;
                    }
                    if (x >= 144 && x <= 336) {
                        int ni = (x - 148 + 45) / 90;
                        if (ni < 0) ni = 0;
                        if (ni > 2) ni = 2;
                        change_font_size(ni);
                        return;
                    }
                }
                if (y >= sy + 104 && y <= sy + 174) {
                    static const int centers[4] = {112, 200, 288, 376};
                    for (int i = 0; i < 4; i++) {
                        if (abs(x - centers[i]) <= 32) {
                            set_reader_theme(i);
                            return;
                        }
                    }
                }
                if (y >= sy + 190 && y <= sy + 232 && x >= 86 && x <= 356) {
                    int pct = 5 + (x - 96) * 95 / 244;
                    set_reader_brightness(pct);
                }
            }
            return;
        }
        if (s.menu_open || s.menu_p > 0) {
            if (phase == ED_TOUCH_UP) {
                if (y >= ED_CONTENT_Y && y < ED_CONTENT_Y + 58) {
                    if (x < 64) {
                        s.menu_open = false;
                        save_progress();
                        s.page = FQ_DETAIL;
                        s.scroll = 0;
                        clamp_scroll();
                    } else if (x >= 414) {
                        s.menu_open = false;
                        s.sheet_open = true;
                        s.sheet_p = 0;
                    } else {
                        s.menu_open = false;
                    }
                    ed_ui_invalidate();
                    return;
                }
                int by = ED_CONTENT_BOTTOM - 72;
                if (y >= by) {
                    int item = x / 120;
                    if (item < 0) item = 0;
                    if (item > 3) item = 3;
                    switch (item) {
                    case 0:
                        s.menu_open = false;
                        s.catalog_from_reader = true;
                        s.page = FQ_CATALOG;
                        s.scroll = s.chapter > 3 ? (s.chapter - 3) * 48 : 0;
                        clamp_scroll();
                        break;
                    case 1:
                        toggle_night_theme();
                        break;
                    case 2:
                    case 3:
                        s.menu_open = false;
                        s.sheet_open = true;
                        s.sheet_p = 0;
                        break;
                    }
                    ed_ui_invalidate();
                    return;
                }
                s.menu_open = false;
                ed_ui_invalidate();
                return;
            }
            return;
        }
        if (phase == ED_TOUCH_DOWN) {
            s.tx = x;
            s.ty = y;
            s.tdx = 0;
            s.tdy = 0;
        } else if (phase == ED_TOUCH_MOVE) {
            s.tdx = x - s.tx;
            s.tdy = y - s.ty;
        } else if (phase == ED_TOUCH_UP) {
            int dx = x - s.tx, dy = y - s.ty;
            if (abs(dx) > 54 && abs(dx) > abs(dy)) {
                if (dx < 0) reader_next_page();
                else reader_prev_page();
            } else if (abs(dx) < 14 && abs(dy) < 14) {
                if (s.next_w > 0 && ed_hit(x, y, s.next_x, s.next_y, s.next_w, s.next_h)) {
                    reader_next_chapter();
                } else if (x < 150) {
                    reader_prev_page();
                } else if (x > 330) {
                    reader_next_page();
                } else {
                    s.menu_open = true;
                    ed_ui_invalidate();
                }
            }
        }
        return;
    }

    /* header taps */
    if (y < FQ_HEADER_BOTTOM) {
        if (phase == ED_TOUCH_UP) {
            if (s.page == FQ_DETAIL || s.page == FQ_CATALOG || s.page == FQ_SEARCH) {
                if (x < 70) header_back();
            } else if (s.page == FQ_HOME && x > 400 && x < 470) {
                open_search_page();
                search_keyboard_open();
            }
        }
        return;
    }
    if (s.page == FQ_HOME && y >= FQ_TABBAR_Y) {
        if (phase == ED_TOUCH_UP) {
            int nt = x < 160 ? 0 : (x < 320 ? 1 : 2);
            if (nt != s.tab) {
                s.tab = nt;
                s.scroll = 0;
                if (nt == TAB_SHELF) ed_txt_scan();
                stop_inertia();
                clamp_scroll();
                ed_ui_invalidate();
            }
        }
        return;
    }
    /* scrollable content */
    if (phase == ED_TOUCH_DOWN) {
        s.down_x = x;
        s.down_y = y;
        s.last_y = y;
        s.down_scroll = s.scroll;
        s.moved = false;
        s.dragging = true;
        stop_inertia();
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
                s.scroll_vel = v;
            }
        }
    } else if (phase == ED_TOUCH_UP) {
        s.dragging = false;
        if (s.moved || abs(x - s.down_x) > 12) {
            s.vel_acc = 0;
            return;
        }
        stop_inertia();
        /* ---- tap dispatch ---- */
        int sub_y = (y - FQ_HEADER_BOTTOM) + s.scroll;
        if (s.page == FQ_HOME && s.tab == TAB_SHELF) {
            if (sub_y >= 6 && sub_y < 90) {
                char last_id[24] = {0};
                int last_ch = 0, last_pg = 0;
                if (last_ref(last_id, &last_ch, &last_pg)) {
                    open_online_reader(last_id, last_ch, last_pg);
                } else if (ed_txt_count() == 0) {
                    s.tab = TAB_STORE;
                    s.scroll = 0;
                    clamp_scroll();
                    ed_ui_invalidate();
                }
                return;
            }
            if (sub_y >= 136) {
                int row = (sub_y - 136) / 186;
                int col = -1;
                for (int c = 0; c < 3; c++) {
                    int cx0 = 60 + c * 128;
                    if (x >= cx0 && x < cx0 + 104) col = c;
                }
                int idx = row * 3 + col;
                int total = shelf_total();
                int online_n = ed_online_shelf_count();
                if (col >= 0 && idx >= 0 && idx < total) {
                    if (idx < online_n) {
                        const ed_online_book_t *b = ed_online_shelf_get(idx);
                        if (b) {
                            if (online_has_progress(b)) open_online_reader(b->id, b->last_chapter, b->last_page);
                            else open_online_detail(b->id);
                        }
                    } else {
                        const ed_txt_book_t *lb = ed_txt_get(idx - online_n);
                        if (lb) open_local_detail(lb->filename);
                    }
                }
            }
        } else if (s.page == FQ_HOME && s.tab == TAB_STORE) {
            store_layout_t L;
            store_layout_calc(&L);
            if (sub_y >= L.search_y && sub_y < L.search_y + 58) {
                open_search_page();
                search_keyboard_open();
                return;
            }
            if (L.offline_y >= 0 && sub_y >= L.offline_y && sub_y < L.offline_y + 86) {
                ed_ui_launch("wireless", NULL, "wifi");
                return;
            }
            {
                const char *items[HOT_COUNT];
                for (int i = 0; i < HOT_COUNT; i++) items[i] = HOT_KEYWORDS[i];
                int hit = chip_flow_hit(x, sub_y, 20, L.hot_y, 416, items, HOT_COUNT);
                if (hit >= 0) {
                    start_search(HOT_KEYWORDS[hit]);
                    return;
                }
            }
            if (L.hist_y >= 0) {
                char hist[6][48];
                int hn = load_history(hist);
                const char *items[6];
                for (int i = 0; i < hn; i++) items[i] = hist[i];
                int hit = chip_flow_hit(x, sub_y, 20, L.hist_y, 416, items, hn);
                if (hit >= 0) {
                    start_search(hist[hit]);
                    return;
                }
            }
            int rn = ed_online_result_count();
            if (rn > 0 && sub_y >= L.res_y && sub_y < L.res_y + rn * 100) {
                int idx = (sub_y - L.res_y) / 100;
                if (idx >= 0 && idx < rn) open_result(idx);
                return;
            }
        } else if (s.page == FQ_HOME && s.tab == TAB_MINE) {
            if (sub_y >= 178 && sub_y < 322) {
                int row = (sub_y - 178) / 48;
                if (row == 0) {
                    set_reader_theme((s.theme + 1) % 4);
                    ed_ui_toast("阅读主题已切换");
                } else if (row == 1) {
                    int idx = (s.font_px <= 16) ? 0 : (s.font_px <= 20 ? 1 : 2);
                    static const int sizes[3] = {16, 20, 24};
                    s.font_px = sizes[(idx + 1) % 3];
                    ed_prefs_set_int("fq_font", s.font_px);
                    s.layout_dirty = true;
                    ed_ui_toast("正文字号已切换");
                } else if (row == 2) {
                    ed_prefs_set_int("fq_last_book", -1);
                    ed_prefs_set("fq_last_id", "");
                    ed_online_shelf_clear_progress();
                    ed_ui_toast("已清除全部阅读进度");
                }
                ed_ui_invalidate();
            }
        } else if (s.page == FQ_DETAIL) {
            if (sub_y >= 300 && sub_y < 348) {
                if (x >= 24 && x < 232) {
                    s.catalog_from_reader = false;
                    s.page = FQ_CATALOG;
                    s.scroll = 0;
                    clamp_scroll();
                    ed_ui_invalidate();
                } else if (x >= 248 && x < 456) {
                    if (s.online) {
                        const ed_online_book_t *b = ed_online_cur();
                        if (b) {
                            if (online_has_progress(b)) open_online_reader(b->id, b->last_chapter, b->last_page);
                            else open_online_reader(b->id, 0, 0);
                        }
                    } else if (ed_txt_selected()) {
                        const char *fn = ed_txt_filename();
                        bool hp = local_has_progress(fn);
                        open_local_reader(fn, hp ? local_saved_chapter(fn) : 0, hp ? local_saved_page(fn) : 0);
                    }
                }
                return;
            }
            if (s.online) {
                int cc = ed_online_cat_count();
                if (cc == 0) {
                    if (sub_y >= 396 && sub_y < 450 && !s.cat_loading) {
                        s.cat_loading = true;
                        ed_ui_request_net(ED_NET_OPEN_BOOK, s.book_id, 0);
                        ed_ui_invalidate();
                    }
                } else if (sub_y >= 396) {
                    int idx = (sub_y - 396) / 46;
                    if (idx >= 0 && idx < cc) open_online_reader(s.book_id, idx, 0);
                }
            } else if (sub_y >= 396) {
                int idx = (sub_y - 396) / 46;
                if (idx >= 0 && idx < ed_txt_chapter_count()) {
                    open_local_reader(ed_txt_filename(), idx, 0);
                }
            }
        } else if (s.page == FQ_CATALOG) {
            if (!s.online) {
                if (sub_y >= 8) {
                    int idx = (sub_y - 8) / 48;
                    if (idx >= 0 && idx < ed_txt_chapter_count()) {
                        open_local_reader(ed_txt_filename(), idx, 0);
                    }
                }
                return;
            }
            int cc = ed_online_cat_count();
            if (cc == 0) {
                if (!s.cat_loading) {
                    s.cat_loading = true;
                    ed_ui_request_net(ED_NET_MORE, s.book_id, ed_online_cat_next_page());
                    ed_ui_invalidate();
                }
                return;
            }
            if (sub_y >= 8) {
                int idx = (sub_y - 8) / 48;
                if (idx >= 0 && idx < cc) {
                    open_online_reader(s.book_id, idx, 0);
                    return;
                }
                if (ed_online_cat_has_more()) {
                    int ly = 8 + cc * 48;
                    if (sub_y >= ly && sub_y < ly + 50 && !s.cat_loading) {
                        s.cat_loading = true;
                        ed_ui_request_net(ED_NET_MORE, s.book_id, ed_online_cat_next_page());
                        ed_ui_invalidate();
                    }
                }
            }
        } else if (s.page == FQ_SEARCH) {
            search_layout_t L;
            search_layout_calc(&L);
            if (sub_y >= L.input_y && sub_y < L.input_y + 52) {
                search_keyboard_open();
                return;
            }
            if (s.search_state == SEARCH_LOADING) {
                /* only chips below are tappable */
            } else if (s.search_state == SEARCH_ERROR) {
                if (sub_y >= L.status_y + 96 && sub_y < L.status_y + 132 && x >= 150 && x < 330) {
                    start_search(s.query);
                    return;
                }
            } else if (s.search_state == SEARCH_DONE && L.res_y >= 0) {
                if (sub_y >= L.res_y && sub_y < L.res_y + L.res_count * 100) {
                    int idx = (sub_y - L.res_y) / 100;
                    if (idx >= 0 && idx < L.res_count) {
                        open_result(idx);
                        return;
                    }
                }
            }
            {
                const char *items[HOT_COUNT];
                for (int i = 0; i < HOT_COUNT; i++) items[i] = HOT_KEYWORDS[i];
                int hit = chip_flow_hit(x, sub_y, 20, L.hot_y, 416, items, HOT_COUNT);
                if (hit >= 0) {
                    start_search(HOT_KEYWORDS[hit]);
                    return;
                }
            }
            if (L.hist_y >= 0) {
                char hist[6][48];
                int hn = load_history(hist);
                const char *items[6];
                for (int i = 0; i < hn; i++) items[i] = hist[i];
                int hit = chip_flow_hit(x, sub_y, 20, L.hist_y, 416, items, hn);
                if (hit >= 0) {
                    start_search(hist[hit]);
                    return;
                }
            }
        }
    }
}

static void fanqie_tick(uint32_t dt)
{
    bool anim = false;
    s.anim_ms += dt;
    int target = s.tab * 10;
    if (s.tab_anim != target) {
        int step = (int)(dt / 12);
        if (step < 1) step = 1;
        if (s.tab_anim < target) {
            s.tab_anim += step;
            if (s.tab_anim > target) s.tab_anim = target;
        } else {
            s.tab_anim -= step;
            if (s.tab_anim < target) s.tab_anim = target;
        }
        anim = true;
    }
    int mtarget = (s.menu_open && !s.sheet_open) ? 100 : 0;
    if (s.menu_p != mtarget) {
        int step = (int)(dt * 100 / 160);
        if (step < 4) step = 4;
        if (s.menu_p < mtarget) {
            s.menu_p += step;
            if (s.menu_p > mtarget) s.menu_p = mtarget;
        } else {
            s.menu_p -= step;
            if (s.menu_p < mtarget) s.menu_p = mtarget;
        }
        anim = true;
    }
    int starget = s.sheet_open ? 100 : 0;
    if (s.sheet_p != starget) {
        int step = (int)(dt * 100 / 160);
        if (step < 4) step = 4;
        if (s.sheet_p < starget) {
            s.sheet_p += step;
            if (s.sheet_p > starget) s.sheet_p = starget;
        } else {
            s.sheet_p -= step;
            if (s.sheet_p < starget) s.sheet_p = starget;
        }
        anim = true;
    }
    if (s.page_slide != 0 && s.page_ms < FQ_PAGE_MS) {
        if (!s.reader_loading) {
            s.page_ms += dt;
            if (s.page_ms >= FQ_PAGE_MS) {
                s.page_ms = FQ_PAGE_MS;
                s.page_slide = 0;
            }
        }
        anim = true;
    }
    if (s.reader_loading || (s.page == FQ_SEARCH && s.search_state == SEARCH_LOADING)) anim = true;
    if (s.page == FQ_HOME && s.tab == TAB_SHELF) {
        s.shelf_scan_ms += dt;
        if (s.shelf_scan_ms >= 1500) {
            s.shelf_scan_ms = 0;
            int before = shelf_total();
            ed_txt_scan();
            if (shelf_total() != before) {
                clamp_scroll();
                anim = true;
            }
        }
    }
    if (!s.dragging && s.scroll_vel != 0) {
        s.vel_acc += (int)dt;
        while (s.vel_acc >= 16) {
            s.vel_acc -= 16;
            int prev = s.scroll;
            s.scroll += s.scroll_vel;
            if (s.scroll < 0) {
                s.scroll = 0;
                s.scroll_vel = 0;
            } else if (s.scroll > s.max_scroll) {
                s.scroll = s.max_scroll;
                s.scroll_vel = 0;
            }
            s.scroll_vel = s.scroll_vel * 86 / 100;
            if (abs(s.scroll_vel) < 1) s.scroll_vel = 0;
            if (s.scroll != prev) anim = true;
        }
    }
    if (anim) ed_ui_invalidate();
}

static void fanqie_enter(const ed_app_t *app, const char *arg)
{
    (void)app;
    s.font_px = ed_prefs_get_int("fq_font", 20);
    if (s.font_px != 16 && s.font_px != 20 && s.font_px != 24) s.font_px = 20;
    s.theme = ed_prefs_get_int("fq_theme", 0);
    if (s.theme < 0 || s.theme > 3) s.theme = 0;
    s.light_theme = ed_prefs_get_int("fq_light_theme", s.theme == 2 ? 0 : s.theme);
    if (s.light_theme < 0 || s.light_theme > 3 || s.light_theme == 2) s.light_theme = 0;
    s.brightness = ed_sys.get_brightness ? ed_sys.get_brightness() : 80;
    if (s.brightness < 5) s.brightness = 5;
    if (s.brightness > 100) s.brightness = 100;
    s.page = FQ_HOME;
    s.tab = TAB_SHELF;
    s.scroll = 0;
    s.menu_open = false;
    s.menu_p = 0;
    s.sheet_open = false;
    s.sheet_p = 0;
    s.sheet_drag = false;
    s.tab_anim = 0;
    s.scroll_vel = 0;
    s.vel_acc = 0;
    s.anim_ms = 0;
    s.page_slide = 0;
    s.page_ms = FQ_PAGE_MS;
    s.online = true;
    s.local_file[0] = 0;
    s.shelf_scan_ms = 0;
    s.chapter = 0;
    s.page_in_ch = 0;
    s.layout_dirty = true;
    ed_txt_scan();
    s.dragging = false;
    s.cat_loading = false;
    s.reader_loading = false;
    s.reader_error[0] = 0;
    s.query[0] = 0;
    s.search_kb_open = false;
    s.py[0] = 0;
    s.cand_page = 0;
    s.kb_layer = 0;
    s.search_state = SEARCH_IDLE;
    const char *kw = ed_online_keyword();
    if (kw && kw[0]) snprintf(s.query, sizeof(s.query), "%s", kw);
    s.enter_time = time(NULL);
    if (arg && strcmp(arg, "search") == 0) {
        s.page = FQ_SEARCH;
        s.tab = TAB_STORE;
        s.search_state = ed_online_result_count() > 0 ? SEARCH_DONE : SEARCH_IDLE;
        s.scroll = 0;
    } else if (arg && strcmp(arg, "continue") == 0) {
        char last_id[24] = {0};
        int last_ch = 0, last_pg = 0;
        if (last_ref(last_id, &last_ch, &last_pg)) {
            open_online_reader(last_id, last_ch, last_pg);
        } else {
            s.tab = TAB_STORE;
        }
    }
    clamp_scroll();
    ed_ui_invalidate();
}

static void fanqie_exit(void)
{
    if (s.page == FQ_READER) save_progress();
    if (s.in_reader_timing) {
        time_t now = time(NULL);
        if (now > s.reader_start) {
            int mins = ed_prefs_get_int("fq_read_min", 0) + (int)((now - s.reader_start) / 60);
            ed_prefs_set_int("fq_read_min", mins);
        }
        s.in_reader_timing = false;
    }
    /* 离开番茄应用时释放排版行缓存与翻页快照，重新进入时按需重建 */
    if (s.lines) { free(s.lines); s.lines = NULL; }
    s.line_count = 0;
    s.line_cap = 0;
    s.layout_dirty = true;
    if (s.page_snap) {
#ifdef ESP_PLATFORM
        heap_caps_free(s.page_snap);
#else
        free(s.page_snap);
#endif
        s.page_snap = NULL;
    }
    s.last_fb = NULL;
    s.page_slide = 0;
    s.page_ms = 0;
    s.menu_open = false;
    s.sheet_open = false;
    s.search_kb_open = false;
    s.py[0] = 0;
}

static bool fanqie_back(void)
{
    stop_inertia();
    if (s.page == FQ_SEARCH && s.search_kb_open) {
        search_keyboard_close();
        return true;
    }
    if (s.page == FQ_READER) {
        if (s.sheet_open) {
            s.sheet_open = false;
            ed_ui_invalidate();
            return true;
        }
        if (s.menu_open) {
            s.menu_open = false;
            ed_ui_invalidate();
            return true;
        }
        save_progress();
        s.page = FQ_DETAIL;
        s.scroll = 0;
        clamp_scroll();
        ed_ui_invalidate();
        return true;
    }
    if (s.page == FQ_CATALOG) {
        s.page = s.catalog_from_reader ? FQ_READER : FQ_DETAIL;
        s.scroll = 0;
        clamp_scroll();
        ed_ui_invalidate();
        return true;
    }
    if (s.page == FQ_SEARCH) {
        s.page = FQ_HOME;
        s.tab = TAB_STORE;
        s.scroll = 0;
        clamp_scroll();
        ed_ui_invalidate();
        return true;
    }
    if (s.page == FQ_DETAIL) {
        s.page = FQ_HOME;
        s.tab = s.online ? TAB_STORE : TAB_SHELF;
        s.scroll = 0;
        clamp_scroll();
        ed_ui_invalidate();
        return true;
    }
    if (s.tab != TAB_SHELF) {
        s.tab = TAB_SHELF;
        s.scroll = 0;
        clamp_scroll();
        ed_ui_invalidate();
        return true;
    }
    return false;
}

const ed_app_ui_t ed_ui_fanqie = {
    .id = "fanqie",
    .enter = fanqie_enter,
    .exit = fanqie_exit,
    .draw = fanqie_draw,
    .touch = fq_touch,
    .tick = fanqie_tick,
    .back = fanqie_back,
};
