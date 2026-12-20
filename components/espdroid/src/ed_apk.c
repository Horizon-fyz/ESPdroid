#include "ed_apk.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#include "stb_image.h"

#define LOG_TAG "ed_apk"

/* ------------------------------------------------------------------ */
/* little-endian helpers                                               */

static inline uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static inline uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void set_err(char *err, size_t errsz, const char *msg)
{
    if (err && errsz) snprintf(err, errsz, "%s", msg);
    printf("[%s] %s\n", LOG_TAG, msg);
}

/* ------------------------------------------------------------------ */
/* ZIP reader                                                          */

typedef struct {
    FILE *fp;
    uint32_t cd_off;
    uint32_t cd_size;
    uint32_t count;
    uint32_t iter;
    uint32_t file_size;
} zip_t;

typedef struct {
    char name[256];
    uint16_t method;
    uint32_t comp_size;
    uint32_t uncomp_size;
    uint32_t local_off;
} zip_entry_t;

static bool zip_open(zip_t *z, const char *path)
{
    memset(z, 0, sizeof(*z));
    z->fp = fopen(path, "rb");
    if (!z->fp) return false;
    if (fseek(z->fp, 0, SEEK_END) != 0) goto fail;
    long fsz = ftell(z->fp);
    if (fsz < 22) goto fail;
    z->file_size = (uint32_t)fsz;
    uint32_t tail = z->file_size > 66000 ? 66000 : z->file_size;
    uint8_t *buf = (uint8_t *)malloc(tail);
    if (!buf) goto fail;
    if (fseek(z->fp, (long)(z->file_size - tail), SEEK_SET) != 0 ||
        fread(buf, 1, tail, z->fp) != tail) {
        free(buf);
        goto fail;
    }
    int found = -1;
    for (int i = (int)tail - 22; i >= 0; i--) {
        if (rd32(buf + i) == 0x06054b50u) {
            found = i;
            break;
        }
    }
    if (found < 0) {
        free(buf);
        goto fail;
    }
    uint32_t entries = rd16(buf + found + 10);
    uint32_t cd_size = rd32(buf + found + 12);
    uint32_t cd_off = rd32(buf + found + 16);
    free(buf);
    if (entries == 0xFFFF || cd_off == 0xFFFFFFFFu) goto fail; /* ZIP64 unsupported */
    if ((uint64_t)cd_off + cd_size > z->file_size) goto fail;
    z->cd_off = cd_off;
    z->cd_size = cd_size;
    z->count = entries;
    z->iter = cd_off;
    return true;

fail:
    if (z->fp) fclose(z->fp);
    z->fp = NULL;
    return false;
}

static void zip_close(zip_t *z)
{
    if (z->fp) fclose(z->fp);
    z->fp = NULL;
}

static bool zip_next(zip_t *z, zip_entry_t *e)
{
    if (!z->fp || z->iter + 46 > z->cd_off + z->cd_size) return false;
    uint8_t hdr[46];
    if (fseek(z->fp, (long)z->iter, SEEK_SET) != 0) return false;
    if (fread(hdr, 1, 46, z->fp) != 46) return false;
    if (rd32(hdr) != 0x02014b50u) return false;
    uint16_t nlen = rd16(hdr + 28);
    uint16_t elen = rd16(hdr + 30);
    uint16_t clen = rd16(hdr + 32);
    if (nlen >= sizeof(e->name)) return false;
    e->method = rd16(hdr + 10);
    e->comp_size = rd32(hdr + 20);
    e->uncomp_size = rd32(hdr + 24);
    e->local_off = rd32(hdr + 42);
    if (fread(e->name, 1, nlen, z->fp) != nlen) return false;
    e->name[nlen] = 0;
    z->iter += 46u + nlen + elen + clen;
    return true;
}

static bool zip_find(zip_t *z, const char *name, zip_entry_t *out)
{
    z->iter = z->cd_off;
    zip_entry_t e;
    while (zip_next(z, &e)) {
        if (strcmp(e.name, name) == 0) {
            if (out) *out = e;
            return true;
        }
    }
    return false;
}

static void zip_rewind(zip_t *z)
{
    z->iter = z->cd_off;
}

static uint8_t *zip_extract(zip_t *z, const zip_entry_t *e, uint32_t max_size, uint32_t *out_len)
{
    if (!z->fp) return NULL;
    if (e->uncomp_size > max_size) return NULL;
    if (e->comp_size > max_size * 2 + 1024) return NULL;
    uint8_t lh[30];
    if (fseek(z->fp, (long)e->local_off, SEEK_SET) != 0) return NULL;
    if (fread(lh, 1, 30, z->fp) != 30) return NULL;
    if (rd32(lh) != 0x04034b50u) return NULL;
    uint16_t nlen = rd16(lh + 26), elen = rd16(lh + 28);
    uint32_t data_off = e->local_off + 30u + nlen + elen;
    if (data_off + e->comp_size > z->file_size) return NULL;

    if (e->method == 0) {
        if (e->comp_size != e->uncomp_size) return NULL;
        uint8_t *out = (uint8_t *)malloc(e->uncomp_size ? e->uncomp_size : 1);
        if (!out) return NULL;
        if (fseek(z->fp, (long)data_off, SEEK_SET) != 0) {
            free(out);
            return NULL;
        }
        if (e->uncomp_size && fread(out, 1, e->uncomp_size, z->fp) != e->uncomp_size) {
            free(out);
            return NULL;
        }
        if (out_len) *out_len = e->uncomp_size;
        return out;
    }
    if (e->method != 8) return NULL;

    uint8_t *comp = (uint8_t *)malloc(e->comp_size ? e->comp_size : 1);
    if (!comp) return NULL;
    if (fseek(z->fp, (long)data_off, SEEK_SET) != 0 ||
        (e->comp_size && fread(comp, 1, e->comp_size, z->fp) != e->comp_size)) {
        free(comp);
        return NULL;
    }
    int out_len2 = 0;
    char *decoded = stbi_zlib_decode_noheader_malloc((const char *)comp, (int)e->comp_size, &out_len2);
    free(comp);
    if (!decoded) return NULL;
    if ((uint32_t)out_len2 != e->uncomp_size) {
        free(decoded);
        return NULL;
    }
    if (out_len) *out_len = (uint32_t)out_len2;
    return (uint8_t *)decoded;
}

/* ------------------------------------------------------------------ */
/* ResStringPool                                                       */

typedef struct {
    const uint8_t *chunk;
    uint32_t size;
    uint32_t count;
    uint32_t strings_start;
    uint32_t flags;
    uint32_t header_size;
} strpool_t;

static bool strpool_init(strpool_t *sp, const uint8_t *chunk, uint32_t avail)
{
    memset(sp, 0, sizeof(*sp));
    if (avail < 28) return false;
    uint16_t type = rd16(chunk);
    uint16_t hsz = rd16(chunk + 2);
    uint32_t sz = rd32(chunk + 4);
    if (type != 0x0001 || hsz < 28 || sz < hsz || sz > avail) return false;
    sp->chunk = chunk;
    sp->header_size = hsz;
    sp->size = sz;
    sp->count = rd32(chunk + 8);
    sp->flags = rd32(chunk + 16);
    sp->strings_start = rd32(chunk + 20);
    if (hsz + (uint64_t)sp->count * 4 > sz) return false;
    return true;
}

static void utf16_to_utf8(const uint8_t *src, int u16_len, char *out, int outsz)
{
    int o = 0;
    for (int i = 0; i < u16_len; i++) {
        uint32_t cp = rd16(src + i * 2);
        if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < u16_len) {
            uint32_t lo = rd16(src + (i + 1) * 2);
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                i++;
            }
        }
        if (cp < 0x80) {
            if (o + 1 >= outsz) break;
            out[o++] = (char)cp;
        } else if (cp < 0x800) {
            if (o + 2 >= outsz) break;
            out[o++] = (char)(0xC0 | (cp >> 6));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            if (o + 3 >= outsz) break;
            out[o++] = (char)(0xE0 | (cp >> 12));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        } else {
            if (o + 4 >= outsz) break;
            out[o++] = (char)(0xF0 | (cp >> 18));
            out[o++] = (char)(0x80 | ((cp >> 12) & 0x3F));
            out[o++] = (char)(0x80 | ((cp >> 6) & 0x3F));
            out[o++] = (char)(0x80 | (cp & 0x3F));
        }
    }
    out[o] = 0;
}

static int strpool_get(const strpool_t *sp, uint32_t idx, char *out, int outsz)
{
    if (!out || outsz <= 0) return 0;
    out[0] = 0;
    if (!sp->chunk || idx >= sp->count) return 0;
    uint32_t off = rd32(sp->chunk + sp->header_size + idx * 4);
    uint64_t pos = (uint64_t)sp->strings_start + off;
    if (pos >= sp->size) return 0;
    const uint8_t *p = sp->chunk + pos;
    const uint8_t *end = sp->chunk + sp->size;
    if (sp->flags & 0x100) {
        /* UTF-8: u16 length (1-2 bytes), u8 byte length (1-2 bytes) */
        if (p >= end) return 0;
        if (*p & 0x80) p += 2; else p += 1;
        if (p >= end) return 0;
        uint32_t len;
        if (*p & 0x80) {
            if (p + 1 >= end) return 0;
            len = ((uint32_t)(p[0] & 0x7F) << 8) | p[1];
            p += 2;
        } else {
            len = *p++;
        }
        if (p + len > end) len = (uint32_t)(end - p);
        if ((int)len >= outsz) len = (uint32_t)outsz - 1;
        memcpy(out, p, len);
        out[len] = 0;
        return (int)len;
    }
    /* UTF-16 */
    if (p + 2 > end) return 0;
    uint32_t len = rd16(p);
    p += 2;
    if (len & 0x8000) {
        if (p + 2 > end) return 0;
        len = ((len & 0x7FFF) << 16) | rd16(p);
        p += 2;
    }
    if (p + (uint64_t)len * 2 > end) len = (uint32_t)((end - p) / 2);
    utf16_to_utf8(p, (int)len, out, outsz);
    return (int)strlen(out);
}

/* ------------------------------------------------------------------ */
/* Binary AndroidManifest (AXML)                                       */

typedef struct {
    uint32_t name_idx;
    uint32_t raw_idx;
    uint32_t res_id;
    uint8_t data_type;
    uint32_t data;
} axml_attr_t;

typedef struct {
    char name[28];
    bool is_activity;
    bool is_intent_filter;
    char act_name[160];
    bool act_main;
    bool act_launcher;
    bool consumed; /* activity finalization guard */
} axml_frame_t;

static void manifest_init(ed_manifest_t *m)
{
    memset(m, 0, sizeof(*m));
}

static void copy_str(char *dst, int dstsz, const char *src)
{
    if (dstsz <= 0) return;
    snprintf(dst, dstsz, "%s", src ? src : "");
}

static void add_perm(ed_manifest_t *m, const char *name)
{
    if (!name || !name[0]) return;
    if (m->perm_count >= 24) return;
    for (int i = 0; i < m->perm_count; i++) {
        if (strcmp(m->perms[i], name) == 0) return;
    }
    copy_str(m->perms[m->perm_count], sizeof(m->perms[0]), name);
    m->perm_count++;
}

static bool attr_name_is(const strpool_t *sp, const axml_attr_t *a, const char *name)
{
    if (!a->name_idx) return false;
    char buf[40];
    strpool_get(sp, a->name_idx, buf, sizeof(buf));
    return strcmp(buf, name) == 0;
}

static bool attr_get_str(const strpool_t *sp, const axml_attr_t *a, char *out, int outsz)
{
    if (a->raw_idx != 0xFFFFFFFFu && a->raw_idx != 0) {
        strpool_get(sp, a->raw_idx, out, outsz);
        return out[0] != 0;
    }
    if (a->data_type == 0x03) {
        strpool_get(sp, a->data, out, outsz);
        return out[0] != 0;
    }
    if (a->data_type >= 0x10 && a->data_type <= 0x1F) {
        snprintf(out, outsz, "%d", (int)(int32_t)a->data);
        return true;
    }
    out[0] = 0;
    return false;
}

static int attr_get_int(const strpool_t *sp, const axml_attr_t *a, int def)
{
    if (a->data_type >= 0x10 && a->data_type <= 0x1F) return (int32_t)a->data;
    char buf[32];
    if (attr_get_str(sp, a, buf, sizeof(buf)) && buf[0]) return atoi(buf);
    return def;
}

static const axml_attr_t *find_attr(const strpool_t *sp, const axml_attr_t *attrs, int n,
                                    uint32_t res_id, const char *name)
{
    for (int i = 0; i < n; i++) {
        if (res_id && attrs[i].res_id == res_id) return &attrs[i];
    }
    if (name) {
        for (int i = 0; i < n; i++) {
            if (attr_name_is(sp, &attrs[i], name)) return &attrs[i];
        }
    }
    return NULL;
}

static bool axml_parse(const uint8_t *data, size_t len, ed_manifest_t *m)
{
    manifest_init(m);
    if (len < 8 || rd16(data) != 0x0003) return false;
    uint32_t file_hdr = rd16(data + 2);
    uint32_t off = file_hdr < 8 ? 8 : file_hdr;
    strpool_t sp;
    bool have_pool = false;
    const uint32_t *resmap = NULL;
    uint32_t resmap_count = 0;
    axml_frame_t stack[40];
    int depth = 0;

    while (off + 8 <= len) {
        const uint8_t *chunk = data + off;
        uint16_t ctype = rd16(chunk);
        uint16_t chdr = rd16(chunk + 2);
        uint32_t csize = rd32(chunk + 4);
        if (csize < 8 || chdr < 8 || chdr > csize || off + csize > len) break;

        if (ctype == 0x0001) {
            if (!have_pool && strpool_init(&sp, chunk, csize)) have_pool = true;
        } else if (ctype == 0x0180) {
            resmap = (const uint32_t *)(chunk + 8);
            resmap_count = (csize - 8) / 4;
        } else if (ctype == 0x0102 && have_pool) {
            if (csize < 36) { off += csize; continue; }
            uint32_t name_idx = rd32(chunk + 20);
            uint16_t attr_start = rd16(chunk + 24);
            uint16_t attr_size = rd16(chunk + 26);
            uint16_t attr_count = rd16(chunk + 28);
            if (attr_start < 20) attr_start = 20;
            if (attr_size < 20) attr_size = 20;
            uint32_t attrs_off = chdr + attr_start;
            if ((uint64_t)attrs_off + (uint64_t)attr_count * attr_size > csize) attr_count = 0;
            axml_attr_t attrs[40];
            if (attr_count > 40) attr_count = 40;
            for (int i = 0; i < attr_count; i++) {
                const uint8_t *ap = chunk + attrs_off + i * attr_size;
                attrs[i].name_idx = rd32(ap + 4);
                attrs[i].raw_idx = rd32(ap + 8);
                attrs[i].data_type = ap[15];
                attrs[i].data = rd32(ap + 16);
                attrs[i].res_id = (attrs[i].name_idx < resmap_count && resmap) ? resmap[attrs[i].name_idx] : 0;
            }
            char ename[28];
            strpool_get(&sp, name_idx, ename, sizeof(ename));
            if (depth < 40) {
                axml_frame_t *f = &stack[depth];
                memset(f, 0, sizeof(*f));
                copy_str(f->name, sizeof(f->name), ename);
            }
            int my = depth < 40 ? depth : 39;
            if (depth < 40) depth++;

            if (strcmp(ename, "manifest") == 0) {
                const axml_attr_t *a = find_attr(&sp, attrs, attr_count, 0, "package");
                char buf[128];
                if (a && attr_get_str(&sp, a, buf, sizeof(buf))) copy_str(m->package, sizeof(m->package), buf);
                a = find_attr(&sp, attrs, attr_count, 0x0101021b, "versionCode");
                if (a) m->version_code = attr_get_int(&sp, a, 0);
                a = find_attr(&sp, attrs, attr_count, 0x0101021c, "versionName");
                if (a && attr_get_str(&sp, a, buf, sizeof(buf))) copy_str(m->version_name, sizeof(m->version_name), buf);
                a = find_attr(&sp, attrs, attr_count, 0x01010572, "compileSdkVersion");
                if (a) m->compile_sdk = attr_get_int(&sp, a, 0);
            } else if (strcmp(ename, "uses-sdk") == 0) {
                const axml_attr_t *a = find_attr(&sp, attrs, attr_count, 0x0101020c, "minSdkVersion");
                if (a) m->min_sdk = attr_get_int(&sp, a, 0);
                a = find_attr(&sp, attrs, attr_count, 0x01010270, "targetSdkVersion");
                if (a) m->target_sdk = attr_get_int(&sp, a, 0);
            } else if (strcmp(ename, "uses-permission") == 0 || strcmp(ename, "uses-permission-sdk-23") == 0) {
                const axml_attr_t *a = find_attr(&sp, attrs, attr_count, 0x01010003, "name");
                char buf[80];
                if (a && attr_get_str(&sp, a, buf, sizeof(buf))) add_perm(m, buf);
            } else if (strcmp(ename, "application") == 0) {
                const axml_attr_t *a = find_attr(&sp, attrs, attr_count, 0x01010001, "label");
                if (a) {
                    if (a->data_type == 0x01 && a->data) {
                        m->label_ref = a->data;
                    } else {
                        char buf[128];
                        if (attr_get_str(&sp, a, buf, sizeof(buf)) && buf[0] != '@')
                            copy_str(m->label, sizeof(m->label), buf);
                    }
                }
                a = find_attr(&sp, attrs, attr_count, 0x01010002, "icon");
                if (a) {
                    if (a->data_type == 0x01 && a->data) {
                        m->icon_ref = a->data;
                    } else {
                        char buf[192];
                        if (attr_get_str(&sp, a, buf, sizeof(buf)) && buf[0] != '@')
                            copy_str(m->icon_path, sizeof(m->icon_path), buf);
                    }
                }
            } else if (strcmp(ename, "activity") == 0 || strcmp(ename, "activity-alias") == 0) {
                if (my >= 0) {
                    stack[my].is_activity = true;
                    m->activity_count++;
                    const axml_attr_t *a = find_attr(&sp, attrs, attr_count, 0x01010003, "name");
                    char buf[160];
                    if (a && attr_get_str(&sp, a, buf, sizeof(buf)))
                        copy_str(stack[my].act_name, sizeof(stack[my].act_name), buf);
                }
            } else if (strcmp(ename, "intent-filter") == 0) {
                if (my >= 0) stack[my].is_intent_filter = true;
            } else if (strcmp(ename, "action") == 0) {
                const axml_attr_t *a = find_attr(&sp, attrs, attr_count, 0x01010003, "name");
                char buf[160];
                if (a && attr_get_str(&sp, a, buf, sizeof(buf)) && strcmp(buf, "android.intent.action.MAIN") == 0) {
                    for (int d = depth - 1; d >= 0; d--) {
                        if (stack[d].is_activity) { stack[d].act_main = true; break; }
                    }
                }
            } else if (strcmp(ename, "category") == 0) {
                const axml_attr_t *a = find_attr(&sp, attrs, attr_count, 0x01010003, "name");
                char buf[160];
                if (a && attr_get_str(&sp, a, buf, sizeof(buf)) && strcmp(buf, "android.intent.category.LAUNCHER") == 0) {
                    for (int d = depth - 1; d >= 0; d--) {
                        if (stack[d].is_activity) { stack[d].act_launcher = true; break; }
                    }
                }
            }
        } else if (ctype == 0x0103) {
            if (depth > 0) {
                depth--;
                axml_frame_t *f = &stack[depth];
                if (f->is_activity) {
                    if (f->act_main && f->act_launcher && !m->main_activity[0] && f->act_name[0]) {
                        copy_str(m->main_activity, sizeof(m->main_activity), f->act_name);
                    }
                }
            }
        }
        off += csize;
    }
    return m->package[0] != 0;
}

/* ------------------------------------------------------------------ */
/* resources.arsc subset resolver                                      */

typedef struct {
    const uint8_t *data;
    uint32_t len;
    strpool_t global;
    bool have_global;
    const uint8_t *pkg;
    uint32_t pkg_size;
    uint32_t pkg_id;
    uint32_t pkg_hdr_size;
    strpool_t type_strings;
    bool have_types;
} arsc_t;

static bool arsc_find_package(arsc_t *a, uint32_t pkg_id)
{
    if (a->len < 12 || rd16(a->data) != 0x0002) return false;
    uint32_t off = rd16(a->data + 2);
    while (off + 8 <= a->len) {
        const uint8_t *chunk = a->data + off;
        uint16_t ctype = rd16(chunk);
        uint32_t csize = rd32(chunk + 4);
        if (csize < 8 || off + csize > a->len) break;
        if (ctype == 0x0001 && !a->have_global) {
            if (strpool_init(&a->global, chunk, csize)) a->have_global = true;
        } else if (ctype == 0x0200) {
            if (csize < 284) { off += csize; continue; }
            uint32_t id = rd32(chunk + 8);
            if (id == pkg_id) {
                a->pkg = chunk;
                a->pkg_size = csize;
                a->pkg_id = id;
                a->pkg_hdr_size = rd16(chunk + 2);
                uint32_t ts_off = rd32(chunk + 268);
                if (ts_off && ts_off + 28 <= csize) {
                    if (strpool_init(&a->type_strings, chunk + ts_off, csize - ts_off)) a->have_types = true;
                }
                return true;
            }
        }
        off += csize;
    }
    return false;
}

static bool arsc_resolve(const uint8_t *data, uint32_t len, uint32_t res_id, uint8_t *out_type,
                         uint32_t *out_data, char *out_str, int out_strsz, int depth)
{
    if (depth > 8 || res_id == 0) return false;
    arsc_t a;
    memset(&a, 0, sizeof(a));
    a.data = data;
    a.len = len;
    uint32_t pkg_id = (res_id >> 24) & 0xFF;
    if (pkg_id == 0) pkg_id = 0x7F;
    if (!arsc_find_package(&a, pkg_id)) {
        if (!arsc_find_package(&a, 0x7F)) return false;
    }
    uint32_t type_id = (res_id >> 16) & 0xFF;
    uint32_t entry_idx = res_id & 0xFFFF;
    if (!a.pkg) return false;

    uint32_t off = a.pkg_hdr_size < 8 ? 288 : a.pkg_hdr_size;
    bool found = false;
    uint8_t best_type = 0;
    uint32_t best_data = 0;
    char best_str[256] = {0};
    bool have_default = false;
    uint8_t default_type = 0;
    uint32_t default_data = 0;
    char default_str[256] = {0};

    while (off + 8 <= a.pkg_size) {
        const uint8_t *chunk = a.pkg + off;
        uint16_t ctype = rd16(chunk);
        uint16_t chdr = rd16(chunk + 2);
        uint32_t csize = rd32(chunk + 4);
        if (csize < 8 || off + csize > a.pkg_size) break;
        if (ctype == 0x0201 && csize >= 24 && chdr >= 20) {
            uint8_t tid = chunk[8];
            if (tid == type_id) {
                uint8_t flags = chunk[9];
                uint32_t entry_count = rd32(chunk + 12);
                uint32_t entries_start = rd32(chunk + 16);
                int64_t entry_off = -1;
                if (flags & 0x01) { /* sparse */
                    for (uint32_t i = 0; i < entry_count; i++) {
                        uint32_t p = chdr + i * 4;
                        if (p + 4 > csize) break;
                        uint16_t idx = rd16(chunk + p);
                        uint16_t o = rd16(chunk + p + 2);
                        if (idx == entry_idx) {
                            entry_off = (int64_t)o * 4;
                            break;
                        }
                    }
                } else if (flags & 0x02) { /* offset16 */
                    if (entry_idx < entry_count) {
                        uint32_t p = chdr + entry_idx * 2;
                        if (p + 2 <= csize) {
                            uint16_t o = rd16(chunk + p);
                            if (o != 0xFFFF) entry_off = (int64_t)o * 4;
                        }
                    }
                } else {
                    if (entry_idx < entry_count) {
                        uint32_t p = chdr + entry_idx * 4;
                        if (p + 4 <= csize) {
                            uint32_t o = rd32(chunk + p);
                            if (o != 0xFFFFFFFFu) entry_off = (int64_t)o;
                        }
                    }
                }
                if (entry_off >= 0) {
                    uint64_t ep = (uint64_t)entries_start + (uint64_t)entry_off;
                    if (ep + 8 <= csize) {
                        uint16_t esize = rd16(chunk + ep);
                        uint16_t eflags = rd16(chunk + ep + 2);
                        if (!(eflags & 0x0008) && esize >= 8 && ep + esize + 8 <= csize) {
                            const uint8_t *val = chunk + ep + esize;
                            uint8_t vtype = val[3];
                            uint32_t vdata = rd32(val + 4);
                            uint8_t rtype = vtype;
                            uint32_t rdata = vdata;
                            char rstr[256] = {0};
                            if (vtype == 0x03) {
                                if (!a.have_global) { off += csize; continue; }
                                strpool_get(&a.global, vdata, rstr, sizeof(rstr));
                            } else if (vtype == 0x01) {
                                if (!arsc_resolve(data, len, vdata, &rtype, &rdata, rstr, sizeof(rstr), depth + 1)) {
                                    rtype = vtype;
                                    rdata = vdata;
                                    rstr[0] = 0;
                                }
                            }
                            bool localized = false;
                            if (csize >= 32) {
                                uint8_t lang0 = chunk[28];
                                if (lang0 && lang0 != 0) localized = true;
                            }
                            if (localized) {
                                if (!found) {
                                    found = true;
                                    best_type = rtype;
                                    best_data = rdata;
                                    copy_str(best_str, sizeof(best_str), rstr);
                                }
                            } else if (!have_default) {
                                have_default = true;
                                default_type = rtype;
                                default_data = rdata;
                                copy_str(default_str, sizeof(default_str), rstr);
                            }
                        }
                    }
                }
            }
        }
        off += csize;
    }

    if (found) {
        if (out_type) *out_type = best_type;
        if (out_data) *out_data = best_data;
        if (out_str) copy_str(out_str, out_strsz, best_str);
        return true;
    }
    if (have_default) {
        if (out_type) *out_type = default_type;
        if (out_data) *out_data = default_data;
        if (out_str) copy_str(out_str, out_strsz, default_str);
        return true;
    }
    return false;
}

/* ------------------------------------------------------------------ */
/* icon extraction                                                     */

static void rgba_to_icon(const uint8_t *rgba, int w, int h, uint8_t *out)
{
    uint16_t *rgb = (uint16_t *)out;
    uint8_t *alpha = out + ED_ICON_SIZE * ED_ICON_SIZE * 2;
    memset(alpha, 0, ED_ICON_SIZE * ED_ICON_SIZE / 2);
    for (int dy = 0; dy < ED_ICON_SIZE; dy++) {
        float sy = ((dy + 0.5f) * h / ED_ICON_SIZE) - 0.5f;
        int y0 = (int)floorf(sy);
        float fy = sy - y0;
        if (y0 < 0) { y0 = 0; fy = 0; }
        int y1 = y0 + 1 < h ? y0 + 1 : h - 1;
        for (int dx = 0; dx < ED_ICON_SIZE; dx++) {
            float sx = ((dx + 0.5f) * w / ED_ICON_SIZE) - 0.5f;
            int x0 = (int)floorf(sx);
            float fx = sx - x0;
            if (x0 < 0) { x0 = 0; fx = 0; }
            int x1 = x0 + 1 < w ? x0 + 1 : w - 1;
            float w00 = (1 - fx) * (1 - fy), w10 = fx * (1 - fy), w01 = (1 - fx) * fy, w11 = fx * fy;
            const uint8_t *c00 = rgba + (y0 * w + x0) * 4;
            const uint8_t *c10 = rgba + (y0 * w + x1) * 4;
            const uint8_t *c01 = rgba + (y1 * w + x0) * 4;
            const uint8_t *c11 = rgba + (y1 * w + x1) * 4;
            int r = (int)(c00[0] * w00 + c10[0] * w10 + c01[0] * w01 + c11[0] * w11 + 0.5f);
            int g = (int)(c00[1] * w00 + c10[1] * w10 + c01[1] * w01 + c11[1] * w11 + 0.5f);
            int b = (int)(c00[2] * w00 + c10[2] * w10 + c01[2] * w01 + c11[2] * w11 + 0.5f);
            int a = (int)(c00[3] * w00 + c10[3] * w10 + c01[3] * w01 + c11[3] * w11 + 0.5f);
            rgb[dy * ED_ICON_SIZE + dx] = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
            int a4 = (a * 15 + 127) / 255;
            if (a4) {
                int idx = dy * (ED_ICON_SIZE / 2) + (dx >> 1);
                if (dx & 1) alpha[idx] |= (uint8_t)a4;
                else alpha[idx] |= (uint8_t)(a4 << 4);
            }
        }
    }
}

static bool load_icon_entry(zip_t *z, const zip_entry_t *e, ed_apk_info_t *info)
{
    if (e->uncomp_size > 3 * 1024 * 1024 || e->uncomp_size < 64) return false;
    uint32_t len = 0;
    uint8_t *buf = zip_extract(z, e, 3 * 1024 * 1024, &len);
    if (!buf) return false;
    int w = 0, h = 0, comp = 0;
    unsigned char *rgba = stbi_load_from_memory(buf, (int)len, &w, &h, &comp, 4);
    free(buf);
    if (!rgba || w <= 0 || h <= 0) {
        if (rgba) stbi_image_free(rgba);
        return false;
    }
    if (w > 1024 || h > 1024) {
        stbi_image_free(rgba);
        return false;
    }
    rgba_to_icon(rgba, w, h, info->icon);
    stbi_image_free(rgba);
    info->has_icon = true;
    copy_str(info->icon_source, sizeof(info->icon_source), e->name);
    return true;
}

static int icon_path_score(const char *name, uint32_t size)
{
    if (!name || strncmp(name, "res/", 4) != 0) return -1;
    size_t n = strlen(name);
    bool png = n > 4 && strcasecmp(name + n - 4, ".png") == 0;
    bool jpg = (n > 4 && strcasecmp(name + n - 4, ".jpg") == 0) ||
               (n > 5 && strcasecmp(name + n - 5, ".jpeg") == 0);
    if (!png && !jpg) return -1;
    if (size < 512 || size > 2500000) return -1;
    int score = png ? 10 : 0;
    if (strstr(name, "ic_launcher") || strstr(name, "app_icon") || strstr(name, "icon")) score += 100;
    if (strstr(name, "launcher")) score += 40;
    if (strstr(name, "xxxhdpi")) score += 50;
    else if (strstr(name, "xxhdpi")) score += 45;
    else if (strstr(name, "xhdpi")) score += 35;
    else if (strstr(name, "hdpi")) score += 25;
    else if (strstr(name, "mdpi")) score += 15;
    else if (strstr(name, "ldpi")) score += 5;
    if (strstr(name, "round")) score -= 5;
    if (strstr(name, "background") || strstr(name, "foreground")) score -= 30;
    return score;
}

static bool pick_and_load_icon(zip_t *z, const char *preferred, ed_apk_info_t *info)
{
    if (preferred && preferred[0]) {
        const char *dot = strrchr(preferred, '.');
        if (dot && (strcasecmp(dot, ".png") == 0 || strcasecmp(dot, ".jpg") == 0 || strcasecmp(dot, ".jpeg") == 0)) {
            zip_entry_t e;
            if (zip_find(z, preferred, &e)) {
                if (load_icon_entry(z, &e, info)) return true;
            }
        }
    }
    zip_rewind(z);
    zip_entry_t e, best;
    memset(&best, 0, sizeof(best));
    int best_score = -1;
    while (zip_next(z, &e)) {
        int sc = icon_path_score(e.name, e.uncomp_size);
        if (sc > best_score) {
            best_score = sc;
            best = e;
        }
    }
    if (best_score >= 0 && best.name[0]) {
        if (load_icon_entry(z, &best, info)) return true;
    }
    return false;
}

static const char *executor_for(const char *package, const char *label)
{
    if (package && (strcmp(package, "com.dragon.read") == 0 || strncmp(package, "com.dragon.read.", 16) == 0)) {
        return "fanqie";
    }
    if (label && strstr(label, "番茄免费小说")) return "fanqie";
    return "";
}

bool ed_apk_inspect(const char *path, ed_apk_info_t *info, char *err, size_t errsz)
{
    if (!path || !info) return false;
    memset(info, 0, sizeof(*info));
    if (err && errsz) err[0] = 0;
    zip_t z;
    if (!zip_open(&z, path)) {
        set_err(err, errsz, "无法打开 APK（ZIP 格式无效）");
        return false;
    }
    info->apk_size = z.file_size;

    zip_entry_t e;
    if (!zip_find(&z, "AndroidManifest.xml", &e)) {
        zip_close(&z);
        set_err(err, errsz, "APK 缺少 AndroidManifest.xml");
        return false;
    }
    uint32_t mlen = 0;
    uint8_t *mdata = zip_extract(&z, &e, 8 * 1024 * 1024, &mlen);
    if (!mdata) {
        zip_close(&z);
        set_err(err, errsz, "解析 AndroidManifest.xml 失败");
        return false;
    }
    ed_manifest_t m;
    bool mok = axml_parse(mdata, mlen, &m);
    free(mdata);
    if (!mok) {
        zip_close(&z);
        set_err(err, errsz, "AndroidManifest.xml 格式不受支持");
        return false;
    }

    copy_str(info->package, sizeof(info->package), m.package);
    copy_str(info->label, sizeof(info->label), m.label);
    copy_str(info->version_name, sizeof(info->version_name), m.version_name);
    info->version_code = m.version_code;
    info->min_sdk = m.min_sdk;
    info->target_sdk = m.target_sdk;
    copy_str(info->main_activity, sizeof(info->main_activity), m.main_activity);
    info->activity_count = m.activity_count;
    info->perm_count = m.perm_count;
    char icon_path[192];
    copy_str(icon_path, sizeof(icon_path), m.icon_path);

    /* resolve label/icon resource references through resources.arsc */
    if ((!info->label[0] && m.label_ref) || (!icon_path[0] && m.icon_ref)) {
        zip_entry_t ae;
        if (zip_find(&z, "resources.arsc", &ae)) {
            uint32_t alen = 0;
            uint8_t *adata = zip_extract(&z, &ae, 16 * 1024 * 1024, &alen);
            if (adata) {
                uint8_t vtype = 0;
                uint32_t vdata = 0;
                char vstr[256];
                if (!info->label[0] && m.label_ref) {
                    if (arsc_resolve(adata, alen, m.label_ref, &vtype, &vdata, vstr, sizeof(vstr), 0)) {
                        if (vtype == 0x03 && vstr[0]) copy_str(info->label, sizeof(info->label), vstr);
                    }
                }
                if (!icon_path[0] && m.icon_ref) {
                    if (arsc_resolve(adata, alen, m.icon_ref, &vtype, &vdata, vstr, sizeof(vstr), 0)) {
                        if (vtype == 0x03 && vstr[0]) copy_str(icon_path, sizeof(icon_path), vstr);
                    }
                }
                free(adata);
            }
        }
    }
    if (!info->label[0]) copy_str(info->label, sizeof(info->label), info->package);

    /* launcher icon */
    pick_and_load_icon(&z, icon_path, info);

    /* native ABI probe and dex presence by scanning central directory names */
    zip_rewind(&z);
    while (zip_next(&z, &e)) {
        if (strncmp(e.name, "lib/", 4) == 0) {
            const char *rest = e.name + 4;
            const char *slash = strchr(rest, '/');
            if (slash) {
                char abi[32];
                size_t n = (size_t)(slash - rest);
                if (n < sizeof(abi)) {
                    memcpy(abi, rest, n);
                    abi[n] = 0;
                    if (!info->abi[0]) copy_str(info->abi, sizeof(info->abi), abi);
                }
            }
        } else if (strcmp(e.name, "classes.dex") == 0) {
            info->dex_present = 1;
        }
    }
    if (!info->abi[0]) copy_str(info->abi, sizeof(info->abi), info->dex_present ? "dex" : "unknown");

    copy_str(info->executor, sizeof(info->executor), executor_for(info->package, info->label));

    zip_close(&z);
    return true;
}
