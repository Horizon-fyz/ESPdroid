/* 番茄免费小说 — 兼容执行器（com.dragon.read，番茄阅读引擎）
   在线书城通过 ESP32-S31 Wi-Fi 搜索小说、加载目录并在线阅读，同时保留本地公版书籍。 */
#include "ed_ui.h"

#include "ed_apps.h"
#include "ed_books.h"
#include "ed_online.h"
#include "ed_sys.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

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
    int book;
    char book_id[24];
    int chapter;
    int page_in_ch;
    bool menu_open;
    int font_px;
    int theme;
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
    int layout_book, layout_chapter, layout_font;
    bool layout_online;
    char layout_id[24];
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

static void theme_colors(ed_color_t *bg, ed_color_t *fg, ed_color_t *muted)
{
    if (s.theme == 2) {
        *bg = ed_rgb(0x121214);
        *fg = ed_rgb(0xC8C7C4);
        *muted = ed_rgb(0x74726D);
    } else if (s.theme == 1) {
        *bg = ed_rgb(0xF4EAD8);
        *fg = ed_rgb(0x3A2F24);
        *muted = ed_rgb(0x8B7B67);
    } else {
        *bg = ed_rgb(0xFBFAF8);
        *fg = ed_rgb(0x1E1D1B);
        *muted = ed_rgb(0x8A857E);
    }
}

/* ---------------- progress helpers ---------------- */

static int local_saved_chapter(int book)
{
    char k[32];
    snprintf(k, sizeof(k), "fq_ch_%d", book);
    int ch = ed_prefs_get_int(k, 0);
    const ed_book_t *b = ed_books_get(book);
    if (b && ch >= b->chapter_count) ch = 0;
    if (ch < 0) ch = 0;
    return ch;
}

static int local_saved_page(int book)
{
    char k[32];
    snprintf(k, sizeof(k), "fq_page_%d", book);
    int p = ed_prefs_get_int(k, 0);
    return p < 0 ? 0 : p;
}

static bool local_has_progress(int book)
{
    const char *ref = ed_prefs_get("fq_last_id", "");
    if (ref[0] == 'o' && ref[1] == ':') return false;
    if (ref[0] == 'l' && ref[1] == ':') {
        char lb[24];
        snprintf(lb, sizeof(lb), "l:%d", book);
        return strcmp(ref, lb) == 0;
    }
    return ed_prefs_get_int("fq_last_book", -1) == book;
}

static bool online_has_progress(const ed_online_book_t *b)
{
    return b && b->last_chapter >= 0;
}

static void save_progress(void)
{
    if (s.online) {
        ed_online_shelf_set_progress(s.book_id, s.chapter, s.page_in_ch < 0 ? 0 : s.page_in_ch);
        char ref[40];
        snprintf(ref, sizeof(ref), "o:%s", s.book_id);
        ed_prefs_set("fq_last_id", ref);
    } else {
        char k[32];
        snprintf(k, sizeof(k), "fq_ch_%d", s.book);
        ed_prefs_set_int(k, s.chapter);
        snprintf(k, sizeof(k), "fq_page_%d", s.book);
        ed_prefs_set_int(k, s.page_in_ch < 0 ? 0 : s.page_in_ch);
        ed_prefs_set_int("fq_last_book", s.book);
        char ref[24];
        snprintf(ref, sizeof(ref), "l:%d", s.book);
        ed_prefs_set("fq_last_id", ref);
    }
}

/* Resolve the "continue reading" reference. Returns 1 online, 0 local, -1 none. */
static int last_ref(char *id_out, int *local_idx, int *ch_out, int *pg_out)
{
    const char *ref = ed_prefs_get("fq_last_id", "");
    if (ref[0] == 'o' && ref[1] == ':') {
        snprintf(id_out, 24, "%s", ref + 2);
        int idx = ed_online_shelf_find(id_out);
        if (idx < 0) return -1;
        const ed_online_book_t *b = ed_online_shelf_get(idx);
        *ch_out = (b && b->last_chapter >= 0) ? b->last_chapter : 0;
        *pg_out = b ? b->last_page : 0;
        return 1;
    }
    if (ref[0] == 'l' && ref[1] == ':') {
        int idx = atoi(ref + 2);
        if (idx < 0 || idx >= ed_books_count()) return -1;
        *local_idx = idx;
        *ch_out = local_saved_chapter(idx);
        *pg_out = local_saved_page(idx);
        return 0;
    }
    int lbk = ed_prefs_get_int("fq_last_book", -1);
    if (lbk >= 0 && lbk < ed_books_count()) {
        *local_idx = lbk;
        *ch_out = local_saved_chapter(lbk);
        *pg_out = local_saved_page(lbk);
        return 0;
    }
    return -1;
}

/* ---------------- current book helpers ---------------- */

static int cur_total_chapters(void)
{
    if (s.online) {
        const ed_online_book_t *b = ed_online_cur();
        if (!b) return 0;
        int t = b->chapter_total;
        if (t <= 0) t = ed_online_cat_count();
        return t;
    }
    const ed_book_t *bk = ed_books_get(s.book);
    return bk ? bk->chapter_count : 0;
}

static const char *cur_title_text(void)
{
    if (s.online) {
        const ed_online_book_t *b = ed_online_cur();
        return b ? b->title : "";
    }
    const ed_book_t *bk = ed_books_get(s.book);
    return bk ? bk->title : "";
}

static void cur_chapter_label(int ch, char *out, int outsz)
{
    if (s.online) {
        const ed_online_chapter_t *c = ed_online_cat_get(ch);
        if (c && c->title[0]) {
            snprintf(out, outsz, "%s", c->title);
            return;
        }
        snprintf(out, outsz, "第 %d 章", ch + 1);
        return;
    }
    const char *ct = NULL;
    int ctl = 0;
    if (ed_books_chapter(s.book, ch, &ct, &ctl, NULL, NULL) && ct && ctl > 0) {
        int n = ctl < 110 ? ctl : 110;
        snprintf(out, outsz, "%.*s", n, ct);
        return;
    }
    snprintf(out, outsz, "第 %d 回", ch + 1);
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
        s.cur_title_len = (int)strlen(s.cur_title);
        s.cur_text = ed_online_text();
        s.cur_text_len = (int)strlen(s.cur_text);
    } else {
        ed_books_chapter(s.book, s.chapter, &s.cur_title, &s.cur_title_len, &s.cur_text, &s.cur_text_len);
    }
    s.line_count = 0;
    int margin = 22;
    int max_w = ED_SCREEN_W - margin * 2;
    int line_h = (font ? font->line_height : 28) + 6;
    s.reader_top = ED_CONTENT_Y + 34;
    s.reader_bottom = ED_CONTENT_BOTTOM - 28;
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
    s.layout_book = s.book;
    s.layout_chapter = s.chapter;
    s.layout_font = s.font_px;
    s.layout_online = s.online;
    snprintf(s.layout_id, sizeof(s.layout_id), "%s", s.book_id);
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
    bool id_changed = s.online ? strcmp(s.layout_id, s.book_id) != 0 : false;
    if (s.layout_dirty || s.layout_online != s.online || id_changed || s.layout_book != s.book ||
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
    s.layout_dirty = true;
    s.page_slide = 0;
    s.page_ms = 150;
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

static void open_search_page(void)
{
    stop_inertia();
    s.page = FQ_SEARCH;
    s.scroll = 0;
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
            }
            ed_ui_invalidate();
        }
    }
}

/* ---------------- reader navigation ---------------- */

static void open_reader_at(int book, int chapter, int page)
{
    s.online = false;
    s.book = book;
    s.chapter = chapter;
    s.page_in_ch = page;
    s.page = FQ_READER;
    s.menu_open = false;
    s.menu_p = 0;
    s.layout_dirty = true;
    s.page_slide = 0;
    s.page_ms = 150;
    s.reader_loading = false;
    s.reader_error[0] = 0;
    ensure_layout();
    save_progress();
    if (!s.in_reader_timing) {
        s.in_reader_timing = true;
        s.reader_start = time(NULL);
    }
    ed_ui_invalidate();
}

static void open_reader_saved(int book)
{
    open_reader_at(book, local_saved_chapter(book), local_saved_page(book));
}

static void reader_goto_chapter(int ch, int page)
{
    s.chapter = ch;
    s.page_in_ch = page;
    s.layout_dirty = true;
    s.menu_open = false;
    s.page_slide = 0;
    s.page_ms = 150;
    stop_inertia();
    if (s.online) {
        save_progress();
        online_begin_chapter_load();
    } else {
        ensure_layout();
        save_progress();
    }
    ed_ui_invalidate();
}

static void reader_next_page(void)
{
    if (s.online && (s.reader_loading || s.reader_error[0])) return;
    ensure_layout();
    int total = total_pages();
    if (s.page_in_ch + 1 < total) {
        s.page_in_ch++;
        slide_page(1);
        save_progress();
        ed_ui_invalidate();
    } else if (s.chapter + 1 < cur_total_chapters()) {
        reader_goto_chapter(s.chapter + 1, 0);
    } else {
        ed_ui_toast(s.online ? "已经是最后一章了" : "已经是最后一回了");
    }
}

static void reader_prev_page(void)
{
    if (s.online && (s.reader_loading || s.reader_error[0])) return;
    ensure_layout();
    if (s.page_in_ch > 0) {
        s.page_in_ch--;
        slide_page(-1);
        save_progress();
        ed_ui_invalidate();
    } else if (s.chapter > 0) {
        reader_goto_chapter(s.chapter - 1, s.online ? 0 : -1);
    } else {
        ed_ui_toast(s.online ? "已经是第一章了" : "已经是第一回了");
    }
}

static void reader_next_chapter(void)
{
    if (s.online && s.reader_loading) return;
    if (s.chapter + 1 >= cur_total_chapters()) {
        ed_ui_toast(s.online ? "已经是最后一章了" : "已经是最后一回了");
        return;
    }
    reader_goto_chapter(s.chapter + 1, 0);
}

static void reader_prev_chapter(void)
{
    if (s.online && s.reader_loading) return;
    if (s.chapter <= 0) {
        ed_ui_toast(s.online ? "已经是第一章了" : "已经是第一回了");
        return;
    }
    reader_goto_chapter(s.chapter - 1, 0);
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
    return ed_online_shelf_count() + ed_books_count();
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
    int last_local = -1, last_ch = 0, last_pg = 0;
    int last_kind = last_ref(last_id, &last_local, &last_ch, &last_pg);
    /* continue card */
    int card_y = FQ_HEADER_BOTTOM + 6 - s.scroll;
    if (last_kind == 1) {
        const ed_online_book_t *b = NULL;
        int idx = ed_online_shelf_find(last_id);
        if (idx >= 0) b = ed_online_shelf_get(idx);
        if (b) {
            uint32_t ctop = FQ_COLOR, cbot = FQ_COLOR_DARK;
            ed_online_colors(b->id, &ctop, &cbot);
            ed_fill_round_rect(cv, 16, card_y, 448, 84, 14, ed_rgb(FQ_CARD));
            ed_stroke_round_rect(cv, 16, card_y, 448, 84, 14, 1, ed_rgb(FQ_LINE), 255);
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
            goto shelf_section;
        }
    }
    if (last_kind == 0 && last_local >= 0) {
        const ed_book_t *bk = ed_books_get(last_local);
        if (bk) {
            int ch = last_ch;
            ed_fill_round_rect(cv, 16, card_y, 448, 84, 14, ed_rgb(FQ_CARD));
            ed_stroke_round_rect(cv, 16, card_y, 448, 84, 14, 1, ed_rgb(FQ_LINE), 255);
            ed_draw_cover(cv, 28, card_y + 10, 48, 64, 8, bk->color_top, bk->color_bottom, bk->title, NULL, false);
            ed_text_draw(cv, 90, card_y + 8, t16, ed_rgb(FQ_COLOR), "继续阅读");
            ed_text_draw_ellipsis(cv, 90, card_y + 26, t20, ed_rgb(FQ_TEXT), bk->title, 200);
            const char *ct = NULL;
            int ctl = 0;
            char sub[128] = "";
            if (ed_books_chapter(last_local, ch, &ct, &ctl, NULL, NULL) && ct && ctl > 0) {
                int n = ctl < 40 ? ctl : 40;
                snprintf(sub, sizeof(sub), "第 %d 回  %.*s", ch + 1, n, ct);
            }
            ed_text_draw_ellipsis(cv, 250, card_y + 28, t16, ed_rgb(FQ_MUTED), sub, 190);
            int total = bk->chapter_count > 0 ? bk->chapter_count : 1;
            int pct = (ch + 1) * 100 / total;
            if (pct > 100) pct = 100;
            ed_fill_round_rect(cv, 90, card_y + 62, 240, 4, 2, ed_rgb(FQ_TRACK));
            ed_fill_round_rect(cv, 90, card_y + 62, 240 * pct / 100 + 2, 4, 2, ed_rgb(FQ_COLOR));
            char pt[24];
            snprintf(pt, sizeof(pt), "%d%%", pct);
            ed_text_draw(cv, 340, card_y + 52, t16, ed_rgb(FQ_MUTED), pt);
            ed_icon_draw(cv, "arrow_right", 414, card_y + 30, 24, ed_rgb(0xB0AAA0), 255);
            goto shelf_section;
        }
    }
    ed_fill_round_rect(cv, 16, card_y, 448, 84, 14, ed_rgb(FQ_CARD));
    ed_stroke_round_rect(cv, 16, card_y, 448, 84, 14, 1, ed_rgb(FQ_LINE), 255);
    ed_text_draw(cv, 36, card_y + 16, t20, ed_rgb(FQ_TEXT), "还没有在线收藏");
    ed_text_draw(cv, 36, card_y + 46, t16, ed_rgb(FQ_MUTED), "去书城搜索一本想读的小说");
    ed_text_draw_right(cv, 428, card_y + 30, t16, ed_rgb(FQ_COLOR), "去书城");
    ed_icon_draw(cv, "arrow_right", 436, card_y + 26, 24, ed_rgb(FQ_COLOR), 255);

shelf_section:;
    int sec_y = FQ_HEADER_BOTTOM + 104 - s.scroll;
    ed_text_draw(cv, 20, sec_y, t20, ed_rgb(FQ_TEXT), "我的书架");
    char cnt[32];
    snprintf(cnt, sizeof(cnt), "共 %d 本", shelf_total());
    ed_text_draw_right(cv, 460, sec_y + 3, t16, ed_rgb(FQ_MUTED), cnt);
    int oc = ed_online_shelf_count();
    int total = shelf_total();
    int base_y = FQ_HEADER_BOTTOM + 136 - s.scroll;
    if (total == 0) {
        ed_text_draw_center(cv, 240, base_y + 80, t16, ed_rgb(FQ_MUTED), "书架空空的，去书城搜索一本小说吧");
        return;
    }
    for (int i = 0; i < total; i++) {
        int col = i % 3, row = i / 3;
        int x = 60 + col * 128;
        int y = base_y + row * 186;
        if (y > ED_SCREEN_H || y + 186 < FQ_HEADER_BOTTOM) continue;
        ed_fill_round_rect_a(cv, x + 2, y + 4, 104, 140, 10, ed_rgb(0x000000), 18);
        if (i < oc) {
            const ed_online_book_t *b = ed_online_shelf_get(i);
            if (!b) continue;
            uint32_t ctop = FQ_COLOR, cbot = FQ_COLOR_DARK;
            ed_online_colors(b->id, &ctop, &cbot);
            ed_draw_cover(cv, x, y, 104, 140, 10, ctop, cbot, b->title, b->author, true);
            ed_text_draw_ellipsis(cv, x + 4, y + 145, t16, ed_rgb(FQ_TEXT), b->title, 96);
            char pg[32];
            if (online_has_progress(b)) {
                int pct = (b->last_chapter + 1) * 100 / (b->chapter_total > 0 ? b->chapter_total : 1);
                if (pct > 100) pct = 100;
                snprintf(pg, sizeof(pg), "已读 %d%%", pct);
                int mw = ed_text_width(t16, pg);
                ed_text_draw(cv, x + (104 - mw) / 2, y + 166, t16, ed_rgb(FQ_COLOR), pg);
            } else {
                ed_text_draw_center(cv, x + 52, y + 166, t16, ed_rgb(FQ_MUTED), "未阅读");
            }
        } else {
            int idx = i - oc;
            const ed_book_t *bk = ed_books_get(idx);
            if (!bk) continue;
            ed_draw_cover(cv, x, y, 104, 140, 10, bk->color_top, bk->color_bottom, bk->title, bk->author, true);
            ed_text_draw_ellipsis(cv, x + 4, y + 145, t16, ed_rgb(FQ_TEXT), bk->title, 96);
            if (local_has_progress(idx)) {
                int ch = local_saved_chapter(idx);
                int pct = (ch + 1) * 100 / (bk->chapter_count > 0 ? bk->chapter_count : 1);
                if (pct > 100) pct = 100;
                char pg[32];
                snprintf(pg, sizeof(pg), "已读 %d%%", pct);
                int mw = ed_text_width(t16, pg);
                ed_text_draw(cv, x + (104 - mw) / 2, y + 166, t16, ed_rgb(FQ_COLOR), pg);
            } else {
                ed_text_draw_center(cv, x + 52, y + 166, t16, ed_rgb(FQ_MUTED), "未阅读");
            }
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
    int local_title_y, local_y;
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
    L->local_title_y = y;
    y += 30;
    L->local_y = y;
    y += ed_books_count() * 92 + 8;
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

static void draw_local_row(ed_canvas_t *cv, int y, int idx)
{
    const ed_font_t *t16 = f16(), *t20 = f20(), *t24 = f24();
    const ed_book_t *bk = ed_books_get(idx);
    if (!bk) return;
    ed_draw_cover(cv, 20, y + 8, 58, 80, 8, bk->color_top, bk->color_bottom, bk->title, NULL, false);
    ed_text_draw_ellipsis(cv, 94, y + 6, t20, ed_rgb(FQ_TEXT), bk->title, 190);
    draw_chip(cv, 94 + ed_text_width(t20, bk->title) + 10, y + 8, bk->category, ed_rgb(FQ_COLOR), ed_rgb(FQ_SOFT));
    char sub[96];
    snprintf(sub, sizeof(sub), "%s · %d 回", bk->author, bk->chapter_count);
    ed_text_draw(cv, 94, y + 36, t16, ed_rgb(FQ_MUTED), sub);
    ed_text_draw_ellipsis(cv, 94, y + 60, t16, ed_rgb(0x6A655E), bk->intro, 366);
    ed_fill_rect(cv, 94, y + 90, 370, 1, ed_rgb(FQ_LINE));
    (void)t24;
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

    /* local public domain books */
    ed_text_draw(cv, 20, base + L.local_title_y, t20, ed_rgb(FQ_TEXT), "本地公版经典");
    for (int i = 0; i < ed_books_count(); i++) {
        draw_local_row(cv, base + L.local_y + i * 92, i);
    }
}

/* ---------------- home: mine / 我的 ---------------- */

static int mine_content_height(void)
{
    return 6 + 84 + 12 + 92 + 12 + 64 + 12 + 144 + 12 + 116 + 16;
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

    /* network card (primary action) */
    y += 84 + 12;
    ed_fill_round_rect(cv, 16, y, 448, 92, 14, ed_rgb(FQ_CARD));
    ed_stroke_round_rect(cv, 16, y, 448, 92, 14, 1, ed_rgb(FQ_LINE), 255);
    bool sta = ed_online_online();
    const char *ssid = (ed_sys.sta_ssid && ed_sys.sta_ssid()) ? ed_sys.sta_ssid() : "";
    const char *ip = (ed_sys.sta_ip && ed_sys.sta_ip()) ? ed_sys.sta_ip() : "";
    ed_text_draw(cv, 32, y + 12, t16, ed_rgb(FQ_MUTED), "网络与书城");
    ed_fill_circle(cv, 38, y + 50, 4, ed_rgb(sta ? 0x1E8E5A : 0xBFB9B0));
    ed_text_draw(cv, 52, y + 36, t20, ed_rgb(FQ_TEXT), sta ? "家庭 Wi-Fi 已连接" : "未连接家庭 Wi-Fi");
    char sub[128];
    if (sta) snprintf(sub, sizeof(sub), "%s · %s", ssid[0] ? ssid : "Wi-Fi", ip[0] ? ip : "");
    else snprintf(sub, sizeof(sub), "点击选择网络并输入密码连接");
    ed_text_draw_ellipsis(cv, 32, y + 64, t16, ed_rgb(FQ_MUTED), sub, 370);
    ed_icon_draw(cv, "arrow_right", 444, y + 34, 24, ed_rgb(0xB0AAA0), 255);

    /* stats */
    y += 92 + 12;
    ed_fill_round_rect(cv, 16, y, 448, 64, 14, ed_rgb(FQ_CARD));
    ed_stroke_round_rect(cv, 16, y, 448, 64, 14, 1, ed_rgb(FQ_LINE), 255);
    int books = shelf_total();
    int minutes = ed_prefs_get_int("fq_read_min", 0);
    int chs = 0;
    for (int i = 0; i < ed_books_count(); i++) {
        char k[32];
        snprintf(k, sizeof(k), "fq_ch_%d", i);
        chs += ed_prefs_get_int(k, 0);
    }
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
    static const char *themes[3] = {"日间", "护眼", "夜间"};
    const char *fvals[3] = {"小号 16", "中号 20", "大号 24"};
    int fsz = s.font_px <= 16 ? 0 : (s.font_px <= 20 ? 1 : 2);
    const char *rows[3][2] = {
        {"阅读主题", themes[s.theme < 0 ? 0 : (s.theme > 2 ? 2 : s.theme)]},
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
                 "兼容番茄免费小说：连接家庭 Wi-Fi 后可在书城在线搜索、加载目录并阅读，断网时仍可阅读内置公版经典。",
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
    const char *ip = NULL;
    if (ed_sys.sta_connected && ed_sys.sta_connected() && ed_sys.sta_ip) ip = ed_sys.sta_ip();
    if (!ip || !ip[0]) ip = (ed_sys.wifi_ip && ed_sys.wifi_ip()) ? ed_sys.wifi_ip() : "";
    if (ip && ip[0]) snprintf(out, outsz, "手机浏览器打开 http://%s 可输入任意书名搜索", ip);
    else snprintf(out, outsz, "用手机浏览器打开设备网页，即可输入任意书名搜索");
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
    if (s.online) {
        int n = ed_online_cat_count();
        return 396 + (n > 0 ? n : 1) * 46 + 34;
    }
    const ed_book_t *bk = ed_books_get(s.book);
    int n = bk ? bk->chapter_count : 0;
    return 396 + n * 46 + 30;
}

static int catalog_content_height(void)
{
    if (s.online) {
        int n = ed_online_cat_count();
        if (n <= 0) return 150;
        return 8 + n * 48 + (ed_online_cat_has_more() ? 56 : 0) + 24;
    }
    const ed_book_t *bk = ed_books_get(s.book);
    return 8 + (bk ? bk->chapter_count : 0) * 48 + 22;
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
    const char *title = "", *author = "", *category = "", *intro = "", *score = "";
    uint32_t ctop = FQ_COLOR, cbot = FQ_COLOR_DARK;
    int total_ch = 0;
    if (s.online) {
        const ed_online_book_t *b = ed_online_cur();
        if (!b) return;
        title = b->title;
        author = b->author;
        category = b->category;
        intro = b->intro;
        score = b->score;
        total_ch = b->chapter_total;
        ed_online_colors(b->id, &ctop, &cbot);
    } else {
        const ed_book_t *bk = ed_books_get(s.book);
        if (!bk) return;
        title = bk->title;
        author = bk->author;
        category = bk->category;
        intro = bk->intro;
        total_ch = bk->chapter_count;
        ctop = bk->color_top;
        cbot = bk->color_bottom;
    }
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
        snprintf(info, sizeof(info), "公版免费 · 已收录 %d 回", total_ch);
    }
    ed_text_draw(cv, 164, base + 114, t16, ed_rgb(FQ_MUTED), info);
    if (s.online) {
        char sc[40];
        if (score[0]) snprintf(sc, sizeof(sc), "★ %s 分 · 在线可读", score);
        else snprintf(sc, sizeof(sc), "★ 在线书城 · 免费阅读");
        ed_text_draw_ellipsis(cv, 164, base + 142, t16, ed_rgb(FQ_COLOR), sc, 292);
    } else {
        ed_text_draw(cv, 164, base + 142, t16, ed_rgb(FQ_COLOR), "★ 4.8 分  经典必读");
    }
    draw_wrapped(cv, 24, base + 192, 432, t16, ed_rgb(0x6A655E), intro[0] ? intro : "暂无简介", 4, 24);
    /* buttons */
    int by = base + 300;
    ed_fill_round_rect(cv, 24, by, 208, 48, 12, ed_rgb(0xEAE6DF));
    ed_text_draw_center(cv, 128, by + (48 - t20->line_height) / 2, t20, ed_rgb(FQ_TEXT), "查看目录");
    ed_fill_round_rect(cv, 248, by, 208, 48, 12, ed_rgb(FQ_COLOR));
    bool has_prog = false;
    if (s.online) {
        const ed_online_book_t *b = ed_online_cur();
        has_prog = online_has_progress(b);
    } else {
        has_prog = local_has_progress(s.book);
    }
    ed_text_draw_center(cv, 352, by + (48 - t20->line_height) / 2, t20, ed_rgb(0xFFFFFF),
                        has_prog ? "继续阅读" : "开始阅读");
    /* catalog section */
    ed_text_draw(cv, 24, base + 364, t20, ed_rgb(FQ_TEXT), "目录");
    char cnt[32];
    if (s.online) {
        if (total_ch > 0) snprintf(cnt, sizeof(cnt), "共 %d 章", total_ch);
        else snprintf(cnt, sizeof(cnt), "在线目录");
    } else {
        snprintf(cnt, sizeof(cnt), "共 %d 回", total_ch);
    }
    ed_text_draw_right(cv, 456, base + 367, t16, ed_rgb(FQ_MUTED), cnt);
    if (s.online) {
        int cc = ed_online_cat_count();
        if (cc == 0) {
            if (s.cat_loading) {
                ed_text_draw_center(cv, 240, base + 396 + 14, t16, ed_rgb(FQ_MUTED), "正在加载目录…");
            } else {
                ed_fill_round_rect(cv, 24, base + 396, 432, 46, 12, ed_rgb(FQ_SOFT));
                ed_text_draw_center(cv, 240, base + 396 + 10, t16, ed_rgb(FQ_COLOR), "目录加载失败，点击重试");
            }
            return;
        }
        const ed_online_book_t *b = ed_online_cur();
        int last = (b && online_has_progress(b)) ? b->last_chapter : -1;
        for (int i = 0; i < cc; i++) {
            const ed_online_chapter_t *c = ed_online_cat_get(i);
            if (!c) continue;
            int ry = base + 396 + i * 46;
            if (ry > ED_SCREEN_H || ry + 46 < FQ_HEADER_BOTTOM) continue;
            if (i == last) {
                ed_text_draw_ellipsis(cv, 24, ry + 10, t16, ed_rgb(FQ_COLOR), c->title, 380);
                ed_fill_circle(cv, 448, ry + 22, 4, ed_rgb(FQ_COLOR));
            } else {
                ed_text_draw_ellipsis(cv, 24, ry + 10, t16, ed_rgb(FQ_TEXT), c->title, c->locked ? 392 : 416);
            }
            if (c->locked) ed_icon_draw(cv, "lock", 426, ry + 12, 20, ed_rgb(0xC98A2E), 255);
            if (i < cc - 1) ed_fill_rect(cv, 24, ry + 45, 432, 1, ed_rgb(FQ_LINE));
        }
        return;
    }
    const ed_book_t *bk = ed_books_get(s.book);
    if (!bk) return;
    int last = local_has_progress(s.book) ? local_saved_chapter(s.book) : -1;
    for (int i = 0; i < bk->chapter_count; i++) {
        int ry = base + 396 + i * 46;
        if (ry > ED_SCREEN_H || ry + 46 < FQ_HEADER_BOTTOM) continue;
        const char *ct = NULL;
        int ctl = 0;
        if (!ed_books_chapter(s.book, i, &ct, &ctl, NULL, NULL)) continue;
        char line[128];
        int maxb = ctl < 110 ? ctl : 110;
        snprintf(line, sizeof(line), "%.*s", maxb, ct ? ct : "");
        if (i == last) {
            ed_text_draw(cv, 24, ry + 10, t16, ed_rgb(FQ_COLOR), line);
            ed_fill_circle(cv, 452, ry + 22, 4, ed_rgb(FQ_COLOR));
        } else {
            ed_text_draw_ellipsis(cv, 24, ry + 10, t16, ed_rgb(FQ_TEXT), line, 416);
        }
        if (i < bk->chapter_count - 1) ed_fill_rect(cv, 24, ry + 45, 432, 1, ed_rgb(FQ_LINE));
    }
}

static void draw_catalog(ed_canvas_t *cv)
{
    const ed_font_t *t16 = f16();
    int base = FQ_HEADER_BOTTOM + 8 - s.scroll;
    if (s.online) {
        const ed_online_book_t *b = ed_online_cur();
        if (!b) return;
        int cc = ed_online_cat_count();
        if (cc == 0) {
            if (s.cat_loading) {
                ed_text_draw_center(cv, 240, base + 34, t16, ed_rgb(FQ_MUTED), "正在加载目录…");
            } else {
                ed_fill_round_rect(cv, 24, base + 8, 432, 46, 14, ed_rgb(FQ_SOFT));
                ed_text_draw_center(cv, 240, base + 20, t16, ed_rgb(FQ_COLOR), "点击加载目录");
            }
            return;
        }
        int cur = online_has_progress(b) ? b->last_chapter : -1;
        for (int i = 0; i < cc; i++) {
            const ed_online_chapter_t *c = ed_online_cat_get(i);
            if (!c) continue;
            int ry = base + i * 48;
            if (ry > ED_SCREEN_H || ry + 48 < FQ_HEADER_BOTTOM) continue;
            if (i == cur) {
                ed_fill_round_rect(cv, 16, ry + 2, 448, 42, 10, ed_rgb(FQ_SOFT));
                ed_text_draw_ellipsis(cv, 28, ry + 12, t16, ed_rgb(FQ_COLOR), c->title, 372);
                ed_icon_draw(cv, "bookmark", 420, ry + 11, 24, ed_rgb(FQ_COLOR), 255);
            } else {
                ed_text_draw_ellipsis(cv, 28, ry + 12, t16, ed_rgb(FQ_TEXT), c->title, c->locked ? 400 : 420);
            }
            if (c->locked) ed_icon_draw(cv, "lock", 434, ry + 14, 20, ed_rgb(0xC98A2E), 255);
            ed_fill_rect(cv, 24, ry + 47, 432, 1, ed_rgb(FQ_LINE));
        }
        if (ed_online_cat_has_more()) {
            int ly = base + cc * 48;
            if (s.cat_loading) {
                ed_text_draw_center(cv, 240, ly + 12, t16, ed_rgb(FQ_MUTED), "正在加载更多章节…");
            } else {
                ed_fill_round_rect(cv, 60, ly + 2, 360, 42, 21, ed_rgb(FQ_SOFT));
                ed_text_draw_center(cv, 240, ly + 12, t16, ed_rgb(FQ_COLOR), "加载更多章节");
            }
        }
        return;
    }
    const ed_book_t *bk = ed_books_get(s.book);
    if (!bk) return;
    int cur = (local_has_progress(s.book) && s.page == FQ_READER) ? s.chapter
              : (s.catalog_from_reader ? s.chapter : (local_has_progress(s.book) ? local_saved_chapter(s.book) : -1));
    for (int i = 0; i < bk->chapter_count; i++) {
        int ry = base + i * 48;
        if (ry > ED_SCREEN_H || ry + 48 < FQ_HEADER_BOTTOM) continue;
        const char *ct = NULL;
        int ctl = 0;
        if (!ed_books_chapter(s.book, i, &ct, &ctl, NULL, NULL)) continue;
        char line[128];
        int maxb = ctl < 110 ? ctl : 110;
        snprintf(line, sizeof(line), "%.*s", maxb, ct ? ct : "");
        if (i == cur) {
            ed_fill_round_rect(cv, 16, ry + 2, 448, 42, 10, ed_rgb(FQ_SOFT));
            ed_text_draw_ellipsis(cv, 28, ry + 12, t16, ed_rgb(FQ_COLOR), line, 380);
            ed_icon_draw(cv, "bookmark", 436, ry + 11, 24, ed_rgb(FQ_COLOR), 255);
        } else {
            ed_text_draw_ellipsis(cv, 28, ry + 12, t16, ed_rgb(FQ_TEXT), line, 416);
        }
        ed_fill_rect(cv, 24, ry + 47, 432, 1, ed_rgb(FQ_LINE));
    }
}

/* ---------------- reader ---------------- */

static void draw_reader(ed_canvas_t *cv)
{
    ed_color_t bg, fg, muted;
    theme_colors(&bg, &fg, &muted);
    ed_fill_rect(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H, bg);
    const ed_font_t *t16 = f16(), *t20 = f20();
    if (s.online && s.reader_loading) {
        char label[140];
        cur_chapter_label(s.chapter, label, sizeof(label));
        ed_text_draw_ellipsis(cv, 22, ED_CONTENT_Y + 4, t16, muted, label, 436);
        ed_text_draw_center(cv, 240, 210, t20, fg, "正在加载章节…");
        ed_text_draw_center(cv, 240, 246, t16, muted, "请稍候");
        return;
    }
    if (s.online && s.reader_error[0]) {
        char label[140];
        cur_chapter_label(s.chapter, label, sizeof(label));
        ed_text_draw_ellipsis(cv, 22, ED_CONTENT_Y + 4, t16, muted, label, 436);
        ed_text_draw_center(cv, 240, 148, t20, fg, "章节加载失败");
        ed_draw_wrapped(cv, 40, 186, 400, t16, muted, s.reader_error, 3, 24);
        ed_fill_round_rect(cv, 120, 290, 240, 46, 12, ed_rgb(FQ_COLOR));
        ed_text_draw_center(cv, 240, 290 + (46 - t20->line_height) / 2, t20, ed_rgb(0xFFFFFF), "重新加载");
        ed_text_draw_center(cv, 240, 352, t16, ed_rgb(FQ_COLOR_LIGHT), "返回详情");
        ed_text_draw_center(cv, 240, 390, t16, muted, "锁定章节可在手机网页保存 Cookie 后重试");
        return;
    }
    ensure_layout();
    const ed_font_t *font = ed_font_get(s.font_px);
    /* chapter title */
    if (s.cur_title && s.cur_title_len > 0) {
        char title[128];
        int n = s.cur_title_len < 110 ? s.cur_title_len : 110;
        snprintf(title, sizeof(title), "%.*s", n, s.cur_title);
        ed_text_draw_ellipsis(cv, 22, ED_CONTENT_Y + 4, t16, muted, title, 436);
    }
    /* text lines */
    int line_h = font->line_height + 6;
    int first = s.page_in_ch * s.lines_per_page;
    int y = s.reader_top;
    int dx = 0;
    if (s.page_slide != 0 && s.page_ms < 150) {
        int inv = 150 - (int)s.page_ms;
        dx = s.page_slide * inv * inv * 26 / (150 * 150);
    }
    for (int i = 0; i < s.lines_per_page; i++) {
        int li = first + i;
        if (li >= s.line_count) break;
        fq_line_t *ln = &s.lines[li];
        if (ln->len > 0 && s.cur_text) {
            ed_text_draw_bytes(cv, 22 + ln->indent + dx, y, font, fg, s.cur_text + ln->off, ln->len);
        }
        y += line_h;
    }
    /* footer */
    int total = total_pages();
    int chapters = cur_total_chapters();
    if (chapters <= 0) chapters = 1;
    int pct = (s.chapter * 100 + (s.page_in_ch * 100) / total) / chapters;
    if (pct > 100) pct = 100;
    char left[64], right[16];
    snprintf(left, sizeof(left), "第 %d/%d 页 · 第 %d/%d %s", s.page_in_ch + 1, total, s.chapter + 1, chapters,
             s.online ? "章" : "回");
    snprintf(right, sizeof(right), "%d%%", pct);
    int fy = ED_CONTENT_BOTTOM - 26;
    ed_text_draw(cv, 22, fy, t16, muted, left);
    ed_text_draw_right(cv, 458, fy, t16, muted, right);
    /* progress hairline */
    ed_fill_rect(cv, 0, ED_CONTENT_BOTTOM - 2, ED_SCREEN_W, 2, ed_rgb(0x000000));
    ed_fill_rect_a(cv, 0, ED_CONTENT_BOTTOM - 2, ED_SCREEN_W, 2, ed_rgb(0xFFFFFF), 12);
    ed_fill_rect(cv, 0, ED_CONTENT_BOTTOM - 2, ED_SCREEN_W * pct / 100, 2, ed_rgb(FQ_COLOR));

    int mp = s.menu_p;
    if (s.menu_open || mp > 0) {
        ed_canvas_set_clip(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H);
        ed_fill_rect_a(cv, 0, ED_CONTENT_Y, ED_SCREEN_W, ED_CONTENT_H, ed_rgb(0x000000), (uint8_t)(30 * mp / 100));
        /* top bar slides in */
        int ty = ED_CONTENT_Y - (100 - mp) * 58 / 100;
        ed_fill_rect(cv, 0, ty, ED_SCREEN_W, 58, ed_rgb(0x1B1B1D));
        ed_icon_draw(cv, "back", 14, ty + 17, 24, ed_rgb(0xFFFFFF), 245);
        ed_text_draw_ellipsis(cv, 50, ty + 16, t20, ed_rgb(0xFFFFFF), cur_title_text(), 330);
        ed_text_draw(cv, 420, ty + (58 - t16->line_height) / 2, t16, ed_rgb(0xFF9C7A), "目录");
        /* bottom bar slides up */
        int by = ED_CONTENT_BOTTOM - 70 * mp / 100;
        ed_fill_rect(cv, 0, by, ED_SCREEN_W, 70, ed_rgb(0x1B1B1D));
        static const char *icons[5] = {"catalog", "sun", "font", "arrow_left", "arrow_right"};
        static const char *labels[5] = {"目录", "主题", "字号", "上一章", "下一章"};
        icons[1] = (s.theme == 2) ? "moon" : "sun";
        for (int i = 0; i < 5; i++) {
            int cx = 48 + i * 96;
            ed_icon_draw_center(cv, icons[i], cx, by + 22, 24, ed_rgb(0xFFFFFF), 245);
            ed_text_draw_center(cv, cx, by + 38, t16, ed_rgb(0xC8C8D0), labels[i]);
        }
        ed_canvas_reset_clip(cv);
    }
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
    ed_color_t bg = ed_rgb(FQ_BG);
    if (s.page == FQ_READER) {
        ed_color_t tbg, tfg, tmuted;
        theme_colors(&tbg, &tfg, &tmuted);
        bg = tbg;
    }
    ed_fill(cv, ed_rgb(FQ_BG));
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
        if (s.online) s.tab = TAB_STORE;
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

static void search_input_toast(void)
{
    char hint[128];
    search_ip_hint(hint, sizeof(hint));
    ed_ui_toast("%s", hint);
}

static void fq_touch(int x, int y, int phase)
{
    if (s.page == FQ_READER) {
        if (s.online && s.reader_loading) return;
        if (s.online && s.reader_error[0]) {
            if (phase == ED_TOUCH_UP) {
                if (ed_hit(x, y, 120, 290, 240, 46)) {
                    online_begin_chapter_load();
                } else if (ed_hit(x, y, 150, 344, 180, 40)) {
                    s.page = FQ_DETAIL;
                    s.scroll = 0;
                    clamp_scroll();
                    ed_ui_invalidate();
                }
            }
            return;
        }
        if (s.menu_open) {
            if (phase == ED_TOUCH_UP) {
                if (y >= ED_CONTENT_Y && y < ED_CONTENT_Y + 58) {
                    if (x < 60) {
                        s.menu_open = false;
                        save_progress();
                        s.page = FQ_HOME;
                        s.tab = TAB_SHELF;
                        s.scroll = 0;
                        clamp_scroll();
                    } else if (x >= 396) {
                        s.menu_open = false;
                        s.catalog_from_reader = true;
                        s.page = FQ_CATALOG;
                        int ch_idx = s.chapter;
                        s.scroll = ch_idx > 3 ? (ch_idx - 3) * 48 : 0;
                        clamp_scroll();
                    }
                    ed_ui_invalidate();
                    return;
                }
                int by = ED_CONTENT_BOTTOM - 70;
                if (y >= by) {
                    int item = (x / 96);
                    if (item < 0) item = 0;
                    if (item > 4) item = 4;
                    switch (item) {
                    case 0:
                        s.menu_open = false;
                        s.catalog_from_reader = true;
                        s.page = FQ_CATALOG;
                        s.scroll = s.chapter > 3 ? (s.chapter - 3) * 48 : 0;
                        clamp_scroll();
                        break;
                    case 1:
                        s.theme = (s.theme + 1) % 3;
                        ed_prefs_set_int("fq_theme", s.theme);
                        break;
                    case 2: {
                        int idx = (s.font_px <= 16) ? 0 : (s.font_px <= 20 ? 1 : 2);
                        static const int sizes[3] = {16, 20, 24};
                        idx = (idx + 1) % 3;
                        s.font_px = sizes[idx];
                        ed_prefs_set_int("fq_font", s.font_px);
                        s.layout_dirty = true;
                        s.page_in_ch = 0;
                        break;
                    }
                    case 3: reader_prev_chapter(); break;
                    case 4: reader_next_chapter(); break;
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
                if (x < 150) reader_prev_page();
                else if (x > 330) reader_next_page();
                else {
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
                int last_local = -1, last_ch = 0, last_pg = 0;
                int kind = last_ref(last_id, &last_local, &last_ch, &last_pg);
                if (kind == 1) {
                    open_online_reader(last_id, last_ch, last_pg);
                } else if (kind == 0) {
                    open_reader_saved(last_local);
                } else {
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
                int oc = ed_online_shelf_count();
                int total = shelf_total();
                if (col >= 0 && idx >= 0 && idx < total) {
                    if (idx < oc) {
                        const ed_online_book_t *b = ed_online_shelf_get(idx);
                        if (b) {
                            if (online_has_progress(b)) open_online_reader(b->id, b->last_chapter, b->last_page);
                            else open_online_detail(b->id);
                        }
                    } else {
                        open_reader_saved(idx - oc);
                    }
                }
            }
        } else if (s.page == FQ_HOME && s.tab == TAB_STORE) {
            store_layout_t L;
            store_layout_calc(&L);
            if (sub_y >= L.search_y && sub_y < L.search_y + 58) {
                open_search_page();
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
            if (sub_y >= L.local_y) {
                int idx = (sub_y - L.local_y) / 92;
                if (idx >= 0 && idx < ed_books_count()) {
                    s.online = false;
                    s.book = idx;
                    s.page = FQ_DETAIL;
                    s.scroll = 0;
                    clamp_scroll();
                    ed_ui_invalidate();
                }
            }
        } else if (s.page == FQ_HOME && s.tab == TAB_MINE) {
            if (sub_y >= 102 && sub_y < 194) {
                ed_ui_launch("wireless", NULL, "wifi");
                return;
            }
            if (sub_y >= 282 && sub_y < 426) {
                int row = (sub_y - 282) / 48;
                if (row == 0) {
                    s.theme = (s.theme + 1) % 3;
                    ed_prefs_set_int("fq_theme", s.theme);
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
                    for (int i = 0; i < ed_books_count(); i++) {
                        char k[32];
                        snprintf(k, sizeof(k), "fq_ch_%d", i);
                        ed_prefs_set_int(k, 0);
                        snprintf(k, sizeof(k), "fq_page_%d", i);
                        ed_prefs_set_int(k, 0);
                    }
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
                    } else {
                        if (local_has_progress(s.book)) open_reader_saved(s.book);
                        else open_reader_at(s.book, 0, 0);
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
                const ed_book_t *bk = ed_books_get(s.book);
                if (bk && idx >= 0 && idx < bk->chapter_count) {
                    open_reader_at(s.book, idx, 0);
                }
            }
        } else if (s.page == FQ_CATALOG) {
            if (s.online) {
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
            } else if (sub_y >= 8) {
                int idx = (sub_y - 8) / 48;
                const ed_book_t *bk = ed_books_get(s.book);
                if (bk && idx >= 0 && idx < bk->chapter_count) {
                    open_reader_at(s.book, idx, 0);
                }
            }
        } else if (s.page == FQ_SEARCH) {
            search_layout_t L;
            search_layout_calc(&L);
            if (sub_y >= L.input_y && sub_y < L.input_y + 52) {
                search_input_toast();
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
    int mtarget = s.menu_open ? 100 : 0;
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
    if (s.page_slide != 0 && s.page_ms < 150) {
        s.page_ms += dt;
        if (s.page_ms >= 150) {
            s.page_ms = 150;
            s.page_slide = 0;
        }
        anim = true;
    }
    if (s.page == FQ_SEARCH && s.search_state == SEARCH_LOADING) anim = true;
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
    if (s.theme < 0 || s.theme > 2) s.theme = 0;
    s.page = FQ_HOME;
    s.tab = TAB_SHELF;
    s.scroll = 0;
    s.menu_open = false;
    s.menu_p = 0;
    s.tab_anim = 0;
    s.scroll_vel = 0;
    s.vel_acc = 0;
    s.anim_ms = 0;
    s.page_slide = 0;
    s.page_ms = 150;
    s.online = false;
    s.book = 0;
    s.chapter = 0;
    s.page_in_ch = 0;
    s.layout_dirty = true;
    s.dragging = false;
    s.cat_loading = false;
    s.reader_loading = false;
    s.reader_error[0] = 0;
    s.query[0] = 0;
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
        int last_local = -1, last_ch = 0, last_pg = 0;
        int kind = last_ref(last_id, &last_local, &last_ch, &last_pg);
        if (kind == 1) {
            open_online_reader(last_id, last_ch, last_pg);
        } else if (kind == 0) {
            open_reader_saved(last_local);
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
}

static bool fanqie_back(void)
{
    stop_inertia();
    if (s.page == FQ_READER) {
        if (s.menu_open) {
            s.menu_open = false;
            ed_ui_invalidate();
            return true;
        }
        save_progress();
        if (s.online) {
            s.page = FQ_DETAIL;
            s.scroll = 0;
            clamp_scroll();
        } else {
            s.page = FQ_HOME;
            s.tab = TAB_SHELF;
            s.scroll = 0;
            clamp_scroll();
        }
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
        if (s.online) s.tab = TAB_STORE;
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
