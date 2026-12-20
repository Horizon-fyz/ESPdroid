#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef uint16_t ed_color_t;

/* ---------- color helpers ---------- */

static inline ed_color_t ed_rgb(uint32_t rgb)
{
    uint32_t r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    return (ed_color_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static inline uint32_t ed_rgb565_to_rgb888(ed_color_t c)
{
    uint32_t r = (c >> 11) & 0x1F, g = (c >> 5) & 0x3F, b = c & 0x1F;
    r = (r << 3) | (r >> 2);
    g = (g << 2) | (g >> 4);
    b = (b << 3) | (b >> 2);
    return (r << 16) | (g << 8) | b;
}

static inline ed_color_t ed_lerp_color(ed_color_t a, ed_color_t b, int t)
{
    /* t in 0..255 */
    uint32_t ar = (a >> 11) & 0x1F, ag = (a >> 5) & 0x3F, ab = a & 0x1F;
    uint32_t br = (b >> 11) & 0x1F, bg = (b >> 5) & 0x3F, bb = b & 0x1F;
    uint32_t r = (ar * (255 - t) + br * t) / 255;
    uint32_t g = (ag * (255 - t) + bg * t) / 255;
    uint32_t bl = (ab * (255 - t) + bb * t) / 255;
    return (ed_color_t)((r << 11) | (g << 5) | bl);
}

/* ---------- canvas ---------- */

typedef struct {
    uint16_t *fb;
    int w, h;
    int cx, cy, cw, ch; /* clip rectangle */
} ed_canvas_t;

void ed_canvas_init(ed_canvas_t *cv, uint16_t *fb, int w, int h);
void ed_canvas_set_clip(ed_canvas_t *cv, int x, int y, int w, int h);
void ed_canvas_reset_clip(ed_canvas_t *cv);

void ed_fill(ed_canvas_t *cv, ed_color_t color);
void ed_fill_rect(ed_canvas_t *cv, int x, int y, int w, int h, ed_color_t color);
void ed_fill_rect_a(ed_canvas_t *cv, int x, int y, int w, int h, ed_color_t color, uint8_t alpha);
void ed_fill_round_rect(ed_canvas_t *cv, int x, int y, int w, int h, int r, ed_color_t color);
void ed_fill_round_rect_a(ed_canvas_t *cv, int x, int y, int w, int h, int r, ed_color_t color, uint8_t alpha);
void ed_stroke_round_rect(ed_canvas_t *cv, int x, int y, int w, int h, int r, int thickness, ed_color_t color, uint8_t alpha);
void ed_fill_circle(ed_canvas_t *cv, int cx, int cy, int r, ed_color_t color);
void ed_fill_circle_a(ed_canvas_t *cv, int cx, int cy, int r, ed_color_t color, uint8_t alpha);
void ed_draw_line(ed_canvas_t *cv, int x0, int y0, int x1, int y1, int thickness, ed_color_t color, uint8_t alpha);
void ed_gradient_rect_v(ed_canvas_t *cv, int x, int y, int w, int h, ed_color_t top, ed_color_t bottom);
void ed_fill_round_rect_gradient_v(ed_canvas_t *cv, int x, int y, int w, int h, int r, ed_color_t top, ed_color_t bottom);
void ed_gradient_rect_h(ed_canvas_t *cv, int x, int y, int w, int h, ed_color_t left, ed_color_t right);

/* ---------- bitmap fonts ---------- */

typedef struct {
    const uint8_t *data;
    size_t len;
    uint16_t size, ascent, descent, line_height, max_h;
    uint32_t count;
    uint32_t entries_off, data_off;
    /* last glyph cache */
    uint32_t last_cp;
    const uint8_t *last_entry;
} ed_font_t;

int ed_font_load(ed_font_t *f, const uint8_t *data, size_t len);
bool ed_fonts_init(const uint8_t *f16, size_t l16, const uint8_t *f20, size_t l20,
                   const uint8_t *f24, size_t l24);
const ed_font_t *ed_font_get(int px); /* 16, 20 or 24 (nearest) */
int ed_font_glyph_advance(const ed_font_t *f, uint32_t cp);

int ed_text_width(const ed_font_t *f, const char *s);
int ed_text_width_n(const ed_font_t *f, const char *s, int n);
int ed_text_draw(ed_canvas_t *cv, int x, int y_top, const ed_font_t *f, ed_color_t color, const char *s);
int ed_text_draw_n(ed_canvas_t *cv, int x, int y_top, const ed_font_t *f, ed_color_t color, const char *s, int n);
int ed_text_draw_bytes(ed_canvas_t *cv, int x, int y_top, const ed_font_t *f, ed_color_t color, const char *s, int nbytes);
int ed_text_draw_center(ed_canvas_t *cv, int cx, int y_top, const ed_font_t *f, ed_color_t color, const char *s);
int ed_text_draw_right(ed_canvas_t *cv, int right_x, int y_top, const ed_font_t *f, ed_color_t color, const char *s);
int ed_text_draw_scaled(ed_canvas_t *cv, int x, int y_top, const ed_font_t *f, ed_color_t color, const char *s, int scale);
int ed_text_draw_ellipsis(ed_canvas_t *cv, int x, int y_top, const ed_font_t *f, ed_color_t color, const char *s, int max_w);

uint32_t ed_utf8_next(const char **p);
int ed_utf8_encode(uint32_t cp, char *out);

/* ---------- icon packs ---------- */

int ed_icons_load(const uint8_t *blob, size_t len);
void ed_icon_draw(ed_canvas_t *cv, const char *name, int x, int y, int size, ed_color_t color, uint8_t alpha);
void ed_icon_draw_center(ed_canvas_t *cv, const char *name, int cx, int cy, int size, ed_color_t color, uint8_t alpha);

int ed_appicons_load(const uint8_t *blob, size_t len);
const uint8_t *ed_appicon_find(const char *name); /* 96x96 rgb565 + 96x48 alpha4bpp */
void ed_appicon_draw(ed_canvas_t *cv, const char *name, int x, int y, int size);
void ed_appicon_draw_raw(ed_canvas_t *cv, const uint8_t *data, int x, int y, int size);

#ifdef __cplusplus
}
#endif
