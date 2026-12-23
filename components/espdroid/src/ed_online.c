#include "ed_online.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define ed_online_mkdir(p) _mkdir(p)
#else
#define ed_online_mkdir(p) mkdir((p), 0755)
#endif

#include "ed_json.h"
#include "ed_sys.h"

#define ONLINE_API "http://www.luosu.top/api/fanqie/"
#define MAX_SHELF 24
#define MAX_RESULTS 12
#define PAGE_SIZE 50

static char s_dir[128];
static char s_error[180];

static ed_online_meta_t s_results[MAX_RESULTS];
static int s_result_count;
static char s_keyword[48];

static ed_online_book_t s_shelf[MAX_SHELF];
static int s_shelf_count;

static ed_online_book_t s_cur;
static bool s_has_cur;
static ed_online_chapter_t *s_cat;
static int s_cat_cap;
static int s_cat_loaded;
static bool s_cat_has_more;
static int s_cat_next_page;

static char *s_text_buf;
static int s_text_cap;
static char s_title_buf[140];
static char s_cookie[1100];

/* ---------------- small helpers ---------------- */

static void set_error(const char *msg)
{
    snprintf(s_error, sizeof(s_error), "%s", msg ? msg : "");
}

const char *ed_online_last_error(void)
{
    return s_error;
}

bool ed_online_online(void)
{
    return ed_sys.sta_connected ? ed_sys.sta_connected() : false;
}

static void trim_field(char *dst, int *lenp)
{
    int n = *lenp;
    while (n > 0 && (dst[n - 1] == ' ' || dst[n - 1] == '\r' || dst[n - 1] == '\n')) dst[--n] = 0;
    int start = 0;
    while (start < n && dst[start] == ' ') start++;
    if (start > 0) {
        memmove(dst, dst + start, (size_t)(n - start + 1));
        n -= start;
    }
    /* drop a possibly truncated trailing UTF-8 sequence */
    while (n > 0) {
        int back = 1;
        while (back < 4 && back < n && ((unsigned char)dst[n - back] & 0xC0) == 0x80) back++;
        unsigned char lead = (unsigned char)dst[n - back];
        int need = 1;
        if ((lead & 0xE0) == 0xC0) need = 2;
        else if ((lead & 0xF0) == 0xE0) need = 3;
        else if ((lead & 0xF8) == 0xF0) need = 4;
        else if ((lead & 0xC0) == 0x80) need = 99;
        if (back >= need) break;
        n -= back;
        dst[n] = 0;
    }
    *lenp = n;
}

static void copy_field(char *dst, int dstsz, const char *src)
{
    if (!dst || dstsz <= 0) return;
    dst[0] = 0;
    if (!src) return;
    int n = 0;
    for (const unsigned char *p = (const unsigned char *)src; *p && n < dstsz - 1; p++) {
        unsigned char c = *p;
        if (c == '\r' || c == '\n' || c == '\t') c = ' ';
        if (c < 0x20) continue;
        dst[n++] = (char)c;
    }
    dst[n] = 0;
    trim_field(dst, &n);
}

static void copy_digits(char *dst, int dstsz, const char *src)
{
    if (!dst || dstsz <= 0) return;
    dst[0] = 0;
    if (!src) return;
    int n = 0;
    for (const char *p = src; *p && n < dstsz - 1; p++) {
        if (*p >= '0' && *p <= '9') dst[n++] = *p;
        else break;
    }
    dst[n] = 0;
}

static void path_in_dir(char *out, int outsz, const char *name)
{
    snprintf(out, outsz, "%s/%s", s_dir, name);
}

static bool write_all(const char *path, const char *data, int len)
{
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    bool ok = len <= 0 || fwrite(data, 1, (size_t)len, f) == (size_t)len;
    fclose(f);
    return ok;
}

static char *read_all(const char *path, int *out_len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n < 0 || n > 2 * 1024 * 1024) {
        fclose(f);
        return NULL;
    }
    char *buf = (char *)malloc((size_t)n + 1);
    if (!buf) {
        fclose(f);
        return NULL;
    }
    size_t rd = n > 0 ? fread(buf, 1, (size_t)n, f) : 0;
    fclose(f);
    buf[rd] = 0;
    if (out_len) *out_len = (int)rd;
    return buf;
}

static void url_encode(const char *in, char *out, int outsz)
{
    static const char hex[] = "0123456789ABCDEF";
    int o = 0;
    for (const unsigned char *p = (const unsigned char *)(in ? in : ""); *p && o < outsz - 4; p++) {
        unsigned char c = *p;
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out[o++] = (char)c;
        } else {
            out[o++] = '%';
            out[o++] = hex[c >> 4];
            out[o++] = hex[c & 0x0F];
        }
    }
    out[o] = 0;
}

void ed_online_colors(const char *id, uint32_t *top, uint32_t *bottom)
{
    static const uint32_t pal[8][2] = {
        {0xE85D75, 0xB83B5E}, {0x5B8DEF, 0x3366CC}, {0x4DB6AC, 0x2A8C82}, {0xF2994A, 0xD96D1C},
        {0x9B6BDF, 0x6F42C1}, {0x667EEA, 0x4C51BF}, {0x45B7D1, 0x2B8CA8}, {0xF78FB3, 0xD95E8A},
    };
    uint32_t h = 2166136261u;
    for (const char *p = id ? id : ""; *p; p++) {
        h ^= (unsigned char)*p;
        h *= 16777619u;
    }
    int i = (int)(h % 8);
    if (top) *top = pal[i][0];
    if (bottom) *bottom = pal[i][1];
}

/* ---------------- shelf persistence ---------------- */

static void save_shelf(void)
{
    char path[200];
    path_in_dir(path, sizeof(path), "shelf.txt");
    FILE *f = fopen(path, "wb");
    if (!f) return;
    for (int i = 0; i < s_shelf_count; i++) {
        const ed_online_book_t *b = &s_shelf[i];
        fprintf(f, "%s\t%s\t%s\t%s\t%d\t%d\t%d\t%s\t%s\n", b->id, b->title, b->author, b->category,
                b->chapter_total, b->last_chapter, b->last_page, b->score, b->intro);
    }
    fclose(f);
}

static int split_tabs(char *line, char **fields, int maxf)
{
    int n = 0;
    char *p = line;
    while (n < maxf) {
        fields[n++] = p;
        char *tab = strchr(p, '\t');
        if (!tab) break;
        *tab = 0;
        p = tab + 1;
    }
    return n;
}

static void load_shelf(void)
{
    s_shelf_count = 0;
    char path[200];
    path_in_dir(path, sizeof(path), "shelf.txt");
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char line[700];
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = 0;
        if (!line[0]) continue;
        if (s_shelf_count >= MAX_SHELF) break;
        char *fields[9] = {0};
        int nf = split_tabs(line, fields, 9);
        if (nf < 5) continue;
        ed_online_book_t *b = &s_shelf[s_shelf_count];
        memset(b, 0, sizeof(*b));
        copy_digits(b->id, sizeof(b->id), fields[0]);
        if (!b->id[0]) continue;
        copy_field(b->title, sizeof(b->title), fields[1]);
        copy_field(b->author, sizeof(b->author), fields[2]);
        copy_field(b->category, sizeof(b->category), fields[3]);
        b->chapter_total = atoi(fields[4]);
        b->last_chapter = nf > 5 ? atoi(fields[5]) : -1;
        b->last_page = nf > 6 ? atoi(fields[6]) : 0;
        if (nf > 7) copy_field(b->score, sizeof(b->score), fields[7]);
        if (nf > 8) copy_field(b->intro, sizeof(b->intro), fields[8]);
        if (b->last_chapter < -1) b->last_chapter = -1;
        if (b->last_page < 0) b->last_page = 0;
        s_shelf_count++;
    }
    fclose(f);
}

int ed_online_shelf_count(void)
{
    return s_shelf_count;
}

const ed_online_book_t *ed_online_shelf_get(int i)
{
    if (i < 0 || i >= s_shelf_count) return NULL;
    return &s_shelf[i];
}

int ed_online_shelf_find(const char *id)
{
    if (!id) return -1;
    for (int i = 0; i < s_shelf_count; i++) {
        if (strcmp(s_shelf[i].id, id) == 0) return i;
    }
    return -1;
}

int ed_online_shelf_add(const ed_online_meta_t *m)
{
    if (!m || !m->id[0]) return -1;
    int idx = ed_online_shelf_find(m->id);
    if (idx < 0) {
        if (s_shelf_count >= MAX_SHELF) return -1;
        idx = s_shelf_count++;
        memset(&s_shelf[idx], 0, sizeof(ed_online_book_t));
        s_shelf[idx].last_chapter = -1;
    }
    ed_online_book_t *b = &s_shelf[idx];
    snprintf(b->id, sizeof(b->id), "%s", m->id);
    if (m->title[0]) snprintf(b->title, sizeof(b->title), "%s", m->title);
    if (m->author[0]) snprintf(b->author, sizeof(b->author), "%s", m->author);
    if (m->category[0]) snprintf(b->category, sizeof(b->category), "%s", m->category);
    if (m->intro[0]) snprintf(b->intro, sizeof(b->intro), "%s", m->intro);
    if (m->score[0]) snprintf(b->score, sizeof(b->score), "%s", m->score);
    if (m->chapter_total > 0) b->chapter_total = m->chapter_total;
    save_shelf();
    return idx;
}

void ed_online_shelf_set_progress(const char *id, int chapter, int page)
{
    int idx = ed_online_shelf_find(id);
    if (idx < 0) return;
    if (chapter < 0) chapter = 0;
    if (page < 0) page = 0;
    s_shelf[idx].last_chapter = chapter;
    s_shelf[idx].last_page = page;
    if (s_has_cur && strcmp(s_cur.id, id) == 0) {
        s_cur.last_chapter = chapter;
        s_cur.last_page = page;
    }
    save_shelf();
}

void ed_online_shelf_clear_progress(void)
{
    for (int i = 0; i < s_shelf_count; i++) {
        s_shelf[i].last_chapter = -1;
        s_shelf[i].last_page = 0;
    }
    if (s_has_cur) {
        s_cur.last_chapter = -1;
        s_cur.last_page = 0;
    }
    save_shelf();
}

/* ---------------- search ---------------- */

bool ed_online_search(const char *keyword)
{
    s_result_count = 0;
    s_keyword[0] = 0;
    s_error[0] = 0;
    if (!keyword) return false;
    /* trim and keep a safe UTF-8 prefix */
    char kw[64];
    copy_field(kw, sizeof(kw), keyword);
    if (!kw[0]) {
        set_error("请输入搜索关键词");
        return false;
    }
    snprintf(s_keyword, sizeof(s_keyword), "%s", kw);
    if (!ed_online_online()) {
        set_error("网络未连接，请在「无线传输」中配置家庭 Wi-Fi");
        return false;
    }
    char enc[192];
    url_encode(kw, enc, sizeof(enc));
    char url[512];
    snprintf(url, sizeof(url), ONLINE_API "?ss=%s", enc);
    int len = 0;
    char *body = ed_sys.http_get ? ed_sys.http_get(url, &len, 12000) : NULL;
    if (!body || len <= 0) {
        /* body 为 http_get 内部复用缓冲，不在此释放 */
        set_error("搜索请求失败，请检查网络连接");
        return false;
    }
    json_t *root = json_parse(body, len);

    if (!root) {
        set_error("搜索返回数据异常");
        return false;
    }
    const json_t *ok = json_get(root, "ok");
    const json_t *search = json_get(root, "search");
    const json_t *data = json_get(search, "data");
    const json_t *arr = json_get(data, "ret_data");
    if (!json_bool(ok, false) || !arr) {
        set_error("搜索失败，请稍后重试");
        json_free(root);
        return false;
    }
    int n = json_count(arr);
    for (int i = 0; i < n && s_result_count < MAX_RESULTS; i++) {
        const json_t *item = json_at(arr, i);
        if (!item) continue;
        ed_online_meta_t *m = &s_results[s_result_count];
        memset(m, 0, sizeof(*m));
        const char *id = json_str(json_get(item, "book_id"));
        copy_digits(m->id, sizeof(m->id), id);
        if (!m->id[0]) continue;
        copy_field(m->title, sizeof(m->title), json_str(json_get(item, "title")));
        copy_field(m->author, sizeof(m->author), json_str(json_get(item, "author")));
        copy_field(m->category, sizeof(m->category), json_str(json_get(item, "category")));
        copy_field(m->intro, sizeof(m->intro), json_str(json_get(item, "abstract")));
        copy_field(m->score, sizeof(m->score), json_str(json_get(item, "score")));
        if (!m->title[0]) snprintf(m->title, sizeof(m->title), "未命名作品");
        s_result_count++;
    }
    json_free(root);
    return true;
}

const char *ed_online_keyword(void)
{
    return s_keyword;
}

int ed_online_result_count(void)
{
    return s_result_count;
}

const ed_online_meta_t *ed_online_result(int i)
{
    if (i < 0 || i >= s_result_count) return NULL;
    return &s_results[i];
}

/* ---------------- selected book & catalog ---------------- */

static void ensure_cat_cap(int n)
{
    if (n <= s_cat_cap) return;
    int ncap = s_cat_cap ? s_cat_cap : 64;
    while (ncap < n) ncap *= 2;
    ed_online_chapter_t *nc = (ed_online_chapter_t *)realloc(s_cat, (size_t)ncap * sizeof(ed_online_chapter_t));
    if (!nc) return;
    memset(nc + s_cat_cap, 0, (size_t)(ncap - s_cat_cap) * sizeof(ed_online_chapter_t));
    s_cat = nc;
    s_cat_cap = ncap;
}

static void recompute_cat_state(void)
{
    int c = 0;
    while (c < s_cat_cap && s_cat[c].loaded && s_cat[c].item_id[0]) c++;
    s_cat_loaded = c;
    if (s_cur.chapter_total > 0) s_cat_has_more = s_cur.chapter_total > s_cat_loaded;
}

static void load_catalog_cache(const char *id)
{
    char name[64], path[220];
    snprintf(name, sizeof(name), "%s.chp", id);
    path_in_dir(path, sizeof(path), name);
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char line[300];
    while (fgets(line, sizeof(line), f)) {
        size_t len = strlen(line);
        while (len && (line[len - 1] == '\n' || line[len - 1] == '\r')) line[--len] = 0;
        if (!line[0]) continue;
        char *fields[4] = {0};
        int nf = split_tabs(line, fields, 4);
        if (nf < 4) continue;
        int idx = atoi(fields[0]);
        if (idx < 0 || idx > 20000) continue;
        ensure_cat_cap(idx + 1);
        if (idx >= s_cat_cap) continue;
        ed_online_chapter_t *c = &s_cat[idx];
        memset(c, 0, sizeof(*c));
        snprintf(c->item_id, sizeof(c->item_id), "%s", fields[1]);
        c->locked = atoi(fields[2]) ? true : false;
        copy_field(c->title, sizeof(c->title), fields[3]);
        c->loaded = true;
    }
    fclose(f);
}

static void save_catalog_cache(void)
{
    if (!s_has_cur) return;
    char name[64], path[220];
    snprintf(name, sizeof(name), "%s.chp", s_cur.id);
    path_in_dir(path, sizeof(path), name);
    FILE *f = fopen(path, "wb");
    if (!f) return;
    for (int i = 0; i < s_cat_cap; i++) {
        if (!s_cat[i].loaded) continue;
        fprintf(f, "%d\t%s\t%d\t%s\n", i, s_cat[i].item_id, s_cat[i].locked ? 1 : 0, s_cat[i].title);
    }
    fclose(f);
}

bool ed_online_select(const char *id)
{
    if (!id || !id[0]) return false;
    if (s_has_cur && strcmp(s_cur.id, id) == 0) return true;
    int idx = ed_online_shelf_find(id);
    if (idx < 0) return false;
    free(s_cat);
    s_cat = NULL;
    s_cat_cap = 0;
    s_cat_loaded = 0;
    s_cat_has_more = false;
    s_cat_next_page = 1;
    free(s_text_buf);
    s_text_buf = NULL;
    s_text_cap = 0;
    s_cur = s_shelf[idx];
    s_has_cur = true;
    load_catalog_cache(s_cur.id);
    recompute_cat_state();
    if (s_cur.chapter_total > 0) {
        s_cat_has_more = s_cur.chapter_total > s_cat_loaded;
        s_cat_next_page = s_cat_loaded / PAGE_SIZE + 1;
    }
    return true;
}

const ed_online_book_t *ed_online_cur(void)
{
    return s_has_cur ? &s_cur : NULL;
}

int ed_online_cat_count(void)
{
    return s_cat_loaded;
}

const ed_online_chapter_t *ed_online_cat_get(int idx)
{
    if (idx < 0 || idx >= s_cat_loaded || !s_cat) return NULL;
    return &s_cat[idx];
}

bool ed_online_cat_has_more(void)
{
    return s_cat_has_more;
}

int ed_online_cat_next_page(void)
{
    return s_cat_next_page > 0 ? s_cat_next_page : 1;
}

bool ed_online_fetch_catalog_page(int page)
{
    if (!s_has_cur) {
        set_error("请先选择书籍");
        return false;
    }
    if (!ed_online_online()) {
        set_error("网络未连接，请在「无线传输」中配置家庭 Wi-Fi");
        return false;
    }
    if (page < 1) page = 1;
    s_error[0] = 0;
    char url[512];
    snprintf(url, sizeof(url), ONLINE_API "?book=%s&y=%d&size=%d", s_cur.id, page, PAGE_SIZE);
    int len = 0;
    char *body = ed_sys.http_get ? ed_sys.http_get(url, &len, 12000) : NULL;
    if (!body || len <= 0) {
        /* body 为 http_get 内部复用缓冲，不在此释放 */
        set_error("目录加载失败，请检查网络连接");
        return false;
    }
    json_t *root = json_parse(body, len);

    if (!root) {
        set_error("目录返回数据异常");
        return false;
    }
    const json_t *chapters = json_get(root, "chapters");
    if (!json_bool(json_get(root, "ok"), false) || !chapters) {
        json_free(root);
        set_error("目录加载失败，请稍后重试");
        return false;
    }
    const json_t *pag = json_get(root, "pagination");
    int total = pag ? json_int(json_get(pag, "total"), s_cur.chapter_total) : s_cur.chapter_total;
    if (total > 0) ensure_cat_cap(total);
    int n = json_count(chapters);
    for (int i = 0; i < n; i++) {
        const json_t *item = json_at(chapters, i);
        if (!item) continue;
        int idx = json_int(json_get(item, "index"), i + 1) - 1;
        if (idx < 0) continue;
        ensure_cat_cap(idx + 1);
        if (idx >= s_cat_cap) continue;
        ed_online_chapter_t *c = &s_cat[idx];
        memset(c, 0, sizeof(*c));
        const char *iid = json_str(json_get(item, "item_id"));
        snprintf(c->item_id, sizeof(c->item_id), "%s", iid ? iid : "");
        copy_field(c->title, sizeof(c->title), json_str(json_get(item, "title")));
        if (!c->title[0]) snprintf(c->title, sizeof(c->title), "第%d章", idx + 1);
        c->locked = json_bool(json_get(item, "is_lock"), false);
        c->loaded = c->item_id[0] != 0;
    }
    if (total > 0) s_cur.chapter_total = total;
    bool pag_more = pag ? json_bool(json_get(pag, "has_next"), false) : false;
    s_cat_next_page = page + 1;
    json_free(root);
    recompute_cat_state();
    if (!pag_more) s_cat_has_more = false;
    save_catalog_cache();
    int si = ed_online_shelf_find(s_cur.id);
    if (si >= 0 && s_cur.chapter_total > 0) {
        s_shelf[si].chapter_total = s_cur.chapter_total;
        save_shelf();
    }
    return true;
}

/* ---------------- chapter text ---------------- */

static void cache_name(const char *id, int chapter, char *out, int outsz)
{
    snprintf(out, outsz, "%s_%d.txt", id, chapter);
}

/* 章节正文缓冲按容量复用，避免每章 realloc 收缩/移动造成碎片 */
static bool ensure_text_cap(size_t need)
{
    if (need <= (size_t)s_text_cap) return true;
    int ncap = s_text_cap ? s_text_cap : 8192;
    while ((size_t)ncap < need) {
        if (ncap > (1 << 29)) return false;
        ncap *= 2;
    }
    char *nb = (char *)realloc(s_text_buf, (size_t)ncap);
    if (!nb) return false;
    s_text_buf = nb;
    s_text_cap = ncap;
    return true;
}

static bool set_text_buf(const char *text, size_t tlen)
{
    if (!ensure_text_cap(tlen + 1)) return false;
    memcpy(s_text_buf, text, tlen + 1);
    return true;
}

bool ed_online_load_chapter_cached(const char *id, int chapter)
{
    if (!id || !id[0] || chapter < 0) return false;
    char name[64], path[220];
    cache_name(id, chapter, name, sizeof(name));
    path_in_dir(path, sizeof(path), name);
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    char line[256];
    if (!fgets(line, sizeof(line), f)) {
        fclose(f);
        return false;
    }
    size_t ll = strlen(line);
    bool has_title = (ll > 0 && line[ll - 1] == '\n');
    long rest_len = 0;
    if (has_title) {
        while (ll > 0 && (line[ll - 1] == '\n' || line[ll - 1] == '\r')) line[--ll] = 0;
        int tl = (int)ll;
        trim_field(line, &tl);
        snprintf(s_title_buf, sizeof(s_title_buf), "%s", line);
        long cur = ftell(f);
        fseek(f, 0, SEEK_END);
        long end = ftell(f);
        rest_len = end - cur;
        fseek(f, cur, SEEK_SET);
    } else {
        snprintf(s_title_buf, sizeof(s_title_buf), "第 %d 章", chapter + 1);
        fseek(f, 0, SEEK_END);
        rest_len = ftell(f);
        fseek(f, 0, SEEK_SET);
    }
    if (rest_len < 0 || !ensure_text_cap((size_t)rest_len + 1)) {
        fclose(f);
        return false;
    }
    size_t got = fread(s_text_buf, 1, (size_t)rest_len, f);
    fclose(f);
    s_text_buf[got] = 0;
    return true;
}

bool ed_online_load_chapter(const char *id, int chapter)
{
    if (!id || !id[0] || chapter < 0) return false;
    if (ed_online_load_chapter_cached(id, chapter)) return true;
    if (!ed_online_online()) {
        set_error("网络未连接，请在「无线传输」中配置家庭 Wi-Fi");
        return false;
    }
    s_error[0] = 0;
    char url[3584];
    int off = snprintf(url, sizeof(url), ONLINE_API "?book=%s&chapter=%d", id, chapter + 1);
    if (s_has_cur && strcmp(s_cur.id, id) == 0 && s_cat && chapter < s_cat_cap && s_cat[chapter].loaded &&
        s_cat[chapter].item_id[0]) {
        off += snprintf(url + off, sizeof(url) - (size_t)off, "&item=%s", s_cat[chapter].item_id);
    }
    const char *cookie = ed_online_cookie();
    if (cookie && cookie[0] && off < (int)sizeof(url) - 8) {
        char enc[1600];
        url_encode(cookie, enc, sizeof(enc));
        snprintf(url + off, sizeof(url) - (size_t)off, "&cookie=%s", enc);
    }
    int len = 0;
    char *body = ed_sys.http_get ? ed_sys.http_get(url, &len, 15000) : NULL;
    if (!body || len <= 0) {
        /* body 为 http_get 内部复用缓冲，不在此释放 */
        set_error("章节加载失败，请检查网络连接");
        return false;
    }
    json_t *root = json_parse(body, len);

    if (!root) {
        set_error("章节返回数据异常");
        return false;
    }
    const json_t *chobj = json_get(root, "chapter");
    const char *text = json_str(json_get(chobj, "text"));
    if (!json_bool(json_get(root, "ok"), false) || !chobj || !text) {
        const char *ce = json_str(json_get(root, "chapter_error"));
        if (ce && ce[0]) copy_field(s_error, sizeof(s_error), ce);
        else set_error("章节内容为空，请稍后重试");
        json_free(root);
        return false;
    }
    char title[140];
    copy_field(title, sizeof(title), json_str(json_get(chobj, "title")));
    if (!title[0]) snprintf(title, sizeof(title), "第 %d 章", chapter + 1);
    size_t tlen = strlen(text);
    if (!set_text_buf(text, tlen)) {
        json_free(root);
        set_error("内存不足，无法打开本章");
        return false;
    }
    snprintf(s_title_buf, sizeof(s_title_buf), "%s", title);
    /* write cache: title line + text */
    char name[64], path[220];
    cache_name(id, chapter, name, sizeof(name));
    path_in_dir(path, sizeof(path), name);
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "%s\n", title);
        if (tlen > 0) fwrite(s_text_buf, 1, tlen, f);
        fclose(f);
    }
    json_free(root);
    return true;
}

const char *ed_online_text(void)
{
    return s_text_buf ? s_text_buf : "";
}

const char *ed_online_text_title(void)
{
    return s_title_buf;
}

/* ---------------- cookie ---------------- */

static void load_cookie(void)
{
    s_cookie[0] = 0;
    char path[220];
    path_in_dir(path, sizeof(path), "cookie.txt");
    int len = 0;
    char *data = read_all(path, &len);
    if (!data) return;
    copy_field(s_cookie, sizeof(s_cookie), data);
    free(data);
}

const char *ed_online_cookie(void)
{
    return s_cookie;
}

bool ed_online_set_cookie(const char *cookie)
{
    char clean[sizeof(s_cookie)];
    copy_field(clean, sizeof(clean), cookie ? cookie : "");
    snprintf(s_cookie, sizeof(s_cookie), "%s", clean);
    char path[220];
    path_in_dir(path, sizeof(path), "cookie.txt");
    if (!s_cookie[0]) {
        remove(path);
        return true;
    }
    return write_all(path, s_cookie, (int)strlen(s_cookie));
}

/* ---------------- init ---------------- */

void ed_online_init(void)
{
    snprintf(s_dir, sizeof(s_dir), "%s/online", ed_sys.data_dir[0] ? ed_sys.data_dir : "/nand/espdroid");
    ed_online_mkdir(s_dir);
    load_shelf();
    load_cookie();
    s_result_count = 0;
    s_keyword[0] = 0;
    s_error[0] = 0;
}
