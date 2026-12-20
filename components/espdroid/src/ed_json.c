#include "ed_json.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

typedef enum { J_NULL, J_BOOL, J_NUM, J_STR, J_ARR, J_OBJ } jtype_t;

struct json_val {
    jtype_t type;
    union {
        bool b;
        double num;
        struct { char *s; int len; } str;
        struct { json_t **items; int count; } arr;
        struct { char **keys; json_t **vals; int count; } obj;
    } u;
};

typedef struct {
    const char *p, *end;
    int depth;
} jp_t;

static void skip_ws(jp_t *jp)
{
    while (jp->p < jp->end) {
        char c = *jp->p;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') jp->p++;
        else break;
    }
}

typedef struct {
    char *s;
    int len, cap;
    bool oom;
} jbuf_t;

static void jb_put(jbuf_t *b, char c)
{
    if (b->oom) return;
    if (b->len + 1 >= b->cap) {
        int nc = b->cap ? b->cap * 2 : 32;
        char *ns = (char *)realloc(b->s, (size_t)nc);
        if (!ns) {
            b->oom = true;
            return;
        }
        b->s = ns;
        b->cap = nc;
    }
    b->s[b->len++] = c;
}

static void jb_put_utf8(jbuf_t *b, uint32_t cp)
{
    if (cp == 0) return;
    if (cp < 0x80) {
        jb_put(b, (char)cp);
    } else if (cp < 0x800) {
        jb_put(b, (char)(0xC0 | (cp >> 6)));
        jb_put(b, (char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        jb_put(b, (char)(0xE0 | (cp >> 12)));
        jb_put(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
        jb_put(b, (char)(0x80 | (cp & 0x3F)));
    } else {
        jb_put(b, (char)(0xF0 | (cp >> 18)));
        jb_put(b, (char)(0x80 | ((cp >> 12) & 0x3F)));
        jb_put(b, (char)(0x80 | ((cp >> 6) & 0x3F)));
        jb_put(b, (char)(0x80 | (cp & 0x3F)));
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

/* jp->p must point at the opening quote. Returns NUL terminated string or NULL. */
static char *parse_string(jp_t *jp)
{
    if (jp->p >= jp->end || *jp->p != '"') return NULL;
    jp->p++;
    jbuf_t b = {0};
    while (jp->p < jp->end) {
        unsigned char c = (unsigned char)*jp->p++;
        if (c == '"') {
            jb_put(&b, 0);
            if (b.oom || !b.s) {
                free(b.s);
                return NULL;
            }
            return b.s;
        }
        if (c == '\\') {
            if (jp->p >= jp->end) break;
            char e = *jp->p++;
            switch (e) {
            case '"': jb_put(&b, '"'); break;
            case '\\': jb_put(&b, '\\'); break;
            case '/': jb_put(&b, '/'); break;
            case 'b': jb_put(&b, '\b'); break;
            case 'f': jb_put(&b, '\f'); break;
            case 'n': jb_put(&b, '\n'); break;
            case 'r': jb_put(&b, '\r'); break;
            case 't': jb_put(&b, '\t'); break;
            case 'u': {
                uint32_t cp = 0;
                if (!parse_hex4(jp, &cp)) goto fail;
                if (cp >= 0xD800 && cp <= 0xDBFF && jp->end - jp->p >= 6 &&
                    jp->p[0] == '\\' && jp->p[1] == 'u') {
                    jp->p += 2;
                    uint32_t lo = 0;
                    if (!parse_hex4(jp, &lo)) goto fail;
                    if (lo >= 0xDC00 && lo <= 0xDFFF) {
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    } else {
                        jb_put_utf8(&b, cp);
                        cp = lo;
                    }
                }
                jb_put_utf8(&b, cp);
                break;
            }
            default:
                goto fail;
            }
        } else {
            jb_put(&b, (char)c);
        }
    }
fail:
    free(b.s);
    return NULL;
}

static json_t *new_node(jtype_t t)
{
    json_t *v = (json_t *)calloc(1, sizeof(json_t));
    if (v) v->type = t;
    return v;
}

static json_t *parse_value(jp_t *jp)
{
    skip_ws(jp);
    if (jp->p >= jp->end || jp->depth > 64) return NULL;
    char c = *jp->p;
    if (c == '{') {
        jp->p++;
        json_t *node = new_node(J_OBJ);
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
            if (!key) {
                json_free(node);
                return NULL;
            }
            skip_ws(jp);
            if (jp->p >= jp->end || *jp->p != ':') {
                free(key);
                json_free(node);
                return NULL;
            }
            jp->p++;
            json_t *val = parse_value(jp);
            if (!val) {
                free(key);
                json_free(node);
                return NULL;
            }
            int n = node->u.obj.count;
            char **nk = (char **)realloc(node->u.obj.keys, (size_t)(n + 1) * sizeof(char *));
            json_t **nv = (json_t **)realloc(node->u.obj.vals, (size_t)(n + 1) * sizeof(json_t *));
            if (!nk || !nv) {
                if (nk) node->u.obj.keys = nk;
                if (nv) node->u.obj.vals = nv;
                free(key);
                json_free(val);
                json_free(node);
                return NULL;
            }
            node->u.obj.keys = nk;
            node->u.obj.vals = nv;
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
            json_free(node);
            return NULL;
        }
    }
    if (c == '[') {
        jp->p++;
        json_t *node = new_node(J_ARR);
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
            if (!val) {
                json_free(node);
                return NULL;
            }
            int n = node->u.arr.count;
            json_t **ni = (json_t **)realloc(node->u.arr.items, (size_t)(n + 1) * sizeof(json_t *));
            if (!ni) {
                json_free(val);
                json_free(node);
                return NULL;
            }
            node->u.arr.items = ni;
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
            json_free(node);
            return NULL;
        }
    }
    if (c == '"') {
        char *s = parse_string(jp);
        if (!s) return NULL;
        json_t *node = new_node(J_STR);
        if (!node) {
            free(s);
            return NULL;
        }
        node->u.str.s = s;
        node->u.str.len = (int)strlen(s);
        return node;
    }
    if (c == 't' && jp->end - jp->p >= 4 && memcmp(jp->p, "true", 4) == 0) {
        jp->p += 4;
        json_t *node = new_node(J_BOOL);
        if (node) node->u.b = true;
        return node;
    }
    if (c == 'f' && jp->end - jp->p >= 5 && memcmp(jp->p, "false", 5) == 0) {
        jp->p += 5;
        json_t *node = new_node(J_BOOL);
        if (node) node->u.b = false;
        return node;
    }
    if (c == 'n' && jp->end - jp->p >= 4 && memcmp(jp->p, "null", 4) == 0) {
        jp->p += 4;
        return new_node(J_NULL);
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
        json_t *node = new_node(J_NUM);
        if (node) node->u.num = strtod(num, NULL);
        return node;
    }
    return NULL;
}

json_t *json_parse(const char *text, int len)
{
    if (!text || len <= 0) return NULL;
    jp_t jp = {text, text + len, 0};
    if (len >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB &&
        (unsigned char)text[2] == 0xBF) {
        jp.p += 3;
    }
    return parse_value(&jp);
}

void json_free(json_t *v)
{
    if (!v) return;
    if (v->type == J_STR) {
        free(v->u.str.s);
    } else if (v->type == J_ARR) {
        for (int i = 0; i < v->u.arr.count; i++) json_free(v->u.arr.items[i]);
        free(v->u.arr.items);
    } else if (v->type == J_OBJ) {
        for (int i = 0; i < v->u.obj.count; i++) {
            free(v->u.obj.keys[i]);
            json_free(v->u.obj.vals[i]);
        }
        free(v->u.obj.keys);
        free(v->u.obj.vals);
    }
    free(v);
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
