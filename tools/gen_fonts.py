#!/usr/bin/env python3
"""Generate 4bpp bitmap CJK fonts for ESP-Droid.

Output format (little endian):
  header: magic 'EDF1', u16 size, ascent, descent, line_height, max_h,
          u32 count, u32 entries_off, u32 data_off
  entries[count]: u32 codepoint, u32 bitmap_off, i16 bx, by,
                  u8 w, h, advance, row_bytes, u16 pad
  bitmaps: 4bpp alpha rows, two pixels per byte (high nibble first).
"""
import os
import struct
import sys

from PIL import Image, ImageDraw, ImageFont

FONT_PATH = r"C:\Windows\Fonts\msyh.ttc"
OUT_DIR = os.path.join(os.path.dirname(__file__), "..", "components", "espdroid", "assets")
SIZES = [16, 20, 24]

EXTRA_CHARS = (
    "“”‘’—…·×÷°±★☆●○◆◇■□▲△▼▽→←↑↓￥✓✔✕•※℃"
    "①②③④⑤⑥⑦⑧⑨⑩"
    "，。！？、；：（）《》【】「」『』〔〕"
    "　"
)


def collect_charset(book_chars=""):
    chars = set()
    for c in range(0x20, 0x7F):
        chars.add(chr(c))
    # GB2312 symbols (rows 1-9) and hanzi (rows 16-87)
    for hi in list(range(0xA1, 0xAA)) + list(range(0xB0, 0xF8)):
        for lo in range(0xA1, 0xFF):
            try:
                ch = bytes([hi, lo]).decode("gb2312")
                chars.add(ch)
            except UnicodeDecodeError:
                pass
    chars.update(EXTRA_CHARS)
    chars.update(book_chars)
    chars = {c for c in chars if ord(c) >= 0x20 and ord(c) <= 0xFFFF}
    return sorted(chars, key=ord)


def build_font(size, chars):
    font = ImageFont.truetype(FONT_PATH, size, index=0)
    ascent, descent = font.getmetrics()
    line_height = ascent + descent
    entries = []
    blobs = []
    offset = 0
    max_h = 0

    for ch in chars:
        cp = ord(ch)
        try:
            advance = int(round(font.getlength(ch)))
        except Exception:
            advance = size
        if advance <= 0:
            advance = 0 if ch == " " else max(1, size // 2)
        pad = size + 8
        cell = Image.new("L", (pad * 2 + size * 2, pad * 2 + size * 2), 0)
        cdr = ImageDraw.Draw(cell)
        cdr.text((pad, pad), ch, font=font, fill=255, anchor="la")
        bbox = cell.getbbox()
        if not bbox:
            entries.append((cp, 0, 0, 0, 0, 0, min(advance, 255), 0))
            continue
        x0, y0, x1, y1 = bbox
        w, h = x1 - x0, y1 - y0
        ox, oy = x0 - pad, y0 - pad
        raw = cell.crop(bbox).tobytes()
        if w > 124 or h > 124:
            entries.append((cp, 0, 0, 0, 0, 0, min(advance, 255), 0))
            continue
        rb = (w + 1) // 2
        packed = bytearray(rb * h)
        for y in range(h):
            row = raw[y * w:(y + 1) * w]
            for x in range(w):
                a = (row[x] * 15 + 127) // 255
                if a:
                    if x & 1:
                        packed[y * rb + (x >> 1)] |= a
                    else:
                        packed[y * rb + (x >> 1)] |= a << 4
        blobs.append(bytes(packed))
        entries.append((cp, offset, ox, oy, w, h, min(advance, 255), rb))
        offset += len(packed)
        max_h = max(max_h, h)

    header_size = 28
    entry_size = 18
    entries_off = header_size
    data_off = entries_off + entry_size * len(entries)
    out = bytearray()
    out += struct.pack("<4sHHHHHHIII", b"EDF1", size, ascent, descent, line_height, max_h, 0,
                       len(entries), entries_off, data_off)
    for (cp, off, bx, by, w, h, adv, rb) in entries:
        out += struct.pack("<IIhhBBBBH", cp, off + data_off if w and h else 0, bx, by, w, h, adv, rb, 0)
    for b in blobs:
        out += b
    return bytes(out), len(entries), max_h


def render_preview(size, data, out_path, text="番茄免费小说 灵根育孕源流出\nESP-Droid 兼容运行环境 ABC abc 123"):
    magic, fsize, ascent, descent, lh, max_h, _, count, eoff, doff = struct.unpack_from("<4sHHHHHHIII", data, 0)
    glyphs = {}
    for i in range(count):
        cp, off, bx, by, w, h, adv, rb, _ = struct.unpack_from("<IIhhBBBBH", data, eoff + i * 18)
        glyphs[cp] = (off, bx, by, w, h, adv, rb)
    lines = text.split("\n")
    img = Image.new("L", (440, 20 + len(lines) * lh), 255)
    dr = ImageDraw.Draw(img)
    y = 10
    for line in lines:
        x = 10
        for ch in line:
            g = glyphs.get(ord(ch))
            if not g:
                continue
            off, bx, by, w, h, adv, rb = g
            if w and h and off:
                for yy in range(h):
                    for xx in range(w):
                        b = data[off + yy * rb + (xx >> 1)]
                        a = (b & 0x0F) if (xx & 1) else (b >> 4)
                        if a:
                            px = x + bx + xx
                            py = y + by + yy
                            if 0 <= px < img.width and 0 <= py < img.height:
                                img.putpixel((px, py), 255 - a * 17)
            x += adv
        y += lh
    img.save(out_path)


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    book_chars = ""
    book_txt = os.path.join(OUT_DIR, "book_chars.txt")
    if os.path.exists(book_txt):
        with open(book_txt, "r", encoding="utf-8") as f:
            book_chars = f.read()
    chars = collect_charset(book_chars)
    print(f"charset: {len(chars)} chars")
    preview_dir = os.path.join(os.environ.get("TEMP", "."), "espdroid_previews")
    os.makedirs(preview_dir, exist_ok=True)
    for size in SIZES:
        data, count, max_h = build_font(size, chars)
        path = os.path.join(OUT_DIR, f"font{size}.bin")
        with open(path, "wb") as f:
            f.write(data)
        print(f"font{size}.bin: {len(data)/1024:.1f} KB, {count} glyphs, max_h={max_h}")
        render_preview(size, data, os.path.join(preview_dir, f"font{size}.png"))


if __name__ == "__main__":
    main()
