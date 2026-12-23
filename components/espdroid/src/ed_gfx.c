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
    if (a >= 255) return pack_rgb(r, g, b);
    if (a <= 0) return dst;
    uint32_t inv = (uint32_t)(255 - a);
    uint32_t dr = unpack_r(dst), dg = unpack_g(dst), db = unpack_b(dst);
    uint32_t nr = (dr * inv + (uint32_t)r * (uint32_t)a) / 255U;
    uint32_t ng = (dg * inv + (uint32_t)g * (uint32_t)a) / 255U;
    uint32_t nb = (db * inv + (uint32_t)b * (uint32_t)a) / 255U;
    return pack_rgb((int)nr, (int)ng, (int)nb);
}

/* 快速 RGB565 alpha 混合：直接按 5/6/5 通道运算，避免每像素整除 255 和 8bit 往返转换 */
static inline ed_color_t blend565(ed_color_t dst, ed_color_t src, uint32_t a)
{
    if (a >= 255) return src;
    if (a == 0) return dst;
    uint32_t inv = 256U - a;
    uint32_t dr = dst >> 11, sr = src >> 11;
    uint32_t dg = (dst >> 5) & 0x3FU, sg = (src >> 5) & 0x3FU;
    uint32_t db = dst & 0x1FU, sb = src & 0x1FU;
    uint32_t r = (dr * inv + sr * a + 128U) >> 8;
    uint32_t g = (dg * inv + sg * a + 128U) >> 8;
    uint32_t b = (db * inv + sb * a + 128U) >> 8;
    return (ed_color_t)((r << 11) | (g << 5) | b);
}

static inline void fill_row_fast(uint16_t *row, int count, ed_color_t color)
{
    if (count <= 0) return;
    if ((uintptr_t)row & 2U) {
        *row++ = color;
        count--;
    }
    uint32_t c2 = (uint32_t)color | ((uint32_t)color << 16);
    uint32_t *p = (uint32_t *)row;
    int pairs = count >> 1;
    while (pairs-- > 0) *p++ = c2;
    if (count & 1) row[count - 1] = color;
}

static inline void blend_row_fast(uint16_t *row, int count, ed_color_t color, uint32_t alpha)
{
    if (alpha >= 255) {
        fill_row_fast(row, count, color);
        return;
    }
    for (int i = 0; i < count; i++) row[i] = blend565(row[i], color, alpha);
}

void ed_fill(ed_canvas_t *cv, ed_color_t color)
{
    int total = cv->w * cv->h;
    if (total <= 0) return;
    uint16_t *fb = cv->fb;
    int done = 0;
    if (((uintptr_t)fb & 7U) == 0 && total >= 4) {
        uint32_t c2 = (uint32_t)color | ((uint32_t)color << 16);
        uint64_t c4 = (uint64_t)c2 | ((uint64_t)c2 << 32);
        uint64_t *p = (uint64_t *)fb;
        int quads = total >> 2;
        while (quads-- > 0) *p++ = c4;
        done = (total >> 2) << 2;
    }
    if (done < total) fill_row_fast(fb + done, total - done, color);
}

void ed_fill_rect(ed_canvas_t *cv, int x, int y, int w, int h, ed_color_t color)
{
    int x0 = x < cv->cx ? cv->cx : x;
    int y0 = y < cv->cy ? cv->cy : y;
    int x1 = x + w > cv->cx + cv->cw ? cv->cx + cv->cw : x + w;
    int y1 = y + h > cv->cy + cv->ch ? cv->cy + cv->ch : y + h;
    if (x0 >= x1 || y0 >= y1) return;
    int count = x1 - x0;
    for (int yy = y0; yy < y1; yy++) {
        fill_row_fast(cv->fb + yy * cv->w + x0, count, color);
    }
}

void ed_fill_rect_a(ed_canvas_t *cv, int x, int y, int w, int h, ed_color_t color, uint8_t alpha)
{
    if (alpha == 0) return;
    if (alpha >= 255) {
        ed_fill_rect(cv, x, y, w, h, color);
        return;
    }
    int x0 = x < cv->cx ? cv->cx : x;
    int y0 = y < cv->cy ? cv->cy : y;
    int x1 = x + w > cv->cx + cv->cw ? cv->cx + cv->cw : x + w;
    int y1 = y + h > cv->cy + cv->ch ? cv->cy + cv->ch : y + h;
    if (x0 >= x1 || y0 >= y1) return;
    int count = x1 - x0;
    int area = count * (y1 - y0);
    if (area >= 4096) {
        /* 大块半透明填充（转场遮罩/底部渐变）用 32+64+32 通道查表，避免逐像素乘法 */
        uint32_t a = alpha, inv = 256U - a;
        uint32_t sr = color >> 11, sg = (color >> 5) & 63U, sb = color & 31U;
        uint16_t lr[32], lg[64], lb[32];
        for (uint32_t d = 0; d < 32; d++) {
            lr[d] = (uint16_t)((((d * inv + sr * a + 128U) >> 8) & 31U) << 11);
            lb[d] = (uint16_t)(((d * inv + sb * a + 128U) >> 8) & 31U);
        }
        for (uint32_t d = 0; d < 64; d++) {
            lg[d] = (uint16_t)((((d * inv + sg * a + 128U) >> 8) & 63U) << 5);
        }
        for (int yy = y0; yy < y1; yy++) {
            uint16_t *row = cv->fb + yy * cv->w + x0;
            for (int i = 0; i < count; i++) {
                uint16_t d = row[i];
                row[i] = (uint16_t)(lr[d >> 11] | lg[(d >> 5) & 63] | lb[d & 31]);
            }
        }
        return;
    }
    for (int yy = y0; yy < y1; yy++) {
        blend_row_fast(cv->fb + yy * cv->w + x0, count, color, alpha);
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
    int x0 = x < cv->cx ? cv->cx : x;
    int y0 = y < cv->cy ? cv->cy : y;
    int x1 = x + w > cv->cx + cv->cw ? cv->cx + cv->cw : x + w;
    int y1 = y + h > cv->cy + cv->ch ? cv->cy + cv->ch : y + h;
    if (x0 >= x1 || y0 >= y1) return;
    const int ml = x + r, mr = x + w - r;
    if (r <= 0 || w < 2 * r || h < 2 * r) {
        for (int py = y0; py < y1; py++) {
            uint16_t *row = cv->fb + py * cv->w;
            for (int px = x0; px < x1; px++) {
                int cov = rrect_cover(px, py, (float)x, (float)y, (float)w, (float)h, (float)r);
                if (cov > 0) row[px] = blend565(row[px], color, (uint32_t)alpha * (uint32_t)cov / 255U);
            }
        }
        return;
    }
    for (int py = y0; py < y1; py++) {
        uint16_t *row = cv->fb + py * cv->w;
        if (py >= y + r && py < y + h - r) {
            blend_row_fast(row + x0, x1 - x0, color, alpha);
            continue;
        }
        int mx0 = x0 > ml ? x0 : ml;
        int mx1 = x1 < mr ? x1 : mr;
        if (mx0 < mx1) blend_row_fast(row + mx0, mx1 - mx0, color, alpha);
        int lx0 = x0 > x ? x0 : x, lx1 = x1 < ml ? x1 : ml;
        for (int px = lx0; px < lx1; px++) {
            int cov = rrect_cover(px, py, (float)x, (float)y, (float)w, (float)h, (float)r);
            if (cov > 0) row[px] = blend565(row[px], color, (uint32_t)alpha * (uint32_t)cov / 255U);
        }
        int rx0 = x0 > mr ? x0 : mr, rx1 = x1 < x + w ? x1 : x + w;
        for (int px = rx0; px < rx1; px++) {
            int cov = rrect_cover(px, py, (float)x, (float)y, (float)w, (float)h, (float)r);
            if (cov > 0) row[px] = blend565(row[px], color, (uint32_t)alpha * (uint32_t)cov / 255U);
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
    if (thickness <= 0 || w <= 0 || h <= 0 || alpha == 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    int x0 = x < cv->cx ? cv->cx : x;
    int y0 = y < cv->cy ? cv->cy : y;
    int x1 = x + w > cv->cx + cv->cw ? cv->cx + cv->cw : x + w;
    int y1 = y + h > cv->cy + cv->ch ? cv->cy + cv->ch : y + h;
    if (x0 >= x1 || y0 >= y1) return;
    int ir = r - thickness;
    if (ir < 0) ir = 0;
    int iw = w - thickness * 2, ih = h - thickness * 2;
    if (thickness > r || w < 2 * r || h < 2 * r || iw <= 0 || ih <= 0) {
        for (int py = y0; py < y1; py++) {
            uint16_t *row = cv->fb + py * cv->w;
            for (int px = x0; px < x1; px++) {
                int c_out = rrect_cover(px, py, (float)x, (float)y, (float)w, (float)h, (float)r);
                if (!c_out) continue;
                int c_in = rrect_cover(px, py, (float)(x + thickness), (float)(y + thickness),
                                       (float)iw, (float)ih, (float)ir);
                int cov = c_out - c_in;
                if (cov > 0) row[px] = blend565(row[px], color, (uint32_t)alpha * (uint32_t)cov / 255U);
            }
        }
        return;
    }
    const int ml = x + r, mr = x + w - r;
    for (int py = y0; py < y1; py++) {
        uint16_t *row = cv->fb + py * cv->w;
        if (py >= y + r && py < y + h - r) {
            int lx1 = x1 < x + thickness ? x1 : x + thickness;
            if (x0 < lx1) blend_row_fast(row + x0, lx1 - x0, color, alpha);
            int rx0 = x0 > x + w - thickness ? x0 : x + w - thickness;
            if (rx0 < x1) blend_row_fast(row + rx0, x1 - rx0, color, alpha);
            continue;
        }
        if (py < y + thickness || py >= y + h - thickness) {
            int mx0 = x0 > ml ? x0 : ml;
            int mx1 = x1 < mr ? x1 : mr;
            if (mx0 < mx1) blend_row_fast(row + mx0, mx1 - mx0, color, alpha);
        }
        int lx0 = x0 > x ? x0 : x, lx1 = x1 < ml ? x1 : ml;
        for (int px = lx0; px < lx1; px++) {
            int c_out = rrect_cover(px, py, (float)x, (float)y, (float)w, (float)h, (float)r);
            if (!c_out) continue;
            int c_in = rrect_cover(px, py, (float)(x + thickness), (float)(y + thickness),
                                   (float)iw, (float)ih, (float)ir);
            int cov = c_out - c_in;
            if (cov > 0) row[px] = blend565(row[px], color, (uint32_t)alpha * (uint32_t)cov / 255U);
        }
        int rx0 = x0 > mr ? x0 : mr, rx1 = x1 < x + w ? x1 : x + w;
        for (int px = rx0; px < rx1; px++) {
            int c_out = rrect_cover(px, py, (float)x, (float)y, (float)w, (float)h, (float)r);
            if (!c_out) continue;
            int c_in = rrect_cover(px, py, (float)(x + thickness), (float)(y + thickness),
                                   (float)iw, (float)ih, (float)ir);
            int cov = c_out - c_in;
            if (cov > 0) row[px] = blend565(row[px], color, (uint32_t)alpha * (uint32_t)cov / 255U);
        }
    }
}

void ed_fill_circle_a(ed_canvas_t *cv, int cx, int cy, int r, ed_color_t color, uint8_t alpha)
{
    if (r <= 0 || alpha == 0) return;
    int x0 = cx - r - 1, y0 = cy - r - 1, x1 = cx + r + 2, y1 = cy + r + 2;
    if (x0 < cv->cx) x0 = cv->cx;
    if (y0 < cv->cy) y0 = cv->cy;
    if (x1 > cv->cx + cv->cw) x1 = cv->cx + cv->cw;
    if (y1 > cv->cy + cv->ch) y1 = cv->cy + cv->ch;
    if (x0 >= x1 || y0 >= y1) return;
    const float r_full2 = (float)(r - 0.5f) * (float)(r - 0.5f);
    const float r_out = (float)r + 0.5f;
    const float r_out2 = r_out * r_out;
    for (int py = y0; py < y1; py++) {
        int dy = py - cy;
        if ((float)dy * (float)dy >= r_out2) continue;
        uint16_t *row = cv->fb + py * cv->w;
        float dy2 = (float)dy * (float)dy;
        float in2 = r_full2 - dy2;
        int half_full = in2 > 0.0f ? (int)sqrtf(in2) : -1;
        if (half_full > r) half_full = r;
        int fx0 = x1, fx1 = x0;
        if (half_full >= 0) {
            fx0 = cx - half_full;
            fx1 = cx + half_full + 1;
            if (fx0 < x0) fx0 = x0;
            if (fx1 > x1) fx1 = x1;
            if (fx0 < fx1) blend_row_fast(row + fx0, fx1 - fx0, color, alpha);
        }
        for (int px = x0; px < x1; px++) {
            if (px >= fx0 && px < fx1) continue;
            int dx = px - cx;
            float d = sqrtf((float)dx * (float)dx + dy2);
            float cov = r_out - d;
            if (cov <= 0.0f) continue;
            int c = cov >= 1.0f ? 255 : (int)(cov * 255.0f);
            uint32_t a = (uint32_t)alpha * (uint32_t)c / 255U;
            if (a > 0) row[px] = blend565(row[px], color, a);
        }
    }
}

void ed_fill_circle(ed_canvas_t *cv, int cx, int cy, int r, ed_color_t color)
{
    ed_fill_circle_a(cv, cx, cy, r, color, 255);
}

void ed_draw_line(ed_canvas_t *cv, int x0, int y0, int x1, int y1, int thickness, ed_color_t color, uint8_t alpha)
{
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
            uint32_t a = (uint32_t)alpha * (uint32_t)c / 255U;
            if (a > 0) row[px] = blend565(row[px], color, a);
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
    const int ml = x + r, mr = x + w - r;
    for (int i = 0; i < h; i++) {
        int py = y + i;
        int px0 = x < cv->cx ? cv->cx : x;
        int px1 = x + w > cv->cx + cv->cw ? cv->cx + cv->cw : x + w;
        if (py < cv->cy || py >= cv->cy + cv->ch || px0 >= px1) continue;
        int t = h > 1 ? i * 255 / (h - 1) : 0;
        ed_color_t c = ed_lerp_color(top, bottom, t);
        uint16_t *row = cv->fb + py * cv->w;
        if (r <= 0 || w < 2 * r || h < 2 * r) {
            for (int px = px0; px < px1; px++) {
                int cov = rrect_cover(px, py, (float)x, (float)y, (float)w, (float)h, (float)r);
                if (cov > 0) row[px] = blend565(row[px], c, (uint32_t)cov);
            }
            continue;
        }
        if (i >= r && i < h - r) {
            fill_row_fast(row + px0, px1 - px0, c);
            continue;
        }
        int mx0 = px0 > ml ? px0 : ml;
        int mx1 = px1 < mr ? px1 : mr;
        if (mx0 < mx1) fill_row_fast(row + mx0, mx1 - mx0, c);
        int lx0 = px0 > x ? px0 : x, lx1 = px1 < ml ? px1 : ml;
        for (int px = lx0; px < lx1; px++) {
            int cov = rrect_cover(px, py, (float)x, (float)y, (float)w, (float)h, (float)r);
            if (cov > 0) row[px] = blend565(row[px], c, (uint32_t)cov);
        }
        int rx0 = px0 > mr ? px0 : mr, rx1 = px1 < x + w ? px1 : x + w;
        for (int px = rx0; px < rx1; px++) {
            int cov = rrect_cover(px, py, (float)x, (float)y, (float)w, (float)h, (float)r);
            if (cov > 0) row[px] = blend565(row[px], c, (uint32_t)cov);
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

#define FONT_CACHE_WAYS 64
typedef struct {
    uint32_t cp;
    const uint8_t *entry;
} font_cache_t;
static font_cache_t s_font_cache[3][FONT_CACHE_WAYS];
static bool s_font_cache_init;

static void font_cache_reset(void)
{
    for (int i = 0; i < 3; i++) {
        for (int j = 0; j < FONT_CACHE_WAYS; j++) {
            s_font_cache[i][j].cp = 0xFFFFFFFEu;
            s_font_cache[i][j].entry = NULL;
        }
    }
    s_font_cache_init = true;
}

bool ed_fonts_init(const uint8_t *f16, size_t l16, const uint8_t *f20, size_t l20,
                   const uint8_t *f24, size_t l24)
{
    s_fonts_loaded[0] = ed_font_load(&s_fonts[0], f16, l16) == 0;
    s_fonts_loaded[1] = ed_font_load(&s_fonts[1], f20, l20) == 0;
    s_fonts_loaded[2] = ed_font_load(&s_fonts[2], f24, l24) == 0;
    font_cache_reset();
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
    int fi = -1;
    if (s_font_cache_init) {
        for (int i = 0; i < 3; i++) {
            if (f == &s_fonts[i]) { fi = i; break; }
        }
    }
    font_cache_t *slot = NULL;
    if (fi >= 0) {
        slot = &s_font_cache[fi][cp & (FONT_CACHE_WAYS - 1)];
        if (slot->cp == cp) {
            f->last_cp = cp;
            f->last_entry = slot->entry;
            return slot->entry;
        }
    }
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
    if (slot) {
        slot->cp = cp;
        slot->entry = res;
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
    int dx0 = gx + bx * scale;
    int dy0 = gy + by * scale;
    int dw = w * scale, dh = h * scale;
    int x0 = dx0 < cv->cx ? cv->cx : dx0;
    int y0 = dy0 < cv->cy ? cv->cy : dy0;
    int x1 = dx0 + dw > cv->cx + cv->cw ? cv->cx + cv->cw : dx0 + dw;
    int y1 = dy0 + dh > cv->cy + cv->ch ? cv->cy + cv->ch : dy0 + dh;
    if (x0 >= x1 || y0 >= y1) return;
    const uint8_t *bmp = f->data + off;
    if (scale == 1 && alpha == 255) {
        for (int py = y0; py < y1; py++) {
            const uint8_t *line = bmp + (py - dy0) * rb;
            uint16_t *row = cv->fb + py * cv->w;
            int sx = x0 - dx0;
            for (int px = x0; px < x1; px++, sx++) {
                uint8_t b = line[sx >> 1];
                int a4 = (sx & 1) ? (b & 0x0F) : (b >> 4);
                if (!a4) continue;
                if (a4 == 15) row[px] = color;
                else row[px] = blend565(row[px], color, (uint32_t)a4 * 17U);
            }
        }
        return;
    }
    for (int py = y0; py < y1; py++) {
        int sy = (py - dy0) / scale;
        const uint8_t *line = bmp + sy * rb;
        uint16_t *row = cv->fb + py * cv->w;
        for (int px = x0; px < x1; px++) {
            int sx = (px - dx0) / scale;
            uint8_t b = line[sx >> 1];
            int a4 = (sx & 1) ? (b & 0x0F) : (b >> 4);
            if (!a4) continue;
            uint32_t a = (uint32_t)a4 * 17U;
            if (alpha != 255) a = a * alpha / 255U;
            if (a >= 250) row[px] = color;
            else if (a > 0) row[px] = blend565(row[px], color, a);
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
#define ICON_CACHE_SIZE 16
static ed_icon_t s_icon_cache[ICON_CACHE_SIZE];
static bool s_icon_cache_valid[ICON_CACHE_SIZE];

int ed_icons_load(const uint8_t *blob, size_t len)
{
    if (!blob || len < 8 || memcmp(blob, "EDIC", 4) != 0) return -1;
    s_icon_blob = blob;
    s_icon_count = rd32(blob + 4);
    memset(s_icon_cache_valid, 0, sizeof(s_icon_cache_valid));
    return (int)s_icon_count;
}

static const ed_icon_t *icon_find(const char *name)
{
    if (!s_icon_blob || !name) return NULL;
    uint32_t h = 2166136261u;
    for (const char *p = name; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
    int slot = (int)(h & (ICON_CACHE_SIZE - 1));
    if (s_icon_cache_valid[slot] && strcmp(s_icon_cache[slot].name, name) == 0) {
        return &s_icon_cache[slot];
    }
    for (uint32_t i = 0; i < s_icon_count; i++) {
        const uint8_t *e = s_icon_blob + 8 + i * 36;
        if (strncmp((const char *)e, name, 23) == 0) {
            ed_icon_t *c = &s_icon_cache[slot];
            memcpy(c->name, e, 24);
            c->name[23] = 0;
            c->w = (uint16_t)(rd32(e + 24) & 0xFFFF);
            c->h = (uint16_t)(rd32(e + 28) & 0xFFFF);
            c->alpha = s_icon_blob + rd32(e + 32);
            s_icon_cache_valid[slot] = true;
            return c;
        }
    }
    return NULL;
}

void ed_icon_draw(ed_canvas_t *cv, const char *name, int x, int y, int size, ed_color_t color, uint8_t alpha)
{
    const ed_icon_t *ic = icon_find(name);
    if (!ic || size <= 0) return;
    int x0 = x < cv->cx ? cv->cx : x;
    int y0 = y < cv->cy ? cv->cy : y;
    int x1 = x + size > cv->cx + cv->cw ? cv->cx + cv->cw : x + size;
    int y1 = y + size > cv->cy + cv->ch ? cv->cy + cv->ch : y + size;
    if (x0 >= x1 || y0 >= y1) return;
    int rb = ic->w / 2;
    int map[128];
    bool use_map = size <= 128;
    if (use_map) {
        for (int i = 0; i < size; i++) map[i] = i * ic->w / size;
    }
    for (int py = y0; py < y1; py++) {
        int sy = (py - y) * ic->h / size;
        const uint8_t *line = ic->alpha + sy * rb;
        uint16_t *row = cv->fb + py * cv->w;
        for (int px = x0; px < x1; px++) {
            int sx = use_map ? map[px - x] : (px - x) * ic->w / size;
            uint8_t b = line[sx >> 1];
            int a4 = (sx & 1) ? (b & 0x0F) : (b >> 4);
            if (!a4) continue;
            uint32_t a = (uint32_t)a4 * 17U;
            if (alpha != 255) a = a * alpha / 255U;
            if (a >= 250) row[px] = color;
            else if (a > 0) row[px] = blend565(row[px], color, a);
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
    static int sx0[128], sx1[128], swx[128];
    const bool use_x = size <= 128;
    if (use_x) {
        for (int dx = 0; dx < size; dx++) {
            float sx = ((dx + 0.5f) * 96.0f / (float)size) - 0.5f;
            int x0 = (int)floorf(sx);
            float fx = sx - x0;
            if (x0 < 0) { x0 = 0; fx = 0; }
            sx0[dx] = x0;
            sx1[dx] = x0 + 1 < 96 ? x0 + 1 : 95;
            swx[dx] = (int)(fx * 256.0f + 0.5f);
        }
    }
    for (int dy = 0; dy < size; dy++) {
        int py = y + dy;
        if (py < cv->cy || py >= cv->cy + cv->ch) continue;
        float sy = ((dy + 0.5f) * 96.0f / (float)size) - 0.5f;
        int y0 = (int)floorf(sy);
        float fy = sy - y0;
        if (y0 < 0) { y0 = 0; fy = 0; }
        int y1 = y0 + 1 < 96 ? y0 + 1 : 95;
        int wy = (int)(fy * 256.0f + 0.5f);
        int iwy = 256 - wy;
        const uint16_t *r0 = rgb + y0 * 96, *r1 = rgb + y1 * 96;
        const uint8_t *a0 = al + y0 * 48, *a1 = al + y1 * 48;
        uint16_t *row = cv->fb + py * cv->w;
        for (int dx = 0; dx < size; dx++) {
            int px = x + dx;
            if (px < cv->cx || px >= cv->cx + cv->cw) continue;
            int x0 = use_x ? sx0[dx] : 0;
            int x1 = use_x ? sx1[dx] : 0;
            int wx = use_x ? swx[dx] : 0;
            if (!use_x) {
                float sx = ((dx + 0.5f) * 96.0f / (float)size) - 0.5f;
                x0 = (int)floorf(sx);
                float fx = sx - x0;
                if (x0 < 0) { x0 = 0; fx = 0; }
                x1 = x0 + 1 < 96 ? x0 + 1 : 95;
                wx = (int)(fx * 256.0f + 0.5f);
            }
            int iwx = 256 - wx;
            uint32_t w00 = (uint32_t)iwx * (uint32_t)iwy;
            uint32_t w10 = (uint32_t)wx * (uint32_t)iwy;
            uint32_t w01 = (uint32_t)iwx * (uint32_t)wy;
            uint32_t w11 = (uint32_t)wx * (uint32_t)wy;
            uint32_t c00 = r0[x0], c10 = r0[x1], c01 = r1[x0], c11 = r1[x1];
            uint32_t r = (((c00 >> 11) & 31U) * w00 + ((c10 >> 11) & 31U) * w10 +
                          ((c01 >> 11) & 31U) * w01 + ((c11 >> 11) & 31U) * w11 + 32768U) >> 16;
            uint32_t g = (((c00 >> 5) & 63U) * w00 + ((c10 >> 5) & 63U) * w10 +
                          ((c01 >> 5) & 63U) * w01 + ((c11 >> 5) & 63U) * w11 + 32768U) >> 16;
            uint32_t b = ((c00 & 31U) * w00 + (c10 & 31U) * w10 +
                          (c01 & 31U) * w01 + (c11 & 31U) * w11 + 32768U) >> 16;
            uint32_t a00 = (uint32_t)((a0[x0 >> 1] >> ((x0 & 1) ? 0 : 4)) & 0x0F) * 17U;
            uint32_t a10 = (uint32_t)((a0[x1 >> 1] >> ((x1 & 1) ? 0 : 4)) & 0x0F) * 17U;
            uint32_t a01 = (uint32_t)((a1[x0 >> 1] >> ((x0 & 1) ? 0 : 4)) & 0x0F) * 17U;
            uint32_t a11 = (uint32_t)((a1[x1 >> 1] >> ((x1 & 1) ? 0 : 4)) & 0x0F) * 17U;
            uint32_t a = (a00 * w00 + a10 * w10 + a01 * w01 + a11 * w11 + 32768U) >> 16;
            if (a == 0) continue;
            uint32_t packed = (r << 11) | (g << 5) | b;
            row[px] = blend565(row[px], (ed_color_t)packed, a);
        }
    }
}

void ed_appicon_draw(ed_canvas_t *cv, const char *name, int x, int y, int size)
{
    const uint8_t *data = ed_appicon_find(name);
    if (data) ed_appicon_draw_raw(cv, data, x, y, size);
}
