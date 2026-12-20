#include "ed_books.h"

#include <string.h>

static const uint8_t *s_blob;
static size_t s_len;
static int s_books;

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

bool ed_books_init(const uint8_t *blob, size_t len)
{
    s_blob = blob;
    s_len = len;
    s_books = 0;
    if (!blob || len < 8 || memcmp(blob, "EDBK", 4) != 0) return false;
    s_books = (int)rd32(blob + 4);
    if (s_books > 64) s_books = 64;
    return s_books > 0;
}

int ed_books_count(void)
{
    return s_books;
}

static const uint8_t *book_at(int index)
{
    if (!s_blob || index < 0 || index >= s_books) return NULL;
    uint32_t off = rd32(s_blob + 8 + index * 4);
    if (off + 16 > s_len) return NULL;
    return s_blob + off;
}

static bool read_str(const uint8_t *base, const uint8_t **p, const uint8_t *end,
                     char *out, int outsz, const char **raw, int *raw_len)
{
    if (*p + 4 > end) return false;
    uint32_t len = rd32(*p);
    *p += 4;
    if (*p + len > end) return false;
    if (raw) *raw = (const char *)*p;
    if (raw_len) *raw_len = (int)len;
    if (out && outsz > 0) {
        int n = (int)len < outsz - 1 ? (int)len : outsz - 1;
        memcpy(out, *p, n);
        out[n] = 0;
    }
    *p += len;
    return true;
}

const ed_book_t *ed_books_get(int index)
{
    static ed_book_t b;
    const uint8_t *p = book_at(index);
    if (!p) return NULL;
    const uint8_t *end = s_blob + s_len;
    memset(&b, 0, sizeof(b));
    if (p + 16 > end) return NULL;
    b.id = (int)rd32(p);
    b.color_top = rd32(p + 4);
    b.color_bottom = rd32(p + 8);
    b.chapter_count = (int)rd32(p + 12);
    p += 16;
    if (!read_str(p, &p, end, b.title, sizeof(b.title), NULL, NULL)) return NULL;
    if (!read_str(p, &p, end, b.author, sizeof(b.author), NULL, NULL)) return NULL;
    if (!read_str(p, &p, end, b.category, sizeof(b.category), NULL, NULL)) return NULL;
    if (!read_str(p, &p, end, b.intro, sizeof(b.intro), NULL, NULL)) return NULL;
    return &b;
}

bool ed_books_chapter(int book_index, int chapter, const char **title, int *title_len,
                      const char **text, int *text_len)
{
    const uint8_t *p = book_at(book_index);
    if (!p) return false;
    const uint8_t *end = s_blob + s_len;
    if (p + 16 > end) return false;
    int count = (int)rd32(p + 12);
    if (chapter < 0 || chapter >= count) return false;
    p += 16;
    for (int i = 0; i < 4; i++) {
        if (!read_str(p, &p, end, NULL, 0, NULL, NULL)) return false;
    }
    for (int i = 0; i < chapter; i++) {
        if (!read_str(p, &p, end, NULL, 0, NULL, NULL)) return false;
        if (!read_str(p, &p, end, NULL, 0, NULL, NULL)) return false;
    }
    return read_str(p, &p, end, NULL, 0, title, title_len) &&
           read_str(p, &p, end, NULL, 0, text, text_len);
}
