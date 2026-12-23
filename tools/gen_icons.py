#!/usr/bin/env python3
"""Generate UI icon masks (ui_icons.bin) and app icons (app_icons.bin)."""
import math
import os
import struct

from PIL import Image, ImageDraw, ImageFont

OUT_DIR = os.path.join(os.path.dirname(__file__), "..", "components", "espdroid", "assets")
FONT_BOLD = r"C:\Windows\Fonts\msyhbd.ttc"
S = 4  # supersample factor for 24px icons
N = 24 * S


def canvas():
    img = Image.new("L", (N, N), 0)
    return img, ImageDraw.Draw(img)


def line(d, pts, width, fill=255, round_caps=True):
    pts = [(x * S, y * S) for x, y in pts]
    w = int(width * S)
    d.line(pts, fill=fill, width=w, joint="curve")
    if round_caps:
        r = w / 2
        for x, y in (pts[0], pts[-1]):
            d.ellipse((x - r, y - r, x + r, y + r), fill=fill)


def circle(d, cx, cy, r, fill=255, outline=0, width=0):
    box = ((cx - r) * S, (cy - r) * S, (cx + r) * S, (cy + r) * S)
    if outline:
        d.ellipse(box, fill=fill, outline=outline, width=int(width * S))
    else:
        d.ellipse(box, fill=fill)


def rrect(d, x0, y0, x1, y1, r, fill=255, outline=0, width=0):
    box = (x0 * S, y0 * S, x1 * S, y1 * S)
    if outline:
        d.rounded_rectangle(box, radius=r * S, fill=fill, outline=outline, width=int(width * S))
    else:
        d.rounded_rectangle(box, radius=r * S, fill=fill)


def polygon(d, pts, fill=255):
    d.polygon([(x * S, y * S) for x, y in pts], fill=fill)


def arc(d, cx, cy, r, a0, a1, width, fill=255):
    box = ((cx - r) * S, (cy - r) * S, (cx + r) * S, (cy + r) * S)
    d.arc(box, a0, a1, fill=fill, width=int(width * S))


def glyph(d, ch, size, cx, cy, fill=255, bold=True):
    f = ImageFont.truetype(FONT_BOLD, int(size * S))
    bbox = d.textbbox((0, 0), ch, font=f)
    w, h = bbox[2] - bbox[0], bbox[3] - bbox[1]
    d.text((cx * S - w / 2 - bbox[0], cy * S - h / 2 - bbox[1]), ch, font=f, fill=fill)


def icon_back(d, fill=255):
    line(d, [(14.5, 4.5), (7, 12), (14.5, 19.5)], 2.4, fill)


def icon_arrow_left(d, fill=255):
    line(d, [(11, 5), (4, 12), (11, 19)], 2.2, fill)
    line(d, [(4.5, 12), (20, 12)], 2.2, fill)


def icon_arrow_right(d, fill=255):
    line(d, [(13, 5), (20, 12), (13, 19)], 2.2, fill)
    line(d, [(19.5, 12), (4, 12)], 2.2, fill)


def icon_home(d, fill=255):
    circle(d, 12, 12, 5.2, fill)


def icon_home_outline(d, fill=255):
    polygon(d, [(12, 3.5), (21, 11), (18.5, 11), (18.5, 20), (14, 20), (14, 14.5), (10, 14.5), (10, 20), (5.5, 20), (5.5, 11), (3, 11)], fill)


def icon_recents(d, fill=255):
    rrect(d, 5.5, 5.5, 18.5, 18.5, 3, outline=fill, width=2.2)


def icon_wifi(d, fill=255):
    arc(d, 12, 18.5, 3.2, 225, 315, 2.2, fill)
    arc(d, 12, 18.5, 7.6, 225, 315, 2.2, fill)
    arc(d, 12, 18.5, 12.5, 225, 315, 2.2, fill)
    circle(d, 12, 18.5, 1.5, fill)


def icon_battery(d, fill=255):
    rrect(d, 2.5, 7.5, 19, 16.5, 2.4, outline=fill, width=1.8)
    rrect(d, 19.2, 10, 21.6, 14, 0.8, fill)
    rrect(d, 4.6, 9.6, 15.5, 14.4, 1.2, fill)


def icon_battery_low(d, fill=255):
    rrect(d, 2.5, 7.5, 19, 16.5, 2.4, outline=fill, width=1.8)
    rrect(d, 19.2, 10, 21.6, 14, 0.8, fill)
    rrect(d, 4.6, 9.6, 8.4, 14.4, 1.0, fill)


def icon_search(d, fill=255):
    circle(d, 10.5, 10.5, 6.4, outline=fill, width=2.0)
    line(d, [(15.4, 15.4), (20.5, 20.5)], 2.4, fill)


def icon_clock(d, fill=255):
    circle(d, 12, 12, 8.6, outline=fill, width=2.0)
    line(d, [(12, 7.2), (12, 12), (15.6, 14.2)], 2.0, fill)


def icon_info(d, fill=255):
    circle(d, 12, 12, 8.8, outline=fill, width=2.0)
    circle(d, 12, 7.8, 1.25, fill)
    line(d, [(12, 11), (12, 16.8)], 2.2, fill)


def icon_sun(d, fill=255):
    circle(d, 12, 12, 4.2, fill)
    for i in range(8):
        a = i * math.pi / 4
        line(d, [(12 + 7.0 * math.cos(a), 12 + 7.0 * math.sin(a)),
                 (12 + 10.0 * math.cos(a), 12 + 10.0 * math.sin(a))], 1.9, fill)


def icon_moon(d, fill=255):
    circle(d, 12, 12, 8.2, fill)
    # carve crescent
    img = d._image
    inv = Image.new("L", (N, N), 0)
    di = ImageDraw.Draw(inv)
    di.ellipse(((15.2 - 7.0) * S, (8.6 - 7.0) * S, (15.2 + 7.0) * S, (8.6 + 7.0) * S), fill=fill)
    # subtract inv from img
    from PIL import ImageChops
    d._image.paste(ImageChops.subtract(img, inv))


def icon_list(d, fill=255):
    for y in (6.5, 12, 17.5):
        circle(d, 4.6, y, 1.35, fill)
        line(d, [(8, y), (20.2, y)], 2.0, fill)


def icon_font(d, fill=255):
    glyph(d, "Aa", 12.5, 12, 12.5, fill)


def icon_trash(d, fill=255):
    line(d, [(4.5, 7), (19.5, 7)], 2.0, fill)
    rrect(d, 9, 3.6, 15, 6.4, 0.8, fill)
    line(d, [(6.5, 8), (7.6, 20), (16.4, 20), (17.5, 8)], 2.0, fill)
    line(d, [(10.2, 11), (10.7, 17)], 1.7, fill)
    line(d, [(13.8, 11), (13.3, 17)], 1.7, fill)


def icon_plus(d, fill=255):
    line(d, [(12, 5), (12, 19)], 2.4, fill)
    line(d, [(5, 12), (19, 12)], 2.4, fill)


def icon_close(d, fill=255):
    line(d, [(6, 6), (18, 18)], 2.4, fill)
    line(d, [(18, 6), (6, 18)], 2.4, fill)


def icon_check(d, fill=255):
    line(d, [(4.5, 12.5), (9.8, 17.8), (19.5, 6.8)], 2.6, fill)


def icon_star(d, fill=255):
    pts = []
    for i in range(10):
        a = -math.pi / 2 + i * math.pi / 5
        r = 9.2 if i % 2 == 0 else 4.2
        pts.append((12 + r * math.cos(a), 12 + r * math.sin(a)))
    polygon(d, pts, fill)


def icon_folder(d, fill=255):
    polygon(d, [(3, 6), (9.5, 6), (11.5, 8.2), (21, 8.2), (21, 19), (3, 19)], fill)
    rrect(d, 4.6, 10, 19.4, 17.8, 1.5, fill=0)
    polygon(d, [(5.4, 11), (18.6, 11), (18.6, 18), (5.4, 18)], fill)


def icon_refresh(d, fill=255):
    arc(d, 12, 12, 7.6, 40, 330, 2.2, fill)
    polygon(d, [(20.3, 4.0), (20.9, 10.6), (14.5, 9.2)], fill)


def icon_power(d, fill=255):
    arc(d, 12, 13, 7.6, 300, 240, 2.2, fill)
    line(d, [(12, 3.5), (12, 11.5)], 2.4, fill)


def icon_download(d, fill=255):
    line(d, [(12, 3.5), (12, 15)], 2.3, fill)
    line(d, [(6.8, 10.2), (12, 15.4), (17.2, 10.2)], 2.3, fill)
    line(d, [(4.5, 20), (19.5, 20)], 2.3, fill)


def icon_upload(d, fill=255):
    line(d, [(12, 15.5), (12, 4)], 2.3, fill)
    line(d, [(6.8, 9.2), (12, 4), (17.2, 9.2)], 2.3, fill)
    line(d, [(4.5, 20), (19.5, 20)], 2.3, fill)


def icon_more(d, fill=255):
    for x in (5.5, 12, 18.5):
        circle(d, x, 12, 1.7, fill)


def icon_bookmark(d, fill=255):
    polygon(d, [(6, 3.5), (18, 3.5), (18, 21), (12, 16.6), (6, 21)], fill)


def icon_gear(d, fill=255):
    for i in range(8):
        a = i * math.pi / 4
        line(d, [(12 + 6.2 * math.cos(a), 12 + 6.2 * math.sin(a)),
                 (12 + 9.6 * math.cos(a), 12 + 9.6 * math.sin(a))], 3.2, fill)
    circle(d, 12, 12, 7.2, fill)
    circle(d, 12, 12, 3.0, fill=0)


def icon_book(d, fill=255):
    # open book
    polygon(d, [(12, 6.2), (9.2, 4.9), (3.5, 4.9), (3.5, 18), (9.2, 18), (12, 19.3)], fill)
    polygon(d, [(12, 6.2), (14.8, 4.9), (20.5, 4.9), (20.5, 18), (14.8, 18), (12, 19.3)], fill)
    line(d, [(12, 6.5), (12, 19)], 1.4, fill=0)
    line(d, [(6, 8.5), (9.5, 8.5)], 1.2, fill=0)
    line(d, [(14.5, 8.5), (18, 8.5)], 1.2, fill=0)


def icon_catalog(d, fill=255):
    for y in (6, 12, 18):
        rrect(d, 3.5, y - 1.5, 6.5, y + 1.5, 0.7, fill)
        line(d, [(9, y), (20.5, y)], 1.9, fill)


def icon_circle_dot(d, fill=255):
    circle(d, 12, 12, 4, fill)


def icon_eye(d, fill=255):
    arc(d, 12, 18, 11, 215, 325, 2.2, fill)
    arc(d, 12, 6, 11, 35, 145, 2.2, fill)
    circle(d, 12, 12, 3.0, fill)


def icon_user(d, fill=255):
    circle(d, 12, 8.2, 4.2, fill)
    d.chord((3.2 * S, 13.2 * S, 20.8 * S, 31.2 * S), 180, 360, fill=fill)


def icon_lock(d, fill=255):
    arc(d, 12, 10.5, 4.4, 180, 360, 2.2, fill)
    rrect(d, 5.2, 10.2, 18.8, 21, 2.4, fill)
    circle(d, 12, 14.8, 1.5, fill=0)
    rrect(d, 11.1, 15.4, 12.9, 18.8, 0.5, fill=0)


def icon_camera(d, fill=255):
    rrect(d, 2.8, 7.2, 21.2, 19.2, 3.0, fill)
    polygon(d, [(8.2, 7.2), (9.8, 4.8), (14.2, 4.8), (15.8, 7.2)], fill)
    circle(d, 12, 13.2, 3.6, fill=0)
    circle(d, 12, 13.2, 1.9, fill)
    circle(d, 18.4, 9.8, 0.8, fill=0)


def icon_flash(d, fill=255):
    polygon(d, [(13.2, 2.8), (5.6, 13.4), (10.8, 13.4), (9.4, 21.2), (18.4, 10.0), (12.8, 10.0)], fill)


def icon_flip(d, fill=255):
    arc(d, 12, 12, 7.4, 200, 340, 2.0, fill)
    polygon(d, [(20.2, 8.0), (21.6, 12.2), (17.4, 11.4)], fill)
    arc(d, 12, 12, 7.4, 20, 160, 2.0, fill)
    polygon(d, [(3.8, 16.0), (2.4, 11.8), (6.6, 12.6)], fill)


def icon_gallery(d, fill=255):
    rrect(d, 3.0, 5.2, 21.0, 19.2, 3.2, fill)
    rrect(d, 5.4, 7.8, 18.6, 16.8, 1.8, fill=0)
    circle(d, 9.2, 10.4, 1.3, fill)
    line(d, [(6.4, 15.8), (10.0, 11.8), (13.0, 14.6), (15.8, 12.2), (17.8, 15.8)], 1.5, fill, round_caps=False)


ICONS = {
    "back": icon_back, "arrow_left": icon_arrow_left, "arrow_right": icon_arrow_right,
    "home": icon_home, "home_outline": icon_home_outline, "recents": icon_recents,
    "wifi": icon_wifi, "battery": icon_battery, "battery_low": icon_battery_low,
    "search": icon_search, "clock": icon_clock, "info": icon_info, "sun": icon_sun,
    "moon": icon_moon, "list": icon_list, "font": icon_font, "trash": icon_trash,
    "plus": icon_plus, "close": icon_close, "check": icon_check, "star": icon_star,
    "folder": icon_folder, "refresh": icon_refresh, "power": icon_power,
    "download": icon_download, "upload": icon_upload, "more": icon_more,
    "bookmark": icon_bookmark, "gear": icon_gear, "book": icon_book,
    "catalog": icon_catalog, "dot": icon_circle_dot, "eye": icon_eye, "user": icon_user,
    "lock": icon_lock, "camera": icon_camera, "flash": icon_flash, "flip": icon_flip,
    "gallery": icon_gallery,
}


def gen_ui_icons():
    entries = []
    blobs = []
    for name, fn in ICONS.items():
        img, d = canvas()
        fn(d)
        small = img.resize((24, 24), Image.LANCZOS)
        raw = small.tobytes()
        packed = bytearray(24 * 12)
        for y in range(24):
            for x in range(24):
                a = (raw[y * 24 + x] * 15 + 127) // 255
                if a:
                    if x & 1:
                        packed[y * 12 + (x >> 1)] |= a
                    else:
                        packed[y * 12 + (x >> 1)] |= a << 4
        entries.append((name, bytes(packed)))
    out = bytearray(struct.pack("<4sI", b"EDIC", len(entries)))
    hdr_size = 8 + len(entries) * 36
    off = hdr_size
    for name, data in entries:
        nb = name.encode("ascii")[:23].ljust(24, b"\0")
        out += nb + struct.pack("<III", 24, 24, off)
        off += len(data)
    for _, data in entries:
        out += data
    path = os.path.join(OUT_DIR, "ui_icons.bin")
    with open(path, "wb") as f:
        f.write(out)
    print(f"ui_icons.bin: {len(out)/1024:.1f} KB, {len(entries)} icons")


# ---------------- App icons (96x96 RGBA -> RGB565 + alpha) ----------------

def gradient(size, c0, c1, diagonal=True):
    img = Image.new("RGB", (size, size))
    px = img.load()
    for y in range(size):
        for x in range(size):
            t = (x + y) / (2 * size - 2) if diagonal else y / (size - 1)
            r = int(c0[0] + (c1[0] - c0[0]) * t)
            g = int(c0[1] + (c1[1] - c0[1]) * t)
            b = int(c0[2] + (c1[2] - c0[2]) * t)
            px[x, y] = (r, g, b)
    return img


def hexrgb(h):
    return ((h >> 16) & 255, (h >> 8) & 255, h & 255)


def app_icon_base(size, c0, c1):
    img = Image.new("RGBA", (size, size), (0, 0, 0, 0))
    grad = gradient(size, hexrgb(c0), hexrgb(c1))
    mask = Image.new("L", (size, size), 0)
    md = ImageDraw.Draw(mask)
    md.rounded_rectangle((0, 0, size - 1, size - 1), radius=int(size * 0.225), fill=255)
    img.paste(grad, (0, 0), mask)
    return img


def make_tomato(size=384):
    img = app_icon_base(size, 0xFF8A4C, 0xFF4426)
    d = ImageDraw.Draw(img)
    s = size / 384.0
    # subtle highlight circle
    # open book
    w = (255, 255, 255, 255)
    d.rounded_rectangle((84 * s, 118 * s, 300 * s, 292 * s), radius=24 * s, fill=(255, 255, 255, 46))
    # left page
    d.polygon([(192 * s, 132 * s), (192 * s, 286 * s), (104 * s, 266 * s), (104 * s, 142 * s)], fill=w)
    # right page
    d.polygon([(192 * s, 132 * s), (192 * s, 286 * s), (280 * s, 266 * s), (280 * s, 142 * s)], fill=w)
    # page lines
    for i in range(4):
        y = (168 + i * 26) * s
        d.line([(120 * s, y - 4 * s), (176 * s, y)], fill=(255, 90, 50, 200), width=int(7 * s))
        d.line([(208 * s, y), (264 * s, y - 4 * s)], fill=(255, 90, 50, 200), width=int(7 * s))
    # tomato leaf on top
    red = (255, 86, 52, 255)
    d.ellipse((232 * s, 52 * s, 312 * s, 132 * s), fill=(255, 255, 255, 255))
    d.ellipse((244 * s, 68 * s, 304 * s, 126 * s), fill=red)
    d.polygon([(270 * s, 56 * s), (286 * s, 36 * s), (292 * s, 66 * s), (312 * s, 62 * s), (284 * s, 78 * s),
               (258 * s, 62 * s)], fill=(255, 255, 255, 255))
    return img


def make_manager(size=384):
    img = app_icon_base(size, 0x6AA6FF, 0x2E63F0)
    d = ImageDraw.Draw(img)
    s = size / 384.0
    w = (255, 255, 255, 255)
    boxes = [(92, 92), (208, 92), (92, 208), (208, 208)]
    for i, (x, y) in enumerate(boxes):
        r = 26 * s
        alpha = 255 if i != 3 else 200
        d.rounded_rectangle((x * s, y * s, (x + 84) * s, (y + 84) * s), radius=r, fill=(255, 255, 255, alpha))
    return img


def make_wireless(size=384):
    img = app_icon_base(size, 0x27D8AA, 0x089C82)
    d = ImageDraw.Draw(img)
    s = size / 384.0
    w = (255, 255, 255, 255)
    # phone outline + wifi
    d.rounded_rectangle((132 * s, 70 * s, 252 * s, 314 * s), radius=30 * s, outline=w, width=int(18 * s))
    d.rounded_rectangle((170 * s, 270 * s, 214 * s, 284 * s), radius=7 * s, fill=w)
    # arrow up on screen
    d.line([(192 * s, 226 * s), (192 * s, 132 * s)], fill=w, width=int(20 * s))
    d.polygon([(192 * s, 104 * s), (148 * s, 158 * s), (236 * s, 158 * s)], fill=w)
    # broadcast arcs
    for r in (70, 112):
        d.arc(((192 - r) * s, (196 - r) * s, (192 + r) * s, (196 + r) * s), 300, 360, fill=w, width=int(16 * s))
    return img


def make_settings(size=384):
    img = app_icon_base(size, 0x8894FF, 0x4A55E8)
    d = ImageDraw.Draw(img)
    s = size / 384.0
    w = (255, 255, 255, 255)
    cx = cy = 192
    for i in range(8):
        a = i * math.pi / 4
        x0, y0 = cx + 86 * math.cos(a), cy + 86 * math.sin(a)
        x1, y1 = cx + 138 * math.cos(a), cy + 138 * math.sin(a)
        d.line([(x0 * s, y0 * s), (x1 * s, y1 * s)], fill=w, width=int(46 * s))
        r = 23 * s
        d.ellipse((x1 * s - r, y1 * s - r, x1 * s + r, y1 * s + r), fill=w)
    d.ellipse(((cx - 104) * s, (cy - 104) * s, (cx + 104) * s, (cy + 104) * s), fill=w)
    d.ellipse(((cx - 44) * s, (cy - 44) * s, (cx + 44) * s, (cy + 44) * s), fill=(92, 102, 240, 255))
    return img


def make_apk(size=384):
    img = app_icon_base(size, 0x48DC8D, 0x14A257)
    d = ImageDraw.Draw(img)
    s = size / 384.0
    w = (255, 255, 255, 255)
    # android robot head + body
    d.chord((108 * s, 96 * s, 276 * s, 264 * s), 180, 360, fill=w)
    d.line([(150 * s, 112 * s), (128 * s, 70 * s)], fill=w, width=int(16 * s))
    d.line([(234 * s, 112 * s), (256 * s, 70 * s)], fill=w, width=int(16 * s))
    d.ellipse((150 * s, 160 * s, 172 * s, 182 * s), fill=(30, 165, 90, 255))
    d.ellipse((212 * s, 160 * s, 234 * s, 182 * s), fill=(30, 165, 90, 255))
    d.rounded_rectangle((116 * s, 196 * s, 268 * s, 318 * s), radius=22 * s, fill=w)
    return img


def make_camera(size=384):
    img = app_icon_base(size, 0x4A7A8C, 0x1E3542)
    d = ImageDraw.Draw(img)
    s = size / 384.0
    w = (255, 255, 255, 255)
    # camera body + top bump
    d.rounded_rectangle((66 * s, 112 * s, 318 * s, 304 * s), radius=34 * s, fill=w)
    d.polygon([(118 * s, 112 * s), (144 * s, 74 * s), (240 * s, 74 * s), (266 * s, 112 * s)], fill=w)
    # lens
    d.ellipse((126 * s, 142 * s, 258 * s, 274 * s), fill=(45, 80, 96, 255))
    d.ellipse((150 * s, 166 * s, 234 * s, 250 * s), fill=(255, 255, 255, 255))
    d.ellipse((174 * s, 190 * s, 210 * s, 226 * s), fill=(45, 80, 96, 255))
    # flash dot
    d.ellipse((270 * s, 138 * s, 296 * s, 164 * s), fill=(45, 80, 96, 255))
    return img


APPS = {
    "tomato": make_tomato,
    "manager": make_manager,
    "wireless": make_wireless,
    "settings": make_settings,
    "apk": make_apk,
    "camera": make_camera,
}


def gen_app_icons():
    entries = []
    for name, fn in APPS.items():
        big = fn(384)
        img = big.resize((96, 96), Image.LANCZOS).convert("RGBA")
        px = img.load()
        rgb = bytearray()
        alpha = bytearray(96 * 48)
        for y in range(96):
            for x in range(96):
                r, g, b, a = px[x, y]
                v = ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3)
                rgb += struct.pack("<H", v)
                a4 = (a * 15 + 127) // 255
                if a4:
                    if x & 1:
                        alpha[y * 48 + (x >> 1)] |= a4
                    else:
                        alpha[y * 48 + (x >> 1)] |= a4 << 4
        entries.append((name, bytes(rgb) + bytes(alpha)))
    out = bytearray(struct.pack("<4sI", b"EDAI", len(entries)))
    off = 8 + len(entries) * 32
    for name, data in entries:
        nb = name.encode("ascii")[:23].ljust(24, b"\0")
        out += nb + struct.pack("<II", off, 96)
        off += len(data)
    for _, data in entries:
        out += data
    path = os.path.join(OUT_DIR, "app_icons.bin")
    with open(path, "wb") as f:
        f.write(out)
    print(f"app_icons.bin: {len(out)/1024:.1f} KB, {len(entries)} icons")


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    gen_ui_icons()
    gen_app_icons()
    # preview
    prev = os.path.join(os.environ.get("TEMP", "."), "espdroid_previews")
    os.makedirs(prev, exist_ok=True)
    sheet = Image.new("RGB", (96 * len(APPS) + 320, 300), (245, 245, 245))
    for i, (name, fn) in enumerate(APPS.items()):
        sheet.paste(fn(384).resize((96, 96), Image.LANCZOS), (10 + i * 104, 10), fn(384).resize((96, 96), Image.LANCZOS))
    x = 10
    y = 120
    for name, fn in ICONS.items():
        img, d = canvas()
        fn(d)
        small = img.resize((24, 24), Image.LANCZOS).point(lambda v: 255 - v)
        sheet.paste(small.convert("RGB"), (x, y))
        x += 30
        if x > 700:
            x = 10
            y += 32
    sheet.save(os.path.join(prev, "icons.png"))


if __name__ == "__main__":
    main()
