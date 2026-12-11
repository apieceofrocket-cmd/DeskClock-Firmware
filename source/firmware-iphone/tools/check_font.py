#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
# Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
# this attribution must be kept unchanged in every copy and modified version.

"""Checks a DCF2 font pack (font/font.bin) against a DCF1 pack: every glyph must decode to the
same metrics and pixels. Decodes the way main/font.c does.
  python tools/check_font.py old_dcf1.bin [font/font.bin]"""
import os
import struct
import sys


def dcf1_glyphs(b):
    n = struct.unpack_from("<H", b, 4)[0]
    fonts = []
    for i in range(n):
        size, bpp, lh, asc, desc, _, cnt, io, bo, bs = struct.unpack_from("<HBBBBHIIII", b, 8 + 24 * i)
        g = {}
        for k in range(cnt):
            cp, off, w, h, x, y, adv = struct.unpack_from("<IIBBbbB3x", b, io + 16 * k)
            g[cp] = (w, h, x, y, adv, b[bo + off:bo + off + (w * h * bpp + 7) // 8])
        fonts.append((bpp, lh, g))
    return fonts


def dcf2_glyph(b, i, cp):
    """Mirror of font.c: find the range, read the record, decode raw or dictionary rows."""
    (size, bpp, lh, asc, desc, enc, max_w, cnt, nr, _, ro, io, do, ds, dico, wo) = \
        struct.unpack_from("<HBBBBBBIHHIIIIII", b, 12 + 40 * i)
    gi = None
    for k in range(nr):
        first, count, glyph = struct.unpack_from("<HHI", b, ro + 8 * k)
        if first <= cp < first + count:
            gi = glyph + cp - first
            break
    if gi is None:
        return None
    lo, hi, w, h, x, y, adv = struct.unpack_from("<HBBBbbB", b, io + 8 * gi)
    ref = lo | hi << 16
    n = (w * h * bpp + 7) // 8
    if enc == 0:
        return (w, h, x, y, adv, b[do + ref:do + ref + n])
    rb = (w * bpp + 7) // 8
    first_id, count, doff = struct.unpack_from("<HHI", b, wo + 8 * w)
    out = bytearray(n)
    bit = 0
    for r in range(h):
        rid = struct.unpack_from("<H", b, do + 2 * (ref + r))[0]
        assert first_id <= rid < first_id + count
        row = b[dico + doff + (rid - first_id) * rb:][:rb]
        for k in range(w * bpp):
            if row[k >> 3] & (0x80 >> (k & 7)):
                out[bit >> 3] |= 0x80 >> (bit & 7)
            bit += 1
    return (w, h, x, y, adv, bytes(out))


def main():
    old = open(sys.argv[1], "rb").read()
    new = open(sys.argv[2] if len(sys.argv) > 2 else os.path.join(os.path.dirname(__file__), "..", "font", "font.bin"), "rb").read()
    assert old[:4] == b"DCF1" and new[:4] == b"DCF2"
    bad = 0
    for i, (bpp, lh, glyphs) in enumerate(dcf1_glyphs(old)):
        assert struct.unpack_from("<HBB", new, 12 + 40 * i)[1:] == (bpp, lh)
        for cp, want in glyphs.items():
            got = dcf2_glyph(new, i, cp)
            if got != want:
                bad += 1
                if bad < 5:
                    print(f"font {i} U+{cp:04X}: differs")
        print(f"font {i}: {len(glyphs)} glyphs checked")
    print("all glyphs identical" if not bad else f"{bad} glyphs differ")
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
