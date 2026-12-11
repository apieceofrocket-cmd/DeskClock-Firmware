#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
# Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
# this attribution must be kept unchanged in every copy and modified version.

"""Builds font/font.bin: pre-rendered anti-aliased glyphs for the clock's "font" flash partition.

Format "DCF2" (little-endian; all offsets from the start of the file)
  header      "DCF2", u16 font_count, u16 0, u32 total_size                               (12 bytes)
  font[i]     u16 size, u8 bpp, u8 line_h, u8 ascent, u8 descent, u8 enc, u8 max_w,
              u32 glyph_count, u16 range_count, u16 0,
              u32 ranges_off, u32 index_off, u32 data_off, u32 data_size, u32 dict_off, u32 widths_off
                                                                                           (40 bytes)
  ranges      range_count x { u16 first_cp, u16 count, u32 first_glyph }: runs of consecutive code
              points, so a glyph is found without a search
  index       glyph_count x { u24 ref, u8 w, u8 h, i8 x_off, i8 y_off (from line top), u8 advance }
  enc 0 (raw) data = bitmaps; ref = byte offset of the glyph's bitmap in data
  enc 1 (rows) data = u16 row ids, h per glyph; ref = index of the glyph's first row id.
              Korean syllables reuse the same jamo shapes, so most pixel rows repeat: each distinct
              row is stored once in the dictionary (dict_off), grouped by width; widths_off holds
              (max_w + 1) x { u16 first_id, u16 count, u32 offset in dict } and row id r of width w
              is at dict_off + offset + (r - first_id) * ceil(w * bpp / 8).
  bitmaps     w*h pixels, bpp bits each, row-major, first pixel in the high bits (rows are packed
              back to back; dictionary rows are padded to whole bytes)

Uses Noto Sans KR (SIL Open Font License, see fonts/LICENSE-OFL.txt).
"""
import os
import struct
import sys

from fontTools.ttLib import TTFont
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
REGULAR = os.path.join(HERE, "fonts", "NotoSansKR-Regular.otf")
BOLD = os.path.join(HERE, "fonts", "NotoSansKR-Bold.otf")
OUT = os.path.join(HERE, "..", "font", "font.bin")

TEXT_RANGES = [
    (0x0020, 0x007E), (0x00A0, 0x017F),           # ASCII, Latin-1, Latin Extended-A
    (0x2010, 0x2027), (0x2030, 0x203A),           # dashes, quotes, ellipsis
    (0x2190, 0x2193), (0x2605, 0x2606), (0x266A, 0x266B),
    (0x3000, 0x303F),                             # CJK punctuation
    (0x3040, 0x30FF),                             # hiragana, katakana
    (0x3131, 0x318E),                             # Hangul compatibility jamo
    (0xAC00, 0xD7A3),                             # all 11,172 Hangul syllables
    (0xFF01, 0xFF5E),                             # fullwidth forms
]
DIGITS = "0123456789:-+ADMPY"   # digits, "D-DAY", AM / PM

# (file, size, bpp, charset)  -- ids must match font ids in main/font.h
FONTS = [
    (REGULAR, 14, 2, "text"),     # FONT_SMALL
    (BOLD, 18, 2, "text"),        # FONT_TITLE
    (BOLD, 64, 4, DIGITS),        # FONT_TIME
    (BOLD, 22, 4, DIGITS),        # FONT_SEC
    (BOLD, 36, 4, DIGITS),        # FONT_MID: the time in half-width boxes
]


def codepoints(charset):
    if charset == "text":
        for a, b in TEXT_RANGES:
            yield from range(a, b + 1)
    else:
        yield from sorted(ord(c) for c in charset)


def render(font, ch, pad):
    asc, desc = font.getmetrics()
    size = font.size
    img = Image.new("L", (size * 3 + pad * 2, asc + desc + pad * 2), 0)
    ImageDraw.Draw(img).text((pad, pad), ch, font=font, fill=255, anchor="la")
    return img


def pack(pixels, bpp):
    out = bytearray()
    acc = nbits = 0
    maxv = (1 << bpp) - 1
    for v in pixels:
        q = (v * maxv + 127) // 255
        acc = (acc << bpp) | q
        nbits += bpp
        if nbits == 8:
            out.append(acc)
            acc = nbits = 0
    if nbits:
        out.append(acc << (8 - nbits))
    return bytes(out)


def build_font(path, size, bpp, charset):
    font = ImageFont.truetype(path, size)
    asc, desc = font.getmetrics()
    pad = size
    cmap = TTFont(path).getBestCmap()   # which characters the font really has
    glyphs = []
    bitmaps = bytearray()
    for cp in codepoints(charset):
        if cp not in cmap:
            continue   # the font has no such character: the clock shows "?" instead
        ch = chr(cp)
        img = render(font, ch, pad)
        adv = round(font.getlength(ch))
        box = img.getbbox()
        if box is None:                                # space-like
            glyphs.append((cp, len(bitmaps), 0, 0, 0, 0, adv))
            continue
        crop = img.crop(box)
        w, h = crop.size
        data = pack(crop.tobytes(), bpp)
        glyphs.append((cp, len(bitmaps), w, h, box[0] - pad, box[1] - pad, adv))
        bitmaps += data
    return dict(size=size, bpp=bpp, line_h=asc + desc, ascent=asc, descent=desc, charset=charset,
                glyphs=glyphs, bitmaps=bytes(bitmaps))


def unpack(data, n, bpp):
    mask = (1 << bpp) - 1
    px = []
    for byte in data:
        for shift in range(8 - bpp, -1, -bpp):
            px.append((byte >> shift) & mask)
    return px[:n]


def encode(f):
    """Lays out one font: ranges, index records and data, raw or with the row dictionary."""
    bpp, glyphs, bitmaps = f["bpp"], f["glyphs"], f["bitmaps"]
    ranges = []
    for k, g in enumerate(glyphs):
        if ranges and g[0] == ranges[-1][0] + ranges[-1][1] and ranges[-1][1] < 0xFFFF:
            ranges[-1][1] += 1
        else:
            ranges.append([g[0], 1, k])
    max_w = max(g[2] for g in glyphs)

    # rows of every glyph, and the distinct ones grouped by width
    glyph_rows = []
    distinct = {}
    for cp, boff, w, h, xo, yo, adv in glyphs:
        px = unpack(bitmaps[boff:boff + (w * h * bpp + 7) // 8], w * h, bpp)
        rows = [pack([v * 255 // ((1 << bpp) - 1) for v in px[r * w:(r + 1) * w]], bpp) for r in range(h)]
        glyph_rows.append(rows)
        for r in rows:
            distinct.setdefault(w, {}).setdefault(r, None)
    ids, widths, dict_bytes, next_id = {}, [], bytearray(), 0
    for w in range(max_w + 1):
        rows = list(distinct.get(w, {}))
        widths.append((next_id, len(rows), len(dict_bytes)))
        for r in rows:
            ids[(w, r)] = next_id
            next_id += 1
            dict_bytes += r
    refs_size = 2 * sum(g[3] for g in glyphs)
    # The digit fonts stay raw (drawn straight from flash every frame); only the big text fonts
    # are worth the dictionary.
    use_rows = (f.get("charset") == "text" and next_id <= 0xFFFF
                and refs_size + len(dict_bytes) + 8 * len(widths) < len(bitmaps))

    index = []
    data = bytearray()
    for (cp, boff, w, h, xo, yo, adv), rows in zip(glyphs, glyph_rows):
        if use_rows:
            ref = len(data) // 2
            for r in rows:
                data += struct.pack("<H", ids[(w, r)])
        else:
            ref = boff
        assert ref < 1 << 24 and w < 256 and h < 256 and -128 <= xo < 128 and -128 <= yo < 128
        index.append(struct.pack("<HBBBbbB", ref & 0xFFFF, ref >> 16, w, h, xo, yo, min(adv, 255)))
    if not use_rows:
        data = bytearray(bitmaps)
    return dict(enc=1 if use_rows else 0, max_w=max_w, ranges=ranges, index=b"".join(index), data=bytes(data),
                dict=bytes(dict_bytes) if use_rows else b"", widths=widths if use_rows else [])


def main():
    fonts = []
    for spec in FONTS:
        f = build_font(*spec)
        f.update(encode(f))
        print(f"size {f['size']:2d} bpp {f['bpp']}: {len(f['glyphs']):5d} glyphs, "
              f"{len(f['bitmaps']) / 1024:7.1f} KB bitmaps -> "
              f"{(len(f['index']) + len(f['data']) + len(f['dict'])) / 1024:7.1f} KB "
              f"({'row dictionary' if f['enc'] else 'raw'})")
        fonts.append(f)

    off = 12 + 40 * len(fonts)
    layout = []
    for f in fonts:
        lay = {}
        for part, size in (("ranges", 8 * len(f["ranges"])), ("widths", 8 * len(f["widths"])),
                           ("index", len(f["index"])), ("data", len(f["data"])), ("dict", len(f["dict"]))):
            lay[part] = off
            off = (off + size + 3) & ~3
        layout.append(lay)
    total = off

    out = bytearray(b"DCF2" + struct.pack("<HHI", len(fonts), 0, total))
    for f, lay in zip(fonts, layout):
        out += struct.pack("<HBBBBBBIHHIIIIII", f["size"], f["bpp"], f["line_h"], f["ascent"], f["descent"],
                           f["enc"], f["max_w"], len(f["glyphs"]), len(f["ranges"]), 0, lay["ranges"],
                           lay["index"], lay["data"], len(f["data"]), lay["dict"], lay["widths"])
    for f, lay in zip(fonts, layout):
        parts = (("ranges", b"".join(struct.pack("<HHI", *r) for r in f["ranges"])),
                 ("widths", b"".join(struct.pack("<HHI", *w) for w in f["widths"])),
                 ("index", f["index"]), ("data", f["data"]), ("dict", f["dict"]))
        for part, blob in parts:
            out += b"\0" * (lay[part] - len(out))
            out += blob
    out += b"\0" * (total - len(out))

    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    with open(OUT, "wb") as fh:
        fh.write(out)
    print(f"wrote {os.path.normpath(OUT)}: {len(out) / 1024:.1f} KB")
    if len(out) > 0x1B0000:
        sys.exit("font.bin is larger than the font partition (0x1B0000)")


if __name__ == "__main__":
    main()
