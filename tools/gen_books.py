#!/usr/bin/env python3
"""Pack public-domain Chinese classics (from hunterhug/china-literary) into books.bin."""
import html
import os
import re
import struct
import sys

SRC_ROOT = os.path.join(os.environ.get("TEMP", "."), "esp-refs", "china-literary")
OUT_DIR = os.path.join(os.path.dirname(__file__), "..", "components", "espdroid", "assets")

BOOKS = [
    # (dir, folder, title, author, category, intro, colors, chapter_limit)
    ("西游记", "原文版西游记", "西游记", "吴承恩", "古典·神魔",
     "师徒四人西天取经，历经九九八十一难。", (0xFF7A45, 0xD93B1F), 20),
    ("三国演义", "原文版三国演义", "三国演义", "罗贯中", "古典·历史",
     "东汉末年群雄逐鹿，三分天下。", (0x3D7EFF, 0x1E4FBF), 16),
    ("红楼梦", "原文版红楼梦", "红楼梦", "曹雪芹", "古典·世情",
     "金陵四大家族兴衰，宝黛爱情悲剧。", (0xE85D8A, 0xA82E58), 16),
    ("水浒传", "原文版水浒传", "水浒传", "施耐庵", "古典·侠义",
     "一百零八将聚义梁山泊。", (0x8A6B4F, 0x5A3E2B), 14),
]

CN_DIGITS = {"零": 0, "一": 1, "二": 2, "两": 2, "三": 3, "四": 4, "五": 5,
             "六": 6, "七": 7, "八": 8, "九": 9}


def cn_num(s):
    if not s:
        return 0
    total = 0
    section = 0
    num = 0
    for ch in s:
        if ch in CN_DIGITS:
            num = CN_DIGITS[ch]
        elif ch == "十":
            section += (num or 1) * 10
            num = 0
        elif ch == "百":
            section += (num or 1) * 100
            num = 0
        elif ch == "千":
            section += (num or 1) * 1000
            num = 0
    return total + section + num


def extract_chapter(path):
    with open(path, "r", encoding="utf-8", errors="ignore") as f:
        c = f.read()
    i = c.find("<h1>")
    if i < 0:
        return None, None
    j = c.find("</h1>", i)
    title = re.sub(r"<[^>]+>", "", c[i + 4:j])
    title = html.unescape(title).replace(" 原文", "").strip()
    body = c[j + 5:]
    end = body.find("<footer")
    if end > 0:
        body = body[:end]
    paragraphs = []
    for m in re.finditer(r"<p[^>]*>(.*?)</p>", body, flags=re.S):
        t = re.sub(r"<[^>]+>", "", m.group(1))
        t = html.unescape(t).strip()
        t = re.sub(r"\s*\n\s*", "", t)
        if t and "下一节" not in t and "上一节" not in t and "目录" not in t[:12]:
            paragraphs.append(t)
    text = "\n".join(paragraphs)
    return title, text


def main():
    os.makedirs(OUT_DIR, exist_ok=True)
    books_data = []
    all_chars = set()
    for (bdir, folder, title, author, category, intro, colors, limit) in BOOKS:
        root = os.path.join(SRC_ROOT, bdir, folder)
        if not os.path.isdir(root):
            print("missing", root)
            continue
        chapters = []
        for fn in os.listdir(root):
            if not fn.endswith(".html"):
                continue
            m = re.match(r"^第([零一二两三四五六七八九十百千]+)回", fn)
            if not m:
                continue
            num = cn_num(m.group(1))
            chapters.append((num, os.path.join(root, fn)))
        chapters.sort(key=lambda x: x[0])
        picked = []
        for num, path in chapters[:limit]:
            t, text = extract_chapter(path)
            if not t or not text:
                continue
            picked.append((t, text))
            all_chars.update(text)
        total = sum(len(t.encode()) + 8 for _, t in picked) + sum(len(x.encode()) + 8 for _, x in picked)
        print(f"{bdir}: {len(picked)} chapters, {total/1024:.0f} KB, {len(chapters)} available")
        books_data.append(dict(id=len(books_data) + 1, title=title, author=author,
                               category=category, intro=intro, colors=colors, chapters=picked))

    with open(os.path.join(OUT_DIR, "book_chars.txt"), "w", encoding="utf-8") as f:
        f.write("".join(sorted(all_chars)))

    def pack_str(s):
        b = s.encode("utf-8")
        return struct.pack("<I", len(b)) + b

    body = bytearray()
    header = bytearray(struct.pack("<4sI", b"EDBK", len(books_data)))
    offsets = []
    base = 8 + 4 * len(books_data)
    for b in books_data:
        offsets.append(base + len(body))
        rec = bytearray()
        rec += struct.pack("<IIII", b["id"], b["colors"][0], b["colors"][1], len(b["chapters"]))
        rec += pack_str(b["title"]) + pack_str(b["author"]) + pack_str(b["category"]) + pack_str(b["intro"])
        for (ct, cx) in b["chapters"]:
            rec += pack_str(ct) + pack_str(cx)
        body += rec
    for o in offsets:
        header += struct.pack("<I", o)
    out = bytes(header) + bytes(body)
    path = os.path.join(OUT_DIR, "books.bin")
    with open(path, "wb") as f:
        f.write(out)
    print(f"books.bin: {len(out)/1024:.0f} KB, {len(books_data)} books")


if __name__ == "__main__":
    main()
