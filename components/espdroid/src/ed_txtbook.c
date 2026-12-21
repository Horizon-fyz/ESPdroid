#include "ed_txtbook.h"

#include "ed_sys.h"

#include <ctype.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif

static void *txt_alloc(size_t n)
{
#ifdef ESP_PLATFORM
    return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    return malloc(n);
#endif
}

static void txt_free(void *p)
{
    if (!p) return;
#ifdef ESP_PLATFORM
    heap_caps_free(p);
#else
    free(p);
#endif
}

static ed_txt_book_t s_list[ED_TXT_MAX_BOOKS];
static int s_count;

static uint8_t *s_raw;
static const char *s_data;
static size_t s_data_len;
static bool s_open;
static char s_last_error[96];

static char s_filename[128];
static char s_title[96];
static char s_author[64];
static char s_intro[512];
static long s_size;

static int s_ch_count;
static char (*s_titles)[80];
static uint32_t *s_offs;
static uint32_t *s_lens;
static char *s_ch_buf;
static size_t s_ch_cap;
static int s_loaded_ch = -1;
static char s_ch_title[80];

static bool has_txt_ext(const char *name)
{
    size_t n = strlen(name);
    return n > 4 && strcasecmp(name + n - 4, ".txt") == 0;
}

static void trim_right(char *s)
{
    size_t n = strlen(s);
    while (n > 0 && (s[n - 1] == ' ' || s[n - 1] == '\t' || s[n - 1] == '\r' || s[n - 1] == '\n')) {
        s[--n] = 0;
    }
}

static void parse_filename_meta(const char *fn, char *title, int tsz, char *author, int asz)
{
    char stem[128];
    snprintf(stem, sizeof(stem), "%s", fn ? fn : "");
    size_t n = strlen(stem);
    if (n > 4 && strcasecmp(stem + n - 4, ".txt") == 0) stem[n - 4] = 0;
    title[0] = 0;
    author[0] = 0;
    static const char *seps[] = {" 作者：", " 作者:", "作者：", "作者:"};
    const char *sp = NULL;
    int sep_len = 0;
    for (size_t i = 0; i < sizeof(seps) / sizeof(seps[0]); i++) {
        const char *p = strstr(stem, seps[i]);
        if (p) {
            sp = p;
            sep_len = (int)strlen(seps[i]);
            break;
        }
    }
    if (sp) {
        int tl = (int)(sp - stem);
        if (tl >= tsz) tl = tsz - 1;
        memcpy(title, stem, (size_t)tl);
        title[tl] = 0;
        trim_right(title);
        snprintf(author, (size_t)asz, "%s", sp + sep_len);
        trim_right(author);
    } else {
        snprintf(title, (size_t)tsz, "%s", stem);
        trim_right(title);
    }
    if (!title[0]) snprintf(title, (size_t)tsz, "未命名");
}

static void fill_meta_from_head(const char *path, char *title, int tsz, char *author, int asz)
{
    FILE *f = fopen(path, "rb");
    if (!f) return;
    char buf[1024];
    size_t n = fread(buf, 1, sizeof(buf) - 1, f);
    fclose(f);
    buf[n] = 0;
    const char *p = buf;
    if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
    char line1[256] = {0}, line2[256] = {0};
    const char *nl = strchr(p, '\n');
    if (nl) {
        size_t l1 = (size_t)(nl - p);
        if (l1 >= sizeof(line1)) l1 = sizeof(line1) - 1;
        memcpy(line1, p, l1);
        line1[l1] = 0;
        trim_right(line1);
        p = nl + 1;
        nl = strchr(p, '\n');
        if (nl) {
            size_t l2 = (size_t)(nl - p);
            if (l2 >= sizeof(line2)) l2 = sizeof(line2) - 1;
            memcpy(line2, p, l2);
            line2[l2] = 0;
            trim_right(line2);
        }
    }
    if (!title[0] && line1[0]) snprintf(title, (size_t)tsz, "%s", line1);
    if (!author[0] && line2[0]) {
        const char *ap = NULL;
        if (strncmp(line2, "作者：", (int)strlen("作者：")) == 0) ap = line2 + (int)strlen("作者：");
        else if (strncmp(line2, "作者:", (int)strlen("作者:")) == 0) ap = line2 + (int)strlen("作者:");
        if (ap) snprintf(author, (size_t)asz, "%s", ap);
    }
}

static int book_cmp(const void *a, const void *b)
{
    const ed_txt_book_t *x = (const ed_txt_book_t *)a;
    const ed_txt_book_t *y = (const ed_txt_book_t *)b;
    return strcmp(x->title, y->title);
}

void ed_txt_scan(void)
{
    s_count = 0;
    const char *dirp = ed_sys.books_dir;
    if (!dirp[0]) return;
    DIR *d = opendir(dirp);
    if (!d) return;
    struct dirent *de;
    while ((de = readdir(d)) != NULL && s_count < ED_TXT_MAX_BOOKS) {
        if (de->d_name[0] == '.' || !has_txt_ext(de->d_name)) continue;
        char path[256];
        ed_path_join(path, sizeof(path), dirp, de->d_name);
        struct stat st;
        long sz = (stat(path, &st) == 0) ? (long)st.st_size : 0;
        if (sz <= 0) continue;
        ed_txt_book_t *b = &s_list[s_count];
        memset(b, 0, sizeof(*b));
        snprintf(b->filename, sizeof(b->filename), "%s", de->d_name);
        parse_filename_meta(de->d_name, b->title, sizeof(b->title), b->author, sizeof(b->author));
        if (!strstr(de->d_name, "作者：") && !strstr(de->d_name, "作者:")) {
            /* 文件名未带作者时，优先使用文件头里的书名与作者 */
            char stem[96];
            snprintf(stem, sizeof(stem), "%s", b->title);
            b->title[0] = 0;
            b->author[0] = 0;
            fill_meta_from_head(path, b->title, sizeof(b->title), b->author, sizeof(b->author));
            if (!b->title[0]) snprintf(b->title, sizeof(b->title), "%s", stem);
        }
        if (!b->author[0]) snprintf(b->author, sizeof(b->author), "本地导入");
        b->size = sz;
        s_count++;
    }
    closedir(d);
    qsort(s_list, (size_t)s_count, sizeof(s_list[0]), book_cmp);
}

int ed_txt_count(void)
{
    return s_count;
}

const ed_txt_book_t *ed_txt_get(int idx)
{
    if (idx < 0 || idx >= s_count) return NULL;
    return &s_list[idx];
}

const ed_txt_book_t *ed_txt_find(const char *filename)
{
    if (!filename) return NULL;
    for (int i = 0; i < s_count; i++) {
        if (strcmp(s_list[i].filename, filename) == 0) return &s_list[i];
    }
    return NULL;
}

static void selected_clear(void)
{
    txt_free(s_raw);
    txt_free(s_titles);
    txt_free(s_offs);
    txt_free(s_lens);
    txt_free(s_ch_buf);
    s_raw = NULL;
    s_data = NULL;
    s_data_len = 0;
    s_titles = NULL;
    s_offs = NULL;
    s_lens = NULL;
    s_ch_buf = NULL;
    s_ch_cap = 0;
    s_ch_count = 0;
    s_loaded_ch = -1;
    s_open = false;
    s_filename[0] = 0;
    s_title[0] = 0;
    s_author[0] = 0;
    s_intro[0] = 0;
    s_size = 0;
    s_ch_title[0] = 0;
}

static bool valid_utf8(const unsigned char *s, size_t n)
{
    size_t i = 0;
    while (i < n) {
        unsigned char c = s[i];
        if (c < 0x80) {
            i++;
        } else if (c >= 0xC2 && c <= 0xDF) {
            if (i + 1 >= n || (s[i + 1] & 0xC0) != 0x80) return false;
            i += 2;
        } else if (c == 0xE0) {
            if (i + 2 >= n || s[i + 1] < 0xA0 || s[i + 1] > 0xBF || (s[i + 2] & 0xC0) != 0x80) return false;
            i += 3;
        } else if ((c >= 0xE1 && c <= 0xEC) || c == 0xEE || c == 0xEF) {
            if (i + 2 >= n || (s[i + 1] & 0xC0) != 0x80 || (s[i + 2] & 0xC0) != 0x80) return false;
            i += 3;
        } else if (c == 0xED) {
            if (i + 2 >= n || s[i + 1] < 0x80 || s[i + 1] > 0x9F || (s[i + 2] & 0xC0) != 0x80) return false;
            i += 3;
        } else if (c == 0xF0) {
            if (i + 3 >= n || s[i + 1] < 0x90 || s[i + 1] > 0xBF || (s[i + 2] & 0xC0) != 0x80 ||
                (s[i + 3] & 0xC0) != 0x80) return false;
            i += 4;
        } else if (c >= 0xF1 && c <= 0xF3) {
            if (i + 3 >= n || (s[i + 1] & 0xC0) != 0x80 || (s[i + 2] & 0xC0) != 0x80 ||
                (s[i + 3] & 0xC0) != 0x80) return false;
            i += 4;
        } else if (c == 0xF4) {
            if (i + 3 >= n || s[i + 1] < 0x80 || s[i + 1] > 0x8F || (s[i + 2] & 0xC0) != 0x80 ||
                (s[i + 3] & 0xC0) != 0x80) return false;
            i += 4;
        } else {
            return false;
        }
    }
    return true;
}

static int decode_utf8(const char *p, const char *end, uint32_t *cp)
{
    if (p >= end) return 0;
    unsigned char c = (unsigned char)*p;
    if (c < 0x80) {
        *cp = c;
        return 1;
    }
    int n = 0;
    if ((c & 0xE0) == 0xC0) {
        *cp = c & 0x1F;
        n = 2;
    } else if ((c & 0xF0) == 0xE0) {
        *cp = c & 0x0F;
        n = 3;
    } else if ((c & 0xF8) == 0xF0) {
        *cp = c & 0x07;
        n = 4;
    } else {
        return 0;
    }
    if (p + n > end) return 0;
    for (int i = 1; i < n; i++) {
        unsigned char cc = (unsigned char)p[i];
        if ((cc & 0xC0) != 0x80) return 0;
        *cp = (*cp << 6) | (cc & 0x3F);
    }
    return n;
}

static bool starts_with(const char *p, const char *end, const char *lit)
{
    size_t n = strlen(lit);
    return (size_t)(end - p) >= n && memcmp(p, lit, n) == 0;
}

static bool is_num_cp(uint32_t cp)
{
    if (cp >= '0' && cp <= '9') return true;
    switch (cp) {
    case 0x96F6: /* 零 */
    case 0x4E00: /* 一 */
    case 0x4E8C: /* 二 */
    case 0x4E09: /* 三 */
    case 0x56DB: /* 四 */
    case 0x4E94: /* 五 */
    case 0x516D: /* 六 */
    case 0x4E03: /* 七 */
    case 0x516B: /* 八 */
    case 0x4E5D: /* 九 */
    case 0x5341: /* 十 */
    case 0x767E: /* 百 */
    case 0x5343: /* 千 */
    case 0x4E07: /* 万 */
    case 0x4E24: /* 两 */
        return true;
    default:
        return false;
    }
}

static bool is_chapter_line(const char *p, const char *end)
{
    int len = (int)(end - p);
    if (len <= 0 || len > 140) return false;
    if (p[0] == ' ' || p[0] == '\t') return false;
    static const char *prefixes[] = {"序章", "楔子", "番外", "尾声", "后记", "终章", "引子"};
    for (size_t i = 0; i < sizeof(prefixes) / sizeof(prefixes[0]); i++) {
        if (starts_with(p, end, prefixes[i])) return true;
    }
    if (!starts_with(p, end, "第")) return false;
    const char *q = p + 3;
    int digits = 0;
    while (q < end && digits < 10) {
        uint32_t cp = 0;
        int n = decode_utf8(q, end, &cp);
        if (n <= 0 || !is_num_cp(cp)) break;
        q += n;
        digits++;
    }
    if (digits == 0) return false;
    uint32_t cp = 0;
    int n = decode_utf8(q, end, &cp);
    if (n <= 0) return false;
    return cp == 0x7AE0 /* 章 */ || cp == 0x56DE /* 回 */ || cp == 0x8282 /* 节 */ || cp == 0x5377 /* 卷 */;
}

static void copy_utf8_trunc(char *dst, size_t dstsz, const char *src, size_t len)
{
    if (dstsz == 0) return;
    size_t n = len < dstsz - 1 ? len : dstsz - 1;
    while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80) n--;
    memcpy(dst, src, n);
    dst[n] = 0;
    trim_right(dst);
}

static void parse_intro(const char *p, size_t len)
{
    s_intro[0] = 0;
    const char *end = p + len;
    while (p < end) {
        const char *nl = memchr(p, '\n', (size_t)(end - p));
        const char *le = nl ? nl : end;
        const char *lt = le;
        while (lt > p && (lt[-1] == '\r' || lt[-1] == ' ')) lt--;
        if (starts_with(p, lt, "简介：") || starts_with(p, lt, "简介:")) {
            const char *st = p + (starts_with(p, lt, "简介：") ? strlen("简介：") : strlen("简介:"));
            size_t n = (size_t)(end - st);
            copy_utf8_trunc(s_intro, sizeof(s_intro), st, n);
            /* collapse empty leading lines and excessive blank lines for compact display */
            char *r = s_intro, *w = s_intro;
            bool prev_nl = false;
            bool first = true;
            while (*r) {
                if (*r == '\r') {
                    r++;
                    continue;
                }
                if (*r == '\n') {
                    if (first || prev_nl) {
                        r++;
                        continue;
                    }
                    prev_nl = true;
                    *w++ = ' ';
                    r++;
                    continue;
                }
                if (*r == ' ' && *w == ' ' && w > s_intro && w[-1] == ' ') {
                    r++;
                    continue;
                }
                first = false;
                prev_nl = false;
                *w++ = *r++;
            }
            *w = 0;
            trim_right(s_intro);
            return;
        }
        if (!nl) break;
        p = nl + 1;
    }
}

bool ed_txt_open(const char *filename)
{
    selected_clear();
    s_last_error[0] = 0;
    if (!filename || !filename[0]) {
        snprintf(s_last_error, sizeof(s_last_error), "无效的书名");
        return false;
    }
    const char *dirp = ed_sys.books_dir;
    if (!dirp[0]) {
        snprintf(s_last_error, sizeof(s_last_error), "存储目录不可用");
        return false;
    }
    char path[256];
    ed_path_join(path, sizeof(path), dirp, filename);
    FILE *f = fopen(path, "rb");
    if (!f) {
        snprintf(s_last_error, sizeof(s_last_error), "无法打开本地文件");
        return false;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        snprintf(s_last_error, sizeof(s_last_error), "读取文件失败");
        return false;
    }
    long sz = ftell(f);
    if (sz <= 0) {
        fclose(f);
        snprintf(s_last_error, sizeof(s_last_error), "文件为空");
        return false;
    }
    if (sz > 24 * 1024 * 1024) {
        fclose(f);
        snprintf(s_last_error, sizeof(s_last_error), "文件过大（上限 24MB）");
        return false;
    }
    fseek(f, 0, SEEK_SET);
    s_raw = (uint8_t *)txt_alloc((size_t)sz + 1);
    if (!s_raw) {
        fclose(f);
        snprintf(s_last_error, sizeof(s_last_error), "内存不足");
        return false;
    }
    size_t got = fread(s_raw, 1, (size_t)sz, f);
    fclose(f);
    if (got != (size_t)sz) {
        selected_clear();
        snprintf(s_last_error, sizeof(s_last_error), "读取文件不完整");
        return false;
    }
    s_raw[got] = 0;
    size_t bom = 0;
    if (got >= 3 && s_raw[0] == 0xEF && s_raw[1] == 0xBB && s_raw[2] == 0xBF) bom = 3;
    if (!valid_utf8(s_raw + bom, got - bom)) {
        selected_clear();
        snprintf(s_last_error, sizeof(s_last_error), "仅支持 UTF-8 编码的 TXT");
        return false;
    }
    s_data = (const char *)s_raw + bom;
    s_data_len = got - bom;
    s_size = (long)got;

    const ed_txt_book_t *meta = ed_txt_find(filename);
    snprintf(s_filename, sizeof(s_filename), "%s", filename);
    if (meta) {
        snprintf(s_title, sizeof(s_title), "%s", meta->title);
        snprintf(s_author, sizeof(s_author), "%s", meta->author);
    } else {
        parse_filename_meta(filename, s_title, sizeof(s_title), s_author, sizeof(s_author));
    }

    int cap = 64;
    s_titles = (char (*)[80])txt_alloc((size_t)cap * sizeof(s_titles[0]));
    s_offs = (uint32_t *)txt_alloc((size_t)cap * sizeof(uint32_t));
    s_lens = (uint32_t *)txt_alloc((size_t)cap * sizeof(uint32_t));
    if (!s_titles || !s_offs || !s_lens) {
        selected_clear();
        snprintf(s_last_error, sizeof(s_last_error), "内存不足");
        return false;
    }
    s_ch_count = 0;
    int cur_ch = -1;
    size_t first_head = 0;
    bool have_head = false;
    size_t pos = 0;
    while (pos < s_data_len) {
        const char *line = s_data + pos;
        const char *nl = memchr(line, '\n', s_data_len - pos);
        size_t next = nl ? (size_t)(nl - s_data) + 1 : s_data_len;
        const char *le = nl ? nl : s_data + s_data_len;
        while (le > line && le[-1] == '\r') le--;
        if (is_chapter_line(line, le)) {
            if (!have_head) {
                first_head = pos;
                have_head = true;
            }
            if (cur_ch >= 0) {
                size_t b = s_offs[cur_ch];
                size_t e = pos;
                while (e > b && (s_data[e - 1] == '\n' || s_data[e - 1] == '\r')) e--;
                s_lens[cur_ch] = (uint32_t)(e > b ? e - b : 0);
            }
            if (s_ch_count >= cap) {
                int ncap = cap * 2;
                char (*nt)[80] = (char (*)[80])txt_alloc((size_t)ncap * sizeof(nt[0]));
                uint32_t *no = (uint32_t *)txt_alloc((size_t)ncap * sizeof(uint32_t));
                uint32_t *nl2 = (uint32_t *)txt_alloc((size_t)ncap * sizeof(uint32_t));
                if (!nt || !no || !nl2) {
                    txt_free(nt);
                    txt_free(no);
                    txt_free(nl2);
                    break;
                }
                memcpy(nt, s_titles, (size_t)s_ch_count * sizeof(nt[0]));
                memcpy(no, s_offs, (size_t)s_ch_count * sizeof(uint32_t));
                memcpy(nl2, s_lens, (size_t)s_ch_count * sizeof(uint32_t));
                txt_free(s_titles);
                txt_free(s_offs);
                txt_free(s_lens);
                s_titles = nt;
                s_offs = no;
                s_lens = nl2;
                cap = ncap;
            }
            copy_utf8_trunc(s_titles[s_ch_count], sizeof(s_titles[0]), line, (size_t)(le - line));
            size_t b = next;
            while (b < s_data_len && (s_data[b] == '\n' || s_data[b] == '\r')) b++;
            s_offs[s_ch_count] = (uint32_t)b;
            s_lens[s_ch_count] = 0;
            cur_ch = s_ch_count;
            s_ch_count++;
        }
        pos = next;
    }
    if (s_ch_count == 0) {
        copy_utf8_trunc(s_titles[0], sizeof(s_titles[0]), "全文", strlen("全文"));
        s_offs[0] = 0;
        s_lens[0] = (uint32_t)s_data_len;
        s_ch_count = 1;
    } else if (cur_ch >= 0) {
        size_t b = s_offs[cur_ch];
        size_t e = s_data_len;
        while (e > b && (s_data[e - 1] == '\n' || s_data[e - 1] == '\r')) e--;
        s_lens[cur_ch] = (uint32_t)(e > b ? e - b : 0);
    }
    parse_intro(s_data, have_head ? first_head : (s_data_len < 2048 ? s_data_len : 2048));

    /* Fallback metadata from file head when filename did not carry it */
    if (!s_title[0] || !s_author[0] || !strcmp(s_author, "本地导入")) {
        if (!strcmp(s_author, "本地导入")) s_author[0] = 0;
        char stem[96];
        snprintf(stem, sizeof(stem), "%s", s_title);
        bool has_author_sep = strstr(filename, "作者：") || strstr(filename, "作者:");
        if (!has_author_sep) s_title[0] = 0;
        fill_meta_from_head(path, s_title, sizeof(s_title), s_author, sizeof(s_author));
        if (!s_title[0]) snprintf(s_title, sizeof(s_title), "%s", stem);
    }
    if (!s_title[0]) snprintf(s_title, sizeof(s_title), "未命名");
    if (!s_author[0]) snprintf(s_author, sizeof(s_author), "本地导入");
    s_open = true;
    s_loaded_ch = -1;
    return true;
}

bool ed_txt_selected(void)
{
    return s_open;
}

const char *ed_txt_last_error(void)
{
    return s_last_error;
}

const char *ed_txt_filename(void)
{
    return s_filename;
}

const char *ed_txt_book_title(void)
{
    return s_title;
}

const char *ed_txt_book_author(void)
{
    return s_author;
}

const char *ed_txt_book_intro(void)
{
    return s_intro;
}

long ed_txt_book_size(void)
{
    return s_size;
}

int ed_txt_chapter_count(void)
{
    return s_open ? s_ch_count : 0;
}

const char *ed_txt_chapter_title(int ch)
{
    if (!s_open || ch < 0 || ch >= s_ch_count) return "";
    return s_titles[ch];
}

bool ed_txt_load_chapter(int ch)
{
    if (!s_open || ch < 0 || ch >= s_ch_count) return false;
    if (s_loaded_ch == ch && s_ch_buf) return true;
    uint32_t off = s_offs[ch];
    uint32_t len = s_lens[ch];
    if ((size_t)len + 1 > s_ch_cap) {
        size_t ncap = (size_t)len + 1;
        if (ncap < 4096) ncap = 4096;
        char *nb = (char *)txt_alloc(ncap);
        if (!nb) return false;
        txt_free(s_ch_buf);
        s_ch_buf = nb;
        s_ch_cap = ncap;
    }
    memcpy(s_ch_buf, s_data + off, len);
    s_ch_buf[len] = 0;
    s_loaded_ch = ch;
    snprintf(s_ch_title, sizeof(s_ch_title), "%s", s_titles[ch]);
    return true;
}

const char *ed_txt_text(void)
{
    return s_ch_buf ? s_ch_buf : "";
}
