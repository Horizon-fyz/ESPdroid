#include "ed_gfx.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* ============================ canvas ============================ */

void ed_canvas_init(ed_canvas_t *cv, uint16_t *fb, int w, int h)
{
    cv->fb = fb;
    cv->w = w;
    cv->h = h;
    cv->cx = 0;
    cv->cy = 0;
    cv->cw = w;
    cv->ch = h;
}

void ed_canvas_set_clip(ed_canvas_t *cv, int x, int y, int w, int h)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > cv->w) w = cv->w - x;
    if (y + h > cv->h) h = cv->h - y;
    if (w < 0) w = 0;
    if (h < 0) h = 0;
    cv->cx = x;
    cv->cy = y;
    cv->cw = w;
    cv->ch = h;
}

void ed_canvas_reset_clip(ed_canvas_t *cv)
{
    cv->cx = 0;
    cv->cy = 0;
    cv->cw = cv->w;
    cv->ch = cv->h;
}

static inline uint16_t pack_rgb(int r, int g, int b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static inline uint32_t unpack_r(uint16_t c) { return ((c >> 11) & 0x1F) * 255 / 31; }
static inline uint32_t unpack_g(uint16_t c) { return ((c >> 5) & 0x3F) * 255 / 63; }
static inline uint32_t unpack_b(uint16_t c) { return (c & 0x1F) * 255 / 31; }

static inline uint16_t blend_px(uint16_t dst, int r, int g, int b, int a)
{
    if (a >= 255) {
        return pack_rgb(r, g, b);
    }
    if (a <= 0) {
        return dst;
    }
    int dr = (int)unpack_r(dst), dg = (int)unpack_g(dst), db = (int)unpack_b(dst);
    int inv = 255 - a;
    int nr = (dr * inv + r * a) / 255;
    int ng = (dg * inv + g * a) / 255;
    int nb = (db * inv + b * a) / 255;
    return pack_rgb(nr, ng, nb);
}

void ed_fill(ed_canvas_t *cv, ed_color_t color)
{
    int total = cv->w * cv->h;
    for (int i = 0; i < total; i++) {
        cv->fb[i] = color;
    }
}

void ed_fill_rect(ed_canvas_t *cv, int x, int y, int w, int h, ed_color_t color)
{
    int x0 = x < cv->cx ? cv->cx : x;
    int y0 = y < cv->cy ? cv->cy : y;
    int x1 = x + w > cv->cx + cv->cw ? cv->cx + cv->cw : x + w;
    int y1 = y + h > cv->cy + cv->ch ? cv->cy + cv->ch : y + h;
    if (x0 >= x1 || y0 >= y1) return;
    for (int yy = y0; yy < y1; yy++) {
        uint16_t *row = cv->fb + yy * cv->w + x0;
        for (int xx = x0; xx < x1; xx++) {
            *row++ = color;
        }
    }
}

void ed_fill_rect_a(ed_canvas_t *cv, int x, int y, int w, int h, ed_color_t color, uint8_t alpha)
{
    if (alpha == 0) return;
    int r = unpack_r(color), g = unpack_g(color), b = unpack_b(color);
    int x0 = x < cv->cx ? cv->cx : x;
    int y0 = y < cv->cy ? cv->cy : y;
    int x1 = x + w > cv->cx + cv->cw ? cv->cx + cv->cw : x + w;
    int y1 = y + h > cv->cy + cv->ch ? cv->cy + cv->ch : y + h;
    if (x0 >= x1 || y0 >= y1) return;
    for (int yy = y0; yy < y1; yy++) {
        uint16_t *row = cv->fb + yy * cv->w + x0;
        for (int xx = x0; xx < x1; xx++) {
            *row = blend_px(*row, r, g, b, alpha);
            row++;
        }
    }
}

/* coverage 0..255 for rounded-rectangle pixel (px,py) with rect x,y,w,h and radius rad */
static inline int rrect_cover(int px, int py, float x, float y, float w, float h, float rad)
{
    if (px < x || py < y || px >= x + w || py >= y + h) return 0;
    if (rad <= 0.0f) return 255;
    float fx = px + 0.5f, fy = py + 0.5f;
    float dx = 0, dy = 0;
    if (fx < x + rad) dx = x + rad - fx;
    else if (fx > x + w - rad) dx = fx - (x + w - rad);
    if (fy < y + rad) dy = y + rad - fy;
    else if (fy > y + h - rad) dy = fy - (y + h - rad);
    if (dx <= 0.0f || dy <= 0.0f) return 255;
    float d = sqrtf(dx * dx + dy * dy);
    if (d >= rad + 0.5f) return 0;
    if (d <= rad - 0.5f) return 255;
    return (int)((rad + 0.5f - d) * 255.0f);
}

void ed_fill_round_rect_a(ed_canvas_t *cv, int x, int y, int w, int h, int r, ed_color_t color, uint8_t alpha)
{
    if (w <= 0 || h <= 0 || alpha == 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    int sr = unpack_r(color), sg = unpack_g(color), sb = unpack_b(color);
    int x0 = x < cv->cx ? cv->cx : x;
    int y0 = y < cv->cy ? cv->cy : y;
    int x1 = x + w > cv->cx + cv->cw ? cv->cx + cv->cw : x + w;
    int y1 = y + h > cv->cy + cv->ch ? cv->cy + cv->ch : y + h;
    if (x0 >= x1 || y0 >= y1) return;
    for (int py = y0; py < y1; py++) {
        uint16_t *row = cv->fb + py * cv->w;
        bool mid_row = (py >= y + r && py < y + h - r);
        if (mid_row) {
            for (int px = x0; px < x1; px++) {
                row[px] = blend_px(row[px], sr, sg, sb, alpha);
            }
        } else {
            for (int px = x0; px < x1; px++) {
                int cov = rrect_cover(px, py, (float)x, (float)y, (float)w, (float)h, (float)r);
                if (cov) {
                    int a = alpha * cov / 255;
                    if (a > 0) row[px] = blend_px(row[px], sr, sg, sb, a);
                }
            }
        }
    }
}

void ed_fill_round_rect(ed_canvas_t *cv, int x, int y, int w, int h, int r, ed_color_t color)
{
    ed_fill_round_rect_a(cv, x, y, w, h, r, color, 255);
}

void ed_stroke_round_rect(ed_canvas_t *cv, int x, int y, int w, int h, int r, int thickness,
                          ed_color_t color, uint8_t alpha)
{
    if (thickness <= 0 || w <= 0 || h <= 0) return;
    int sr = unpack_r(color), sg = unpack_g(color), sb = unpack_b(color);
    int x0 = x < cv->cx ? cv->cx : x;
    int y0 = y < cv->cy ? cv->cy : y;
    int x1 = x + w > cv->cx + cv->cw ? cv->cx + cv->cw : x + w;
    int y1 = y + h > cv->cy + cv->ch ? cv->cy + cv->ch : y + h;
    if (x0 >= x1 || y0 >= y1) return;
    int ir = r - thickness;
    if (ir < 0) ir = 0;
    int iw = w - thickness * 2, ih = h - thickness * 2;
    for (int py = y0; py < y1; py++) {
        uint16_t *row = cv->fb + py * cv->w;
        for (int px = x0; px < x1; px++) {
            int c_out = rrect_cover(px, py, (float)x, (float)y, (float)w, (float)h, (float)r);
            if (!c_out) continue;
            int c_in = 0;
            if (iw > 0 && ih > 0) {
                c_in = rrect_cover(px, py, (float)(x + thickness), (float)(y + thickness),
                                   (float)iw, (float)ih, (float)ir);
            }
            int cov = c_out - c_in;
            if (cov > 0) {
                int a = alpha * cov / 255;
                if (a > 0) row[px] = blend_px(row[px], sr, sg, sb, a);
            }
        }
    }
}

void ed_fill_circle_a(ed_canvas_t *cv, int cx, int cy, int r, ed_color_t color, uint8_t alpha)
{
    if (r <= 0 || alpha == 0) return;
    int sr = unpack_r(color), sg = unpack_g(color), sb = unpack_b(color);
    int x0 = cx - r - 1, y0 = cy - r - 1, x1 = cx + r + 2, y1 = cy + r + 2;
    if (x0 < cv->cx) x0 = cv->cx;
    if (y0 < cv->cy) y0 = cv->cy;
    if (x1 > cv->cx + cv->cw) x1 = cv->cx + cv->cw;
    if (y1 > cv->cy + cv->ch) y1 = cv->cy + cv->ch;
    float fcx = cx + 0.5f, fcy = cy + 0.5f;
    for (int py = y0; py < y1; py++) {
        uint16_t *row = cv->fb + py * cv->w;
        for (int px = x0; px < x1; px++) {
            float dx = px + 0.5f - fcx, dy = py + 0.5f - fcy;
            float d = sqrtf(dx * dx + dy * dy);
            float cov = (float)r + 0.5f - d;
            if (cov <= 0.0f) continue;
            int c = cov >= 1.0f ? 255 : (int)(cov * 255.0f);
            int a = alpha * c / 255;
            row[px] = blend_px(row[px], sr, sg, sb, a);
        }
    }
}

void ed_fill_circle(ed_canvas_t *cv, int cx, int cy, int r, ed_color_t color)
{
    ed_fill_circle_a(cv, cx, cy, r, color, 255);
}

void ed_draw_line(ed_canvas_t *cv, int x0, int y0, int x1, int y1, int thickness, ed_color_t color, uint8_t alpha)
{
    int sr = unpack_r(color), sg = unpack_g(color), sb = unpack_b(color);
    float half = thickness * 0.5f;
    int minx = (x0 < x1 ? x0 : x1) - thickness - 1;
    int maxx = (x0 > x1 ? x0 : x1) + thickness + 1;
    int miny = (y0 < y1 ? y0 : y1) - thickness - 1;
    int maxy = (y0 > y1 ? y0 : y1) + thickness + 1;
    if (minx < cv->cx) minx = cv->cx;
    if (miny < cv->cy) miny = cv->cy;
    if (maxx > cv->cx + cv->cw) maxx = cv->cx + cv->cw;
    if (maxy > cv->cy + cv->ch) maxy = cv->cy + cv->ch;
    float dx = (float)(x1 - x0), dy = (float)(y1 - y0);
    float len2 = dx * dx + dy * dy;
    for (int py = miny; py < maxy; py++) {
        uint16_t *row = cv->fb + py * cv->w;
        for (int px = minx; px < maxx; px++) {
            float fx = px + 0.5f - x0, fy = py + 0.5f - y0;
            float t = len2 > 0 ? (fx * dx + fy * dy) / len2 : 0;
            if (t < 0) t = 0;
            if (t > 1) t = 1;
            float ddx = fx - t * dx, ddy = fy - t * dy;
            float d = sqrtf(ddx * ddx + ddy * ddy);
            float cov = half + 0.5f - d;
            if (cov <= 0) continue;
            int c = cov >= 1.0f ? 255 : (int)(cov * 255.0f);
            int a = alpha * c / 255;
            row[px] = blend_px(row[px], sr, sg, sb, a);
        }
    }
}

void ed_gradient_rect_v(ed_canvas_t *cv, int x, int y, int w, int h, ed_color_t top, ed_color_t bottom)
{
    if (h <= 0 || w <= 0) return;
    for (int i = 0; i < h; i++) {
        int t = h > 1 ? i * 255 / (h - 1) : 0;
        ed_color_t c = ed_lerp_color(top, bottom, t);
        ed_fill_rect(cv, x, y + i, w, 1, c);
    }
}

void ed_fill_round_rect_gradient_v(ed_canvas_t *cv, int x, int y, int w, int h, int r, ed_color_t top, ed_color_t bottom)
{
    if (h <= 0 || w <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    for (int i = 0; i < h; i++) {
        int t = h > 1 ? i * 255 / (h - 1) : 0;
        ed_color_t c = ed_lerp_color(top, bottom, t);
        int sr = unpack_r(c), sg = unpack_g(c), sb = unpack_b(c);
        int py = y + i;
        int px0 = x < cv->cx ? cv->cx : x;
        int px1 = x + w > cv->cx + cv->cw ? cv->cx + cv->cw : x + w;
        if (py < cv->cy || py >= cv->cy + cv->ch || px0 >= px1) continue;
        uint16_t *row = cv->fb + py * cv->w;
        bool mid = (i >= r && i < h - r);
        for (int px = px0; px < px1; px++) {
            if (mid) {
                row[px] = c;
            } else {
                int cov = rrect_cover(px, py, (float)x, (float)y, (float)w, (float)h, (float)r);
                if (cov) row[px] = blend_px(row[px], sr, sg, sb, cov);
            }
        }
    }
}

void ed_gradient_rect_h(ed_canvas_t *cv, int x, int y, int w, int h, ed_color_t left, ed_color_t right)
{
    if (w <= 0 || h <= 0) return;
    for (int i = 0; i < w; i++) {
        int t = w > 1 ? i * 255 / (w - 1) : 0;
        ed_color_t c = ed_lerp_color(left, right, t);
        ed_fill_rect(cv, x + i, y, 1, h, c);
    }
}

/* ============================ utf8 ============================ */

uint32_t ed_utf8_next(const char **p)
{
    const unsigned char *s = (const unsigned char *)*p;
    if (!*s) return 0;
    uint32_t cp;
    if (s[0] < 0x80) {
        cp = s[0];
        *p += 1;
    } else if ((s[0] & 0xE0) == 0xC0 && s[1]) {
        cp = ((uint32_t)(s[0] & 0x1F) << 6) | (s[1] & 0x3F);
        *p += 2;
    } else if ((s[0] & 0xF0) == 0xE0 && s[1] && s[2]) {
        cp = ((uint32_t)(s[0] & 0x0F) << 12) | ((uint32_t)(s[1] & 0x3F) << 6) | (s[2] & 0x3F);
        *p += 3;
    } else if ((s[0] & 0xF8) == 0xF0 && s[1] && s[2] && s[3]) {
        cp = ((uint32_t)(s[0] & 0x07) << 18) | ((uint32_t)(s[1] & 0x3F) << 12) |
             ((uint32_t)(s[2] & 0x3F) << 6) | (s[3] & 0x3F);
        *p += 4;
    } else {
        cp = '?';
        *p += 1;
    }
    return cp;
}

int ed_utf8_encode(uint32_t cp, char *out)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        return 1;
    } else if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    } else if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* ============================ fonts ============================ */

#define FONT_ENTRY_SIZE 18
static ed_font_t s_fonts[3];
static bool s_fonts_loaded[3];

static inline uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (p[1] << 8));
}

static inline uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static inline int16_t rd16s(const uint8_t *p)
{
    return (int16_t)rd16(p);
}

int ed_font_load(ed_font_t *f, const uint8_t *data, size_t len)
{
    if (!data || len < 28 || memcmp(data, "EDF1", 4) != 0) return -1;
    memset(f, 0, sizeof(*f));
    f->data = data;
    f->len = len;
    f->size = rd16(data + 4);
    f->ascent = rd16(data + 6);
    f->descent = rd16(data + 8);
    f->line_height = rd16(data + 10);
    f->max_h = rd16(data + 12);
    f->count = rd32(data + 16);
    f->entries_off = rd32(data + 20);
    f->data_off = rd32(data + 24);
    f->last_cp = 0xFFFFFFFFu;
    return 0;
}

bool ed_fonts_init(const uint8_t *f16, size_t l16, const uint8_t *f20, size_t l20,
                   const uint8_t *f24, size_t l24)
{
    s_fonts_loaded[0] = ed_font_load(&s_fonts[0], f16, l16) == 0;
    s_fonts_loaded[1] = ed_font_load(&s_fonts[1], f20, l20) == 0;
    s_fonts_loaded[2] = ed_font_load(&s_fonts[2], f24, l24) == 0;
    return s_fonts_loaded[0] || s_fonts_loaded[1] || s_fonts_loaded[2];
}

const ed_font_t *ed_font_get(int px)
{
    int idx = (px <= 17) ? 0 : (px <= 21) ? 1 : 2;
    if (!s_fonts_loaded[idx]) {
        for (int i = 0; i < 3; i++) {
            if (s_fonts_loaded[i]) return &s_fonts[i];
        }
        return NULL;
    }
    return &s_fonts[idx];
}

static const uint8_t *font_find_glyph(ed_font_t *f, uint32_t cp)
{
    if (!f || !f->count) return NULL;
    if (cp == f->last_cp) return f->last_entry;
    uint32_t lo = 0, hi = f->count;
    const uint8_t *res = NULL;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        const uint8_t *e = f->data + f->entries_off + mid * FONT_ENTRY_SIZE;
        uint32_t c = rd32(e);
        if (c == cp) {
            res = e;
            break;
        }
        if (c < cp) lo = mid + 1;
        else hi = mid;
    }
    f->last_cp = cp;
    f->last_entry = res;
    return res;
}

int ed_font_glyph_advance(const ed_font_t *cf, uint32_t cp)
{
    if (!cf) return 0;
    ed_font_t *f = (ed_font_t *)cf;
    const uint8_t *e = font_find_glyph(f, cp);
    if (!e) {
        e = font_find_glyph(f, '?');
        if (!e) return f->size / 2;
    }
    return e[14];
}

int ed_text_width_n(const ed_font_t *f, const char *s, int n)
{
    if (!f || !s) return 0;
    int w = 0;
    const char *p = s;
    int count = 0;
    while (*p && (n < 0 || count < n)) {
        uint32_t cp = ed_utf8_next(&p);
        w += ed_font_glyph_advance(f, cp);
        count++;
    }
    return w;
}

int ed_text_width(const ed_font_t *f, const char *s)
{
    return ed_text_width_n(f, s, -1);
}

static void glyph_blit(ed_canvas_t *cv, int gx, int gy, ed_font_t *f, const uint8_t *e,
                       ed_color_t color, uint8_t alpha, int scale)
{
    if (!e) return;
    uint32_t off = rd32(e + 4);
    int16_t bx = rd16s(e + 8);
    int16_t by = rd16s(e + 10);
    int w = e[12], h = e[13];
    int rb = e[15];
    if (w <= 0 || h <= 0 || off == 0) return;
    if (off + (uint32_t)(rb * h) > f->len) return;
    int sr = unpack_r(color), sg = unpack_g(color), sb = unpack_b(color);
    int dx0 = gx + bx * scale;
    int dy0 = gy + by * scale;
    int dw = w * scale, dh = h * scale;
    int x0 = dx0 < cv->cx ? cv->cx : dx0;
    int y0 = dy0 < cv->cy ? cv->cy : dy0;
    int x1 = dx0 + dw > cv->cx + cv->cw ? cv->cx + cv->cw : dx0 + dw;
    int y1 = dy0 + dh > cv->cy + cv->ch ? cv->cy + cv->ch : dy0 + dh;
    if (x0 >= x1 || y0 >= y1) return;
    const uint8_t *bmp = f->data + off;
    for (int py = y0; py < y1; py++) {
        int sy = (py - dy0) / scale;
        const uint8_t *line = bmp + sy * rb;
        uint16_t *row = cv->fb + py * cv->w;
        for (int px = x0; px < x1; px++) {
            int sx = (px - dx0) / scale;
            uint8_t b = line[sx >> 1];
            int a4 = (sx & 1) ? (b & 0x0F) : (b >> 4);
            if (!a4) continue;
            int a = a4 * 17;
            a = (a * alpha) / 255;
            if (a >= 250) {
                row[px] = pack_rgb(sr, sg, sb);
            } else if (a > 0) {
                row[px] = blend_px(row[px], sr, sg, sb, a);
            }
        }
    }
}

int ed_text_draw_n(ed_canvas_t *cv, int x, int y_top, const ed_font_t *cf, ed_color_t color,
                   const char *s, int n)
{
    if (!cf || !s) return x;
    ed_font_t *f = (ed_font_t *)cf;
    int pen = x;
    const char *p = s;
    int count = 0;
    while (*p && (n < 0 || count < n)) {
        uint32_t cp = ed_utf8_next(&p);
        const uint8_t *e = font_find_glyph(f, cp);
        if (!e) e = font_find_glyph(f, '?');
        if (e) {
            glyph_blit(cv, pen, y_top, f, e, color, 255, 1);
            pen += e[14];
        }
        count++;
    }
    return pen;
}

int ed_text_draw_bytes(ed_canvas_t *cv, int x, int y_top, const ed_font_t *cf, ed_color_t color,
                       const char *s, int nbytes)
{
    if (!cf || !s || nbytes <= 0) return x;
    ed_font_t *f = (ed_font_t *)cf;
    int pen = x;
    const char *p = s;
    const char *end = s + nbytes;
    while (p < end && *p) {
        const char *nx = p;
        uint32_t cp = ed_utf8_next(&nx);
        if (nx > end) break;
        const uint8_t *e = font_find_glyph(f, cp);
        if (!e) e = font_find_glyph(f, '?');
        if (e) {
            glyph_blit(cv, pen, y_top, f, e, color, 255, 1);
            pen += e[14];
        }
        p = nx;
    }
    return pen;
}

int ed_text_draw(ed_canvas_t *cv, int x, int y_top, const ed_font_t *f, ed_color_t color, const char *s)
{
    return ed_text_draw_n(cv, x, y_top, f, color, s, -1);
}

int ed_text_draw_center(ed_canvas_t *cv, int cx, int y_top, const ed_font_t *f, ed_color_t color, const char *s)
{
    int w = ed_text_width(f, s);
    ed_text_draw(cv, cx - w / 2, y_top, f, color, s);
    return w;
}

int ed_text_draw_right(ed_canvas_t *cv, int right_x, int y_top, const ed_font_t *f, ed_color_t color, const char *s)
{
    int w = ed_text_width(f, s);
    ed_text_draw(cv, right_x - w, y_top, f, color, s);
    return w;
}

int ed_text_draw_scaled(ed_canvas_t *cv, int x, int y_top, const ed_font_t *cf, ed_color_t color,
                        const char *s, int scale)
{
    if (!cf || !s) return x;
    ed_font_t *f = (ed_font_t *)cf;
    int pen = x;
    const char *p = s;
    while (*p) {
        uint32_t cp = ed_utf8_next(&p);
        const uint8_t *e = font_find_glyph(f, cp);
        if (!e) e = font_find_glyph(f, '?');
        if (e) {
            glyph_blit(cv, pen, y_top, f, e, color, 255, scale);
            pen += e[14] * scale;
        }
    }
    return pen;
}

int ed_text_draw_ellipsis(ed_canvas_t *cv, int x, int y_top, const ed_font_t *f, ed_color_t color,
                          const char *s, int max_w)
{
    if (!f || !s) return x;
    if (ed_text_width(f, s) <= max_w) {
        return ed_text_draw(cv, x, y_top, f, color, s);
    }
    int ell_w = ed_font_glyph_advance(f, 0x2026);
    int avail = max_w - ell_w;
    if (avail < 0) avail = 0;
    int pen = x;
    int used = 0;
    const char *p = s;
    const char *last_ok = s;
    int w_acc = 0;
    while (*p) {
        const char *q = p;
        uint32_t cp = ed_utf8_next(&p);
        int gw = ed_font_glyph_advance(f, cp);
        if (w_acc + gw > avail) break;
        w_acc += gw;
        last_ok = p;
        (void)q;
        (void)used;
    }
    if (last_ok > s) {
        /* draw prefix only */
        int count = 0;
        const char *t = s;
        while (t < last_ok) {
            ed_utf8_next(&t);
            count++;
        }
        pen = ed_text_draw_n(cv, x, y_top, f, color, s, count);
    }
    if (ell_w > 0) {
        ed_text_draw(cv, pen, y_top, f, color, "…");
    }
    return pen + ell_w;
}

/* ============================ icon packs ============================ */

typedef struct {
    char name[24];
    uint16_t w, h;
    const uint8_t *alpha;
} ed_icon_t;

static const uint8_t *s_icon_blob;
static uint32_t s_icon_count;
static ed_icon_t s_icon_cache;
static bool s_icon_cache_valid;

int ed_icons_load(const uint8_t *blob, size_t len)
{
    if (!blob || len < 8 || memcmp(blob, "EDIC", 4) != 0) return -1;
    s_icon_blob = blob;
    s_icon_count = rd32(blob + 4);
    s_icon_cache_valid = false;
    return (int)s_icon_count;
}

static const ed_icon_t *icon_find(const char *name)
{
    if (!s_icon_blob) return NULL;
    if (s_icon_cache_valid && strcmp(s_icon_cache.name, name) == 0) return &s_icon_cache;
    for (uint32_t i = 0; i < s_icon_count; i++) {
        const uint8_t *e = s_icon_blob + 8 + i * 36;
        if (strncmp((const char *)e, name, 23) == 0) {
            memcpy(s_icon_cache.name, e, 24);
            s_icon_cache.name[23] = 0;
            s_icon_cache.w = (uint16_t)(rd32(e + 24) & 0xFFFF);
            s_icon_cache.h = (uint16_t)(rd32(e + 28) & 0xFFFF);
            s_icon_cache.alpha = s_icon_blob + rd32(e + 32);
            s_icon_cache_valid = true;
            return &s_icon_cache;
        }
    }
    return NULL;
}

void ed_icon_draw(ed_canvas_t *cv, const char *name, int x, int y, int size, ed_color_t color, uint8_t alpha)
{
    const ed_icon_t *ic = icon_find(name);
    if (!ic) return;
    int sr = unpack_r(color), sg = unpack_g(color), sb = unpack_b(color);
    int x0 = x < cv->cx ? cv->cx : x;
    int y0 = y < cv->cy ? cv->cy : y;
    int x1 = x + size > cv->cx + cv->cw ? cv->cx + cv->cw : x + size;
    int y1 = y + size > cv->cy + cv->ch ? cv->cy + cv->ch : y + size;
    if (x0 >= x1 || y0 >= y1) return;
    int rb = ic->w / 2;
    for (int py = y0; py < y1; py++) {
        int sy = (py - y) * ic->h / size;
        const uint8_t *line = ic->alpha + sy * rb;
        uint16_t *row = cv->fb + py * cv->w;
        for (int px = x0; px < x1; px++) {
            int sx = (px - x) * ic->w / size;
            uint8_t b = line[sx >> 1];
            int a4 = (sx & 1) ? (b & 0x0F) : (b >> 4);
            if (!a4) continue;
            int a = a4 * 17 * alpha / 255;
            if (a > 0) row[px] = blend_px(row[px], sr, sg, sb, a);
        }
    }
}

void ed_icon_draw_center(ed_canvas_t *cv, const char *name, int cx, int cy, int size, ed_color_t color, uint8_t alpha)
{
    ed_icon_draw(cv, name, cx - size / 2, cy - size / 2, size, color, alpha);
}

typedef struct {
    char name[24];
    const uint8_t *data;
} ed_appicon_t;

static const uint8_t *s_appicon_blob;
static uint32_t s_appicon_count;

int ed_appicons_load(const uint8_t *blob, size_t len)
{
    if (!blob || len < 8 || memcmp(blob, "EDAI", 4) != 0) return -1;
    s_appicon_blob = blob;
    s_appicon_count = rd32(blob + 4);
    return (int)s_appicon_count;
}

const uint8_t *ed_appicon_find(const char *name)
{
    if (!s_appicon_blob || !name) return NULL;
    for (uint32_t i = 0; i < s_appicon_count; i++) {
        const uint8_t *e = s_appicon_blob + 8 + i * 32;
        if (strncmp((const char *)e, name, 23) == 0) {
            return s_appicon_blob + rd32(e + 24);
        }
    }
    return NULL;
}

void ed_appicon_draw_raw(ed_canvas_t *cv, const uint8_t *data, int x, int y, int size)
{
    if (!data || size <= 0) return;
    const uint16_t *rgb = (const uint16_t *)data;
    const uint8_t *al = data + 96 * 96 * 2;
    for (int dy = 0; dy < size; dy++) {
        int py = y + dy;
        if (py < cv->cy || py >= cv->cy + cv->ch) continue;
        float sy = ((dy + 0.5f) * 96.0f / size) - 0.5f;
        int y0 = (int)floorf(sy);
        float fy = sy - y0;
        if (y0 < 0) { y0 = 0; fy = 0; }
        int y1 = y0 + 1 < 96 ? y0 + 1 : 95;
        for (int dx = 0; dx < size; dx++) {
            int px = x + dx;
            if (px < cv->cx || px >= cv->cx + cv->cw) continue;
            float sx = ((dx + 0.5f) * 96.0f / size) - 0.5f;
            int x0 = (int)floorf(sx);
            float fx = sx - x0;
            if (x0 < 0) { x0 = 0; fx = 0; }
            int x1 = x0 + 1 < 96 ? x0 + 1 : 95;
            float w00 = (1 - fx) * (1 - fy), w10 = fx * (1 - fy), w01 = (1 - fx) * fy, w11 = fx * fy;
            uint16_t c00 = rgb[y0 * 96 + x0], c10 = rgb[y0 * 96 + x1];
            uint16_t c01 = rgb[y1 * 96 + x0], c11 = rgb[y1 * 96 + x1];
            int r = (int)((unpack_r(c00) * w00 + unpack_r(c10) * w10 + unpack_r(c01) * w01 + unpack_r(c11) * w11) + 0.5f);
            int g = (int)((unpack_g(c00) * w00 + unpack_g(c10) * w10 + unpack_g(c01) * w01 + unpack_g(c11) * w11) + 0.5f);
            int b = (int)((unpack_b(c00) * w00 + unpack_b(c10) * w10 + unpack_b(c01) * w01 + unpack_b(c11) * w11) + 0.5f);
            int a00 = (((al[y0 * 48 + (x0 >> 1)] >> ((x0 & 1) ? 0 : 4)) & 0x0F)) * 17;
            int a10 = (((al[y0 * 48 + (x1 >> 1)] >> ((x1 & 1) ? 0 : 4)) & 0x0F)) * 17;
            int a01 = (((al[y1 * 48 + (x0 >> 1)] >> ((x0 & 1) ? 0 : 4)) & 0x0F)) * 17;
            int a11 = (((al[y1 * 48 + (x1 >> 1)] >> ((x1 & 1) ? 0 : 4)) & 0x0F)) * 17;
            int a = (int)((a00 * w00 + a10 * w10 + a01 * w01 + a11 * w11) + 0.5f);
            if (a <= 0) continue;
            cv->fb[py * cv->w + px] = blend_px(cv->fb[py * cv->w + px], r, g, b, a);
        }
    }
}

void ed_appicon_draw(ed_canvas_t *cv, const char *name, int x, int y, int size)
{
    const uint8_t *data = ed_appicon_find(name);
    if (data) ed_appicon_draw_raw(cv, data, x, y, size);
}
