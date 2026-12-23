/* 轻量 JSON — 单次解析使用块式 arena 统一分配节点/字符串/数组，json_free 一次释放
 * 避免成百上千次小 malloc/free 造成的碎片与解析开销。 */
#include "ed_json.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } jtype_t;

struct json_val {
    jtype_t type;
    struct jpool *pool; /* 仅根节点保存 arena，json_free(root) 统一释放 */
    union {
        bool b;
        double num;
        struct { char *s; int len; } str;
        struct { json_t **items; int count; int cap; } arr;
        struct { char **keys; json_t **vals; int count; int cap; } obj;
    } u;
};

#define JP_BLOCK_MIN 8192

typedef struct jp_block {
    struct jp_block *next;
    size_t used;
    size_t cap;
    uint8_t data[];
} jp_block_t;

typedef struct jpool {
    jp_block_t *head;
} jpool_t;

static void *jp_alloc(jpool_t *pool, size_t n)
{
    if (!pool || n == 0) return NULL;
    n = (n + 7U) & ~7U;
    jp_block_t *b = pool->head;
    if (!b || b->cap - b->used < n) {
        size_t cap = n > JP_BLOCK_MIN ? n : JP_BLOCK_MIN;
        b = (jp_block_t *)malloc(sizeof(jp_block_t) + cap);
        if (!b) return NULL;
        b->next = pool->head;
        b->used = 0;
        b->cap = cap;
        pool->head = b;
    }
    void *p = b->data + b->used;
    b->used += n;
    return p;
}

static void jp_pool_free(jpool_t *pool)
{
    if (!pool) return;
    jp_block_t *b = pool->head;
    while (b) {
        jp_block_t *next = b->next;
        free(b);
        b = next;
    }
    pool->head = NULL;
}

typedef struct {
    const char *p, *end;
    int depth;
    jpool_t *pool;
} jp_t;

static void skip_ws(jp_t *jp)
{
    while (jp->p < jp->end) {
        char c = *jp->p;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') jp->p++;
        else break;
    }
}

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool parse_hex4(jp_t *jp, uint32_t *out)
{
    if (jp->end - jp->p < 4) return false;
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        int h = hex_val(jp->p[i]);
        if (h < 0) return false;
        v = (v << 4) | (uint32_t)h;
    }
    jp->p += 4;
    *out = v;
    return true;
}

static inline void put_utf8(char *out, size_t *w, uint32_t cp)
{
    if (cp == 0) return;
    if (cp < 0x80) {
        out[(*w)++] = (char)cp;
    } else if (cp < 0x800) {
        out[(*w)++] = (char)(0xC0 | (cp >> 6));
        out[(*w)++] = (char)(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out[(*w)++] = (char)(0xE0 | (cp >> 12));
        out[(*w)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*w)++] = (char)(0x80 | (cp & 0x3F));
    } else {
        out[(*w)++] = (char)(0xF0 | (cp >> 18));
        out[(*w)++] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[(*w)++] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[(*w)++] = (char)(0x80 | (cp & 0x3F));
    }
}

/* jp->p 必须指向起始引号；直接在 arena 中产出 NUL 结尾字符串 */
static char *parse_string(jp_t *jp)
{
    if (jp->p >= jp->end || *jp->p != '"') return NULL;
    const char *start = ++jp->p;
    const char *r = start;
    bool escaped = false;
    while (r < jp->end) {
        char c = *r;
        if (c == '"') break;
        if (c == '\\') {
            escaped = true;
            r++;
            if (r >= jp->end) return NULL;
        }
        r++;
    }
    if (r >= jp->end) return NULL;
    size_t raw_len = (size_t)(r - start);
    char *out = (char *)jp_alloc(jp->pool, raw_len + 1);
    if (!out) return NULL;
    if (!escaped) {
        memcpy(out, start, raw_len);
        out[raw_len] = 0;
        jp->p = r + 1;
        return out;
    }
    jp->p = start;
    size_t w = 0;
    while (jp->p < r) {
        unsigned char c = (unsigned char)*jp->p++;
        if (c != '\\') {
            out[w++] = (char)c;
            continue;
        }
        if (jp->p >= r) return NULL;
        char e = *jp->p++;
        switch (e) {
        case '"': out[w++] = '"'; break;
        case '\\': out[w++] = '\\'; break;
        case '/': out[w++] = '/'; break;
        case 'b': out[w++] = '\b'; break;
        case 'f': out[w++] = '\f'; break;
        case 'n': out[w++] = '\n'; break;
        case 'r': out[w++] = '\r'; break;
        case 't': out[w++] = '\t'; break;
        case 'u': {
            uint32_t cp = 0;
            if (!parse_hex4(jp, &cp)) return NULL;
            if (cp >= 0xD800 && cp <= 0xDBFF && jp->end - jp->p >= 6 &&
                jp->p[0] == '\\' && jp->p[1] == 'u') {
                jp->p += 2;
                uint32_t lo = 0;
                if (!parse_hex4(jp, &lo)) return NULL;
                if (lo >= 0xDC00 && lo <= 0xDFFF) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                } else {
                    put_utf8(out, &w, cp);
                    cp = lo;
                }
            }
            put_utf8(out, &w, cp);
            break;
        }
        default:
            return NULL;
        }
    }
    out[w] = 0;
    jp->p = r + 1;
    return out;
}

static json_t *new_node(jp_t *jp, jtype_t t)
{
    json_t *v = (json_t *)jp_alloc(jp->pool, sizeof(json_t));
    if (!v) return NULL;
    memset(v, 0, sizeof(*v));
    v->type = t;
    return v;
}

static json_t *parse_value(jp_t *jp)
{
    skip_ws(jp);
    if (jp->p >= jp->end || jp->depth > 64) return NULL;
    char c = *jp->p;
    if (c == '{') {
        jp->p++;
        json_t *node = new_node(jp, J_OBJ);
        if (!node) return NULL;
        jp->depth++;
        skip_ws(jp);
        if (jp->p < jp->end && *jp->p == '}') {
            jp->p++;
            jp->depth--;
            return node;
        }
        for (;;) {
            skip_ws(jp);
            char *key = parse_string(jp);
            if (!key) return NULL;
            skip_ws(jp);
            if (jp->p >= jp->end || *jp->p != ':') return NULL;
            jp->p++;
            json_t *val = parse_value(jp);
            if (!val) return NULL;
            int n = node->u.obj.count;
            if (n >= node->u.obj.cap) {
                int ncap = node->u.obj.cap ? node->u.obj.cap * 2 : 4;
                char **nk = (char **)jp_alloc(jp->pool, (size_t)ncap * sizeof(char *));
                json_t **nv = (json_t **)jp_alloc(jp->pool, (size_t)ncap * sizeof(json_t *));
                if (!nk || !nv) return NULL;
                if (n > 0) {
                    memcpy(nk, node->u.obj.keys, (size_t)n * sizeof(char *));
                    memcpy(nv, node->u.obj.vals, (size_t)n * sizeof(json_t *));
                }
                node->u.obj.keys = nk;
                node->u.obj.vals = nv;
                node->u.obj.cap = ncap;
            }
            node->u.obj.keys[n] = key;
            node->u.obj.vals[n] = val;
            node->u.obj.count = n + 1;
            skip_ws(jp);
            if (jp->p < jp->end && *jp->p == ',') {
                jp->p++;
                continue;
            }
            if (jp->p < jp->end && *jp->p == '}') {
                jp->p++;
                jp->depth--;
                return node;
            }
            return NULL;
        }
    }
    if (c == '[') {
        jp->p++;
        json_t *node = new_node(jp, J_ARR);
        if (!node) return NULL;
        jp->depth++;
        skip_ws(jp);
        if (jp->p < jp->end && *jp->p == ']') {
            jp->p++;
            jp->depth--;
            return node;
        }
        for (;;) {
            json_t *val = parse_value(jp);
            if (!val) return NULL;
            int n = node->u.arr.count;
            if (n >= node->u.arr.cap) {
                int ncap = node->u.arr.cap ? node->u.arr.cap * 2 : 4;
                json_t **ni = (json_t **)jp_alloc(jp->pool, (size_t)ncap * sizeof(json_t *));
                if (!ni) return NULL;
                if (n > 0) memcpy(ni, node->u.arr.items, (size_t)n * sizeof(json_t *));
                node->u.arr.items = ni;
                node->u.arr.cap = ncap;
            }
            node->u.arr.items[n] = val;
            node->u.arr.count = n + 1;
            skip_ws(jp);
            if (jp->p < jp->end && *jp->p == ',') {
                jp->p++;
                continue;
            }
            if (jp->p < jp->end && *jp->p == ']') {
                jp->p++;
                jp->depth--;
                return node;
            }
            return NULL;
        }
    }
    if (c == '"') {
        char *s = parse_string(jp);
        if (!s) return NULL;
        json_t *node = new_node(jp, J_STR);
        if (!node) return NULL;
        node->u.str.s = s;
        node->u.str.len = (int)strlen(s);
        return node;
    }
    if (c == 't' && jp->end - jp->p >= 4 && memcmp(jp->p, "true", 4) == 0) {
        jp->p += 4;
        json_t *node = new_node(jp, J_BOOL);
        if (node) node->u.b = true;
        return node;
    }
    if (c == 'f' && jp->end - jp->p >= 5 && memcmp(jp->p, "false", 5) == 0) {
        jp->p += 5;
        json_t *node = new_node(jp, J_BOOL);
        if (node) node->u.b = false;
        return node;
    }
    if (c == 'n' && jp->end - jp->p >= 4 && memcmp(jp->p, "null", 4) == 0) {
        jp->p += 4;
        return new_node(jp, J_NULL);
    }
    if (c == '-' || (c >= '0' && c <= '9')) {
        char num[64];
        int n = 0;
        const char *q = jp->p;
        while (q < jp->end && n < (int)sizeof(num) - 1) {
            char ch = *q;
            if ((ch >= '0' && ch <= '9') || ch == '-' || ch == '+' || ch == '.' || ch == 'e' || ch == 'E') {
                num[n++] = ch;
                q++;
            } else {
                break;
            }
        }
        num[n] = 0;
        if (n == 0) return NULL;
        jp->p = q;
        json_t *node = new_node(jp, J_NUM);
        if (node) node->u.num = strtod(num, NULL);
        return node;
    }
    return NULL;
}

json_t *json_parse(const char *text, int len)
{
    if (!text || len <= 0) return NULL;
    jpool_t *pool = (jpool_t *)calloc(1, sizeof(jpool_t));
    if (!pool) return NULL;
    jp_t jp = {text, text + len, 0, pool};
    if (len >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
        (unsigned char)text[2] == 0xBF) {
        jp.p += 3;
    }
    json_t *root = parse_value(&jp);
    if (!root) {
        jp_pool_free(pool);
        free(pool);
        return NULL;
    }
    root->pool = pool;
    return root;
}

void json_free(json_t *v)
{
    if (!v || !v->pool) return;
    jpool_t *pool = v->pool;
    jp_pool_free(pool);
    free(pool);
}

const json_t *json_get(const json_t *v, const char *key)
{
    if (!v || v->type != J_OBJ || !key) return NULL;
    for (int i = 0; i < v->u.obj.count; i++) {
        if (strcmp(v->u.obj.keys[i], key) == 0) return v->u.obj.vals[i];
    }
    return NULL;
}

const json_t *json_at(const json_t *v, int index)
{
    if (!v || v->type != J_ARR || index < 0 || index >= v->u.arr.count) return NULL;
    return v->u.arr.items[index];
}

int json_count(const json_t *v)
{
    if (!v) return 0;
    if (v->type == J_ARR) return v->u.arr.count;
    if (v->type == J_OBJ) return v->u.obj.count;
    return 0;
}

const char *json_str(const json_t *v)
{
    if (!v || v->type != J_STR) return NULL;
    return v->u.str.s;
}

int json_int(const json_t *v, int def)
{
    if (!v) return def;
    if (v->type == J_NUM) return (int)v->u.num;
    if (v->type == J_BOOL) return v->u.b ? 1 : 0;
    if (v->type == J_STR) return atoi(v->u.str.s);
    return def;
}

bool json_bool(const json_t *v, bool def)
{
    if (!v) return def;
    if (v->type == J_BOOL) return v->u.b;
    if (v->type == J_NUM) return v->u.num != 0;
    if (v->type == J_STR) return v->u.str.s[0] != 0 && strcmp(v->u.str.s, "0") != 0 && strcmp(v->u.str.s, "false") != 0;
    return def;
}
