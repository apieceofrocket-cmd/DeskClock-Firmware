#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
# Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
# this attribution must be kept unchanged in every copy and modified version.

"""Draws the firmware's screen on the PC, using font/font.bin and the same layout and rendering
rules as main/ui.c (the face: face_sim.py, a copy of main/face.c). Handy for tweaking the design
without flashing.

  python preview_ui.py   # writes preview_*.png / .gif next to this script
"""
import os
import struct

import check_font

from PIL import Image

import face_sim

HERE = os.path.dirname(os.path.abspath(__file__))
FONT_BIN = os.path.join(HERE, "..", "font", "font.bin")
W = H = 240
FONT_SMALL, FONT_TITLE, FONT_TIME, FONT_SEC, FONT_MID = range(5)

BG, FG, DIM = (8, 10, 14), (235, 240, 245), (130, 140, 150)
ACCENT, TRACK = (0, 230, 200), (45, 52, 60)


class FontPack:
    """font/font.bin (DCF2), decoded the same way as main/font.c (tools/check_font.py)."""

    def __init__(self, path):
        self.d = open(path, "rb").read()
        assert self.d[:4] == b"DCF2", "font.bin is not a DCF2 pack: run tools/make_font.py"
        self.fonts = []
        for i in range(struct.unpack_from("<H", self.d, 4)[0]):
            size, bpp, lh = struct.unpack_from("<HBB", self.d, 12 + 40 * i)
            self.fonts.append({"bpp": bpp, "line_h": lh, "cache": {}})

    def _get(self, f, cp):
        cache = self.fonts[f]["cache"]
        if cp not in cache:
            cache[cp] = check_font.dcf2_glyph(self.d, f, cp)
        return cache[cp]

    def glyph(self, f, ch):
        return self._get(f, ord(ch)) or self._get(f, ord("?"))

    def width(self, f, s):
        return sum(g[4] for g in (self.glyph(f, c) for c in s) if g)


class Screen:
    def __init__(self, fp):
        self.fp = fp
        self.img = Image.new("RGB", (W, H), BG)
        self.px = self.img.load()

    def rect(self, x, y, w, h, c):
        for yy in range(max(0, y), min(H, y + h)):
            for xx in range(max(0, x), min(W, x + w)):
                self.px[xx, yy] = c

    def play(self, x, y, w, h, c):
        half = h - 1
        for r in range(h):
            d = abs(2 * r - half)
            self.rect(x, y + r, w * (half - d) // half, 1, c)

    def text(self, f, x, y, clip_w, s, c, scroll=0):
        font = self.fp.fonts[f]
        bpp, maxv = font["bpp"], (1 << font["bpp"]) - 1
        pen = x - scroll
        for ch in s:
            if pen >= x + clip_w:
                break
            g = self.fp.glyph(f, ch)
            if not g:
                continue
            w, h, gx, gy, adv, bits = g
            for row in range(h):
                for col in range(w):
                    sx, sy = pen + gx + col, y + gy + row
                    if not (x <= sx < x + clip_w and 0 <= sx < W and 0 <= sy < H):
                        continue
                    bit = (row * w + col) * bpp
                    v = (bits[bit >> 3] >> (8 - bpp - (bit & 7))) & maxv
                    if v:
                        a = v / maxv
                        bgc = self.px[sx, sy]
                        self.px[sx, sy] = tuple(int(c[i] * a + bgc[i] * (1 - a)) for i in range(3))
            pen += adv

def mmss(sec):
    s = max(0, int(sec))
    return f"{s // 60}:{s % 60:02d}"


# The clock's own texts: English by default, Korean when the app picks it (settings_t.korean).
# The preview draws Korean unless KOREAN is set to False (main() also writes an English sheet).
KOREAN = True


def tx(en, ko):
    return ko if KOREAN else en


def waiting():
    return tx("Waiting for Phone · PC", "Phone · PC 연결 대기 중")


# ---------------------------------------------------------------- the layout (main/ui.c)

INK_TOP = [3, 4, 27, 9, 15]
INK_H = [14, 17, 49, 17, 27]
W_NONE, W_FACE, W_CLOCK, W_MEDIA, W_WEATHER = range(5)
WX_NAME = ["맑음", "구름 조금", "흐림", "안개", "비", "눈", "뇌우"]
WX_NAME_EN = ["Clear", "Partly cloudy", "Cloudy", "Fog", "Rain", "Snow", "Thunder"]
SUN, MOON, CLOUD, DCLOUD, RAIN, BOLT = (255, 196, 40), (255, 236, 170), (205, 215, 228), (130, 142, 158), (70, 160, 255), (255, 220, 0)
WEEKDAY = ["일", "월", "화", "수", "목", "금", "토"]

W_ANALOG = 7
# settings.c defaults: the normal screen, and the music screen (while a track plays)
DEFAULT_CFG = dict(boxes=[(W_FACE, 0, 0, 240, 132), (W_CLOCK, 0, 132, 240, 108)],
                   music_boxes=[(W_FACE, 0, 0, 240, 132), (W_MEDIA, 0, 132, 240, 108)],
                   clock_24h=False, ampm_en=True, seconds=True)


def marquee(text_w, box_w, t):
    if text_w <= box_w:
        return 0
    over, speed, pause = text_w - box_w + 6, 30.0, 1.5
    run = over / speed
    x = t % (2 * pause + 2 * run)
    if x < pause:
        return 0
    if x < pause + run:
        return int((x - pause) * speed)
    if x < 2 * pause + run:
        return int(over)
    return int(over - (x - 2 * pause - run) * speed)


class Layout(Screen):
    """A port of ui.c build_frame (everything but the face). bx, bw: the widget's box."""
    bx, bw, t = 0, W, 1.0

    @property
    def br(self):
        return self.bx + self.bw

    def at(self, f, x, ink_y, clip_w, s, c, scroll=0):
        self.text(f, x, ink_y - INK_TOP[f], clip_w, s, c, scroll)

    def fit(self, f, x, ink_y, box, s, c):
        w = self.fp.width(f, s)
        if w <= box:
            self.at(f, x + (box - w) // 2, ink_y, w + 2, s, c)
        else:
            self.at(f, x, ink_y, box, s, c, marquee(w, box, self.t))

    def cen(self, f, ink_y, s, c):
        self.fit(f, self.bx + 4, ink_y, self.bw - 8, s, c)

    def circle(self, cx, cy, r, c):
        CX, CY, R = round(cx * 16), round(cy * 16), round(r * 16)
        for y in range(max(0, int(cy - r) - 1), min(H, int(cy - r) - 1 + int(2 * r) + 3)):
            for x in range(max(0, int(cx - r) - 1), min(W, int(cx - r) - 1 + int(2 * r) + 3)):
                n = sum((x * 16 + sx * 4 + 2 - CX) ** 2 + (y * 16 + sy * 4 + 2 - CY) ** 2 <= R * R
                        for sy in range(4) for sx in range(4))
                if n:
                    a = n / 16
                    b = self.px[x, y]
                    self.px[x, y] = tuple(int(c[i] * a + b[i] * (1 - a)) for i in range(3))

    def tri(self, *p, c):
        xs, ys = p[0::2], p[1::2]
        area = (p[2] - p[0]) * (p[5] - p[1]) - (p[3] - p[1]) * (p[4] - p[0])
        if not area:
            return
        for y in range(max(0, min(ys)), min(H, max(ys) + 1)):
            for x in range(max(0, min(xs)), min(W, max(xs) + 1)):
                ok = True
                for e in range(3):
                    ax, ay = 2 * p[2 * e], 2 * p[2 * e + 1]
                    bx, by = 2 * p[(2 * e + 2) % 6], 2 * p[(2 * e + 3) % 6]
                    cr = (bx - ax) * (2 * y + 1 - ay) - (by - ay) * (2 * x + 1 - ax)
                    ok = ok and (cr >= 0 if area > 0 else cr <= 0)
                if ok:
                    self.px[x, y] = c


def fmt_hm(st):
    """(hours and minutes, AM / PM text)"""
    tm, cfg = st["tm"], st["cfg"]
    if tm is None:
        return "--:--", ""
    h, m = tm
    if cfg["clock_24h"]:
        return f"{h:02d}:{m:02d}", ""
    return f"{h % 12 or 12}:{m:02d}", ("AM" if h < 12 else "PM") if cfg["ampm_en"] else ("오전" if h < 12 else "오후")


def w_clock(sc, st, y, h):
    fp, bx, bw = sc.fp, sc.bx, sc.bw
    hm, ampm = fmt_hm(st)
    sec = f"{st['sec']:02d}"
    date = st["date"] if st["tm"] else ""
    if date and fp.width(FONT_SMALL, date) > bw - 8:
        date = date.replace("목요일", "(목)").replace("Thursday, December", "Thu, Dec")   # format_date(): the short form
    secs = st["cfg"]["seconds"] and st["tm"]
    af = FONT_SEC if st["cfg"]["ampm_en"] else FONT_TITLE
    w_ap = fp.width(af, ampm) if ampm else 0
    w_sec = fp.width(FONT_SEC, sec) if secs else 0
    side, room = max(w_ap, w_sec), bw - 8
    if h >= 56:
        tf, w_hm = FONT_TIME, fp.width(FONT_TIME, hm)
        beside = w_hm + (8 + side if side else 0) <= room
        if not beside:
            tf, w_hm = FONT_MID, fp.width(FONT_MID, hm)
        if w_hm <= room:
            extra = not beside and side
            need = INK_H[tf] + (8 + INK_H[FONT_SEC] if extra else 0)
            has_date = date and h >= need + 10 + INK_H[0]
            if has_date:
                need += 10 + INK_H[0]
            status = h >= need + INK_H[0] + 8 + 4
            if status:
                need += INK_H[0] + 8
            iy = y + (h - need) // 2
            if status:
                s = st["status"]
                if s and not KOREAN and fp.width(FONT_SMALL, s) > bw - 8:   # connected_text(): the short form
                    s = s.replace(" connected", " linked")
                sc.cen(FONT_SMALL, iy, s or waiting(), ACCENT if s else DIM)
                iy += INK_H[0] + 8
            total = w_hm + (8 + side if beside and side else 0)
            x = bx + (bw - total) // 2
            sc.at(tf, x, iy, w_hm + 2, hm, FG)
            if beside and side:
                sx = x + w_hm + 8
                if w_ap:
                    sc.at(af, sx, iy + 1, w_ap + 4, ampm, ACCENT)
                if w_sec:
                    sc.at(FONT_SEC, sx, iy + INK_H[tf] - INK_H[3], w_sec + 4, sec, DIM if w_ap else ACCENT)
            iy += INK_H[tf]
            if extra:
                iy += 8
                we = w_ap + (8 if w_ap and w_sec else 0) + w_sec
                ex = bx + (bw - we) // 2
                if w_ap:
                    sc.at(af, ex, iy, w_ap + 2, ampm, ACCENT)
                if w_sec:
                    sc.at(FONT_SEC, ex + we - w_sec, iy, w_sec + 2, sec, DIM if w_ap else ACCENT)
                iy += INK_H[3]
            if has_date:
                sc.cen(FONT_SMALL, iy + 10, date, DIM)
            return
    iy = y + (h - INK_H[3]) // 2
    wh = fp.width(FONT_SEC, hm)
    d = date or ("" if st["status"] else waiting())
    wd = fp.width(FONT_SMALL, d)
    total = wh + (5 + w_ap if w_ap else 0)
    if wd and total + 12 + wd > bw - 16:
        wd = 0
    if wd:
        total += 12 + wd
    x = bx + (bw - total) // 2
    sc.at(FONT_SEC, x, iy, wh + 2, hm, FG)
    x += wh
    if w_ap:
        sc.at(af, x + 5, iy, w_ap + 2, ampm, ACCENT)
        x += 5 + w_ap
    if wd:
        sc.at(FONT_SMALL, x + 12, iy + INK_H[3] - INK_H[0], wd + 2, d, DIM)


def w_media(sc, st, y, h, small_clock):
    fp, m, t = sc.fp, st["media"], st["t"]
    bx, br, box = sc.bx, sc.br, sc.bw - 24
    if not m:
        sc.cen(FONT_SMALL, y + (h - INK_H[0]) // 2, tx("Nothing playing", "재생 중인 음악 없음"), DIM)
        return
    state_c = ACCENT if m["playing"] else DIM

    def icon(x, yy):
        if m["playing"]:
            sc.play(x, yy, 9, 11, state_c)
        else:
            sc.rect(x, yy, 3, 11, state_c)
            sc.rect(x + 6, yy, 3, 11, state_c)

    def bar(x, yy, w):
        sc.rect(x, yy, w, 4, TRACK)
        if m["dur"] > 0:
            sc.rect(x, yy, int(w * m["pos"] / m["dur"]), 4, ACCENT)

    if h >= 96:
        iy = y + (h - 94) // 2
        cx = br - 12
        if small_clock and st["tm"]:
            hm, _ = fmt_hm(st)
            w = fp.width(FONT_SEC, hm)
            cx -= w
            sc.at(FONT_SEC, cx, iy - 2, w + 2, hm, FG)
        icon(bx + 14, iy + 1)
        sc.at(FONT_SMALL, bx + 30, iy, cx - 8 - (bx + 30), m["app"], state_c)
        sc.at(FONT_TITLE, bx + 12, iy + 23, box, m["title"], FG, marquee(fp.width(FONT_TITLE, m["title"]), box, t))
        sc.at(FONT_SMALL, bx + 12, iy + 50, box, m["artist"], DIM, marquee(fp.width(FONT_SMALL, m["artist"]), box, t))
        ps, ds = mmss(m["pos"]), mmss(m["dur"]) if m["dur"] > 0 else "--:--"
        wp, wd = fp.width(FONT_SMALL, ps), fp.width(FONT_SMALL, ds)
        sc.at(FONT_SMALL, bx + 12, iy + 77, wp + 2, ps, FG)
        sc.at(FONT_SMALL, br - 12 - wd, iy + 77, wd + 2, ds, DIM)
        px = bx + 12 + wp + 8
        bar(px, iy + 83, br - 12 - wd - 8 - px)
        return
    if h >= 60:
        iy = y + (h - 52) // 2
        cw = 0
        if small_clock and st["tm"]:
            hm, _ = fmt_hm(st)
            cw = fp.width(FONT_SMALL, hm) + 8
            sc.at(FONT_SMALL, br - 12 - cw + 8, iy + 2, cw, hm, DIM)
        icon(bx + 12, iy + 3)
        tb = box - 16 - cw
        sc.at(FONT_TITLE, bx + 28, iy, tb, m["title"], FG, marquee(fp.width(FONT_TITLE, m["title"]), tb, t))
        sc.at(FONT_SMALL, bx + 12, iy + 26, box, m["artist"], DIM, marquee(fp.width(FONT_SMALL, m["artist"]), box, t))
        bar(bx + 12, iy + 48, box)
        return
    iy = y + (h - 24) // 2
    icon(bx + 12, iy + 1)
    sc.at(FONT_SMALL, bx + 28, iy, box - 16, m["title"], FG, marquee(fp.width(FONT_SMALL, m["title"]), box - 16, t))
    bar(bx + 12, iy + 20, box)


def cloud(sc, cx, cy, r, c):
    sc.circle(cx - 0.45 * r, cy + 0.15 * r, 0.5 * r, c)
    sc.circle(cx + 0.1 * r, cy - 0.15 * r, 0.65 * r, c)
    sc.circle(cx + 0.6 * r, cy + 0.2 * r, 0.45 * r, c)
    sc.rect(int(cx - 0.45 * r), int(cy + 0.15 * r), int(1.05 * r), int(0.5 * r), c)


def sun(sc, cx, cy, r):
    import math
    for i in range(8):
        a = i * math.pi / 4
        sc.circle(cx + math.cos(a) * r * 1.45, cy + math.sin(a) * r * 1.45, max(1.2, r * 0.16), SUN)
    sc.circle(cx, cy, r, SUN)


def moon(sc, cx, cy, r):
    sc.circle(cx, cy, r, MOON)
    sc.circle(cx + r * 0.5, cy - r * 0.35, r * 0.85, BG)


def wx_icon(sc, cx, cy, r, cond, night):
    if cond == 0:
        moon(sc, cx, cy, r * 0.8) if night else sun(sc, cx, cy, r * 0.62)
    elif cond == 1:
        moon(sc, cx - r * 0.3, cy - r * 0.3, r * 0.55) if night else sun(sc, cx - r * 0.3, cy - r * 0.3, r * 0.42)
        cloud(sc, cx + r * 0.1, cy + r * 0.25, r * 0.75, CLOUD)
    elif cond == 2:
        cloud(sc, cx - r * 0.3, cy - r * 0.2, r * 0.6, DCLOUD)
        cloud(sc, cx + r * 0.1, cy + r * 0.15, r * 0.8, CLOUD)
    elif cond == 3:
        cloud(sc, cx, cy - r * 0.25, r * 0.75, DCLOUD)
        for i in range(2):
            sc.rect(int(cx - r * 0.8), int(cy + r * (0.35 + 0.3 * i)), int(r * 1.6), 3, CLOUD)
    else:
        cloud(sc, cx, cy - r * 0.3, r * 0.8, DCLOUD if cond == 6 else CLOUD)
        if cond == 4:
            for i in (-1, 0, 1):
                x, y0 = int(cx + i * r * 0.45), int(cy + r * 0.35)
                sc.tri(x + 2, y0, x + 4, y0, x - 1, y0 + int(r * 0.5) + 2, c=RAIN)
        elif cond == 5:
            for i in (-1, 0, 1):
                sc.circle(cx + i * r * 0.45, cy + r * (0.5 + 0.15 * (i & 1)), max(1.5, r * 0.11), FG)
        else:
            x, y0, s_ = int(cx), int(cy + r * 0.15), int(r * 0.3) + 2
            sc.tri(x + s_ // 2, y0, x - s_ // 2, y0 + s_, x + 1, y0 + s_, c=BOLT)
            sc.tri(x - 1, y0 + s_ - 1, x + s_ // 2 + 1, y0 + s_ - 1, x - s_ // 3, y0 + 2 * s_ + 2, c=BOLT)


def deg(t10):
    return int((t10 + 5 if t10 >= 0 else t10 - 5) / 10)


def big_temp(sc, f, x, iy, t10, c):
    s = str(deg(t10))
    w = sc.fp.width(f, s)
    sc.at(f, x, iy, w + 2, s, c)
    rr, th = (5.5, 2.6) if f == FONT_TIME else (4.0, 2.0) if f == FONT_MID else (3.0, 1.5)
    sc.circle(x + w + rr + 3, iy + rr, rr, c)
    sc.circle(x + w + rr + 3, iy + rr, rr - th, BG)
    return w + int(2 * rr) + 5


def w_weather(sc, st, y, h):
    wx, fp, t = st["weather"], sc.fp, st["t"]
    bx, bw, br = sc.bx, sc.bw, sc.br
    if not wx:
        sc.cen(FONT_SMALL, y + (h - INK_H[0]) // 2, tx("Weather · needs the app", "날씨 · 앱이 연결되면 표시돼요") if bw >= 200 else tx("No weather", "날씨 없음"), DIM)
        return
    cond = (WX_NAME if KOREAN else WX_NAME_EN)[wx["cond"]]
    line2 = tx(f"H {deg(wx['hi'])}° · L {deg(wx['lo'])}°", f"최고 {deg(wx['hi'])}° · 최저 {deg(wx['lo'])}°")
    if h >= 96 and bw >= 200:
        r = min(32, h * 0.3)
        wx_icon(sc, bx + 60, y + h / 2, r, wx["cond"], wx["night"])
        x = bx + 112
        box, content = br - 8 - x, INK_H[0] + 8 + INK_H[2] + 10 + INK_H[0]
        iy = y + (h - content) // 2
        line = (wx["place"] + " · " if wx["place"] else "") + cond
        sc.at(FONT_SMALL, x, iy, box, line, DIM, marquee(fp.width(FONT_SMALL, line), box, t))
        iy += INK_H[0] + 8
        big_temp(sc, FONT_TIME, x, iy, wx["temp"], FG)
        iy += INK_H[2] + 10
        sc.at(FONT_SMALL, x, iy, box, line2, DIM)
        return
    if h >= 96:
        r = min(22, h * 0.16)
        content = int(2 * r) + 8 + INK_H[4] + 10 + INK_H[0]
        iy = y + (h - content) // 2
        wx_icon(sc, bx + bw / 2, iy + r, r, wx["cond"], wx["night"])
        iy += int(2 * r) + 8
        wt = fp.width(FONT_MID, str(deg(wx["temp"]))) + 13
        big_temp(sc, FONT_MID, bx + (bw - wt) // 2, iy, wx["temp"], FG)
        iy += INK_H[4] + 10
        line = f"{cond} {deg(wx['hi'])}°/{deg(wx['lo'])}°"
        if not KOREAN and fp.width(FONT_SMALL, line) > bw - 8:   # English, too wide: the icon says it
            line = f"{deg(wx['hi'])}°/{deg(wx['lo'])}°"
        sc.cen(FONT_SMALL, iy, line, DIM)
        return
    if h >= 56:
        r = min(22, h * 0.32)
        wx_icon(sc, bx + 12 + r, y + h / 2, r, wx["cond"], wx["night"])
        x = bx + 24 + int(2 * r)
        box, content = br - 8 - x, INK_H[3] + 9 + INK_H[0]
        iy = y + (h - content) // 2
        w = big_temp(sc, FONT_SEC, x, iy, wx["temp"], FG)
        sc.at(FONT_SMALL, x + w + 8, iy + INK_H[3] - INK_H[0], box - w - 8, cond, FG)
        iy += INK_H[3] + 9
        line = line2 + (" · " + wx["place"] if wx["place"] else "")
        sc.at(FONT_SMALL, x, iy, box, line, DIM, marquee(fp.width(FONT_SMALL, line), box, t))
        return
    r = min(13, h * 0.32)
    iy = y + (h - INK_H[3]) // 2
    line = f"{cond} · {deg(wx['hi'])}°/{deg(wx['lo'])}°"
    total = int(2 * r) + 10 + fp.width(FONT_SEC, str(deg(wx["temp"]))) + 12
    wl = fp.width(FONT_SMALL, line)
    show = total + 8 + wl <= bw - 16
    if show:
        total += 8 + wl
    x = bx + (bw - total) // 2
    wx_icon(sc, x + r, y + h / 2, r, wx["cond"], wx["night"])
    x += int(2 * r) + 10
    x += big_temp(sc, FONT_SEC, x, iy, wx["temp"], FG) + 8
    if show:
        sc.at(FONT_SMALL, x, iy + INK_H[3] - INK_H[0], wl + 2, line, DIM)


def draw_layout(fp, cfg=None, media=None, weather=None, status="", tm=(14, 37), t=1.0):
    """The screen without the face: the music screen when there is a track, else the normal one.
    Returns (image, face box (x, y, w, h) or None). Widgets this port does not draw (lyrics,
    notify, ...) show their name."""
    cfg = dict(DEFAULT_CFG, **(cfg or {}))
    if status == "":
        status = tx("iPhone connected", "iPhone 연결됨")
    st = dict(cfg=cfg, media=media, weather=weather, status=status, tm=tm, sec=5, t=t,
              date=tx("Thursday, December 10", "12월 10일 목요일"))
    sc = Layout(fp)
    sc.t = t
    boxes = cfg["music_boxes"] if media is not None else cfg["boxes"]
    clock_shown = any(b[0] in (W_CLOCK, W_ANALOG) for b in boxes)
    face = None
    for wd, x, y, w, h in boxes:
        if y > 0:
            sc.rect(x + 12, y, w - 24, 1, TRACK)
        if x > 0:
            sc.rect(x, y + 10, 1, h - 20, TRACK)
        x, y, w, h = x + (x > 0), y + (y > 0), w - (x > 0), h - (y > 0)
        sc.bx, sc.bw = x, w
        if wd == W_FACE:
            face = (x, y, w, h)
        elif wd == W_CLOCK:
            w_clock(sc, st, y, h)
        elif wd == W_MEDIA:
            w_media(sc, st, y, h, not clock_shown)
        elif wd == W_WEATHER:
            w_weather(sc, st, y, h)
        else:
            sc.cen(FONT_SMALL, y + (h - INK_H[0]) // 2, f"(widget {wd})", DIM)
    return sc.img, face


def draw_face(base, face, t, hour=12, music=None, box=(0, 0, 240, 132)):
    """A copy of base with the face drawn in its box."""
    img = base.copy()
    if box is None:
        return img
    px = img.load()
    face.place(*box)
    face.step(t, hour, music)
    x0, y0, w, h = box
    buf = {(x, y): face_sim.rgb565(*px[x, y]) for y in range(y0, y0 + h) for x in range(x0, x0 + w)}
    face.render(buf)
    for (x, y), c in buf.items():
        px[x, y] = face_sim.from565(c)
    return img


def panel(fp, kind, **kw):
    """Default layout: the clock (kind "clock") or a track (kind "media") in the lower row."""
    if kind == "clock":
        img, _ = draw_layout(fp, status=kw.get("status"))
    else:
        m = dict(playing=kw["playing"], app=kw["app"], title=kw["title"], artist=kw["artist"],
                 pos=kw["pos"], dur=kw["dur"])
        img, _ = draw_layout(fp, media=m)
    return img


def save(img, name, scale=3):
    out = os.path.join(HERE, name)
    img.resize((W * scale, H * scale), Image.NEAREST).save(out)
    print("wrote", out)


def sheet(stills, names, out_name, cols=5):
    sh = Image.new("RGB", (W * cols, H * ((len(names) + cols - 1) // cols)), BG)
    for i, n in enumerate(names):
        if n in stills:
            sh.paste(stills[n], ((i % cols) * W, (i // cols) * H))
    out = os.path.join(HERE, out_name)
    sh.save(out)
    print("wrote", out)


def gif(frames, name, fps):
    out = os.path.join(HERE, name)
    frames[0].save(out, save_all=True, append_images=frames[1:], duration=int(1000 / fps), loop=0)
    print("wrote", out, len(frames), "frames")


FPS = 15


def idle_tour(fp):
    """Every idle expression for 2.4 s: a GIF and a sheet of stills."""
    base = panel(fp, "clock", status="iPhone 연결됨")
    tour = [(n, 2.4) for n in face_sim.IDLE_NAMES[1:]] + [("neutral", 3.0)]
    face = face_sim.Face(0.0, seed=3, script=tour)
    face.t_end = 1.5
    stills, frames, t = {}, [], 0.0
    total = 1.5 + sum(d for _, d in tour)
    while t < total:
        img = draw_face(base, face, t)
        name = face_sim.NAMES[face.cur]
        if face.t_end - t < 1.0 and not face.blinking and name not in stills:
            stills[name] = img
        frames.append(img.resize((W * 2, H * 2), Image.NEAREST))
        t += 1.0 / FPS
    gif(frames, "preview_faces.gif", FPS)
    sheet(stills, face_sim.IDLE_NAMES, "preview_faces.png")


DEMO = {   # style: (app, title, artist) -- made-up tracks, only to label the demo
    "pop": ("Music", "POP 데모", "118 BPM"), "rock": ("Music", "ROCK 데모", "140 BPM"),
    "hiphop": ("Music", "HIP-HOP 데모", "92 BPM"), "edm": ("Music", "EDM 데모", "126 BPM"),
    "ballad": ("Music", "BALLAD 데모", "72 BPM"), "jazz": ("Music", "JAZZ 데모", "112 BPM"),
    "classical": ("Music", "CLASSICAL 데모", "66 BPM"), "groove": ("Music", "장르 모름", "100 BPM"),
    "video": ("Video", "영상 데모", "동영상"),
}


def dance_tour(fp):
    """A track starts (cheer), then every style of music for 4 s."""
    face = face_sim.Face(0.0, seed=7)
    stills, frames = {}, []
    t, seq = 0.0, 0
    for k, style in enumerate(face_sim.STYLE_NAMES):
        app, title, artist = DEMO[style]
        base = panel(fp, "media", playing=True, app=app, title=title, artist=artist, pos=42 + k, dur=215)
        bpm = face_sim.DEFAULT_BPM[k]
        if k == 0:
            seq = 1
        start, length = t, (face_sim.CHEER_S + 4.0 if k == 0 else 4.0)
        while t < start + length:
            music = dict(playing=True, style=k, beat=(t - start) * bpm / 60, seq=seq)
            img = draw_face(base, face, t, music=music)
            name = face_sim.NAMES[face.cur]
            if face.cur == face_sim.E_CHEER and t - start > 0.5 and "cheer" not in stills:
                stills["cheer"] = img
            if name not in stills and t - start > length - 1.3 and not face.blinking:
                stills[name] = img
            frames.append(img.resize((W * 2, H * 2), Image.NEAREST))
            t += 1.0 / FPS
    gif(frames, "preview_dances.gif", FPS)
    sheet(stills, ["cheer"] + [face_sim.NAMES[i] for i in face_sim.DANCE], "preview_dances.png", cols=3)


WX = dict(temp=231, hi=262, lo=174, cond=1, night=False, place="서울 마포구")
TRACK_DEMO = dict(playing=True, app="Music", title="새벽 산책 (Acoustic ver.)", artist="데모 아티스트", pos=84, dur=253)


def layouts(fp, out="preview_layouts.png"):
    """Layouts the app can set (its presets), as one sheet (with a track: the music screen)."""
    demos = [
        ("기본", [(W_FACE, 0, 0, 240, 132), (W_CLOCK, 0, 132, 240, 108)], None, None),
        ("얼굴+시계+날씨", [(W_FACE, 0, 0, 240, 112), (W_CLOCK, 0, 112, 240, 72), (W_WEATHER, 0, 184, 240, 56)], None, WX),
        ("얼굴 | 시계·날씨 나란히", [(W_FACE, 0, 0, 240, 132), (W_CLOCK, 0, 132, 120, 108), (W_WEATHER, 120, 132, 120, 108)], None, WX),
        ("시계+날씨", [(W_CLOCK, 0, 0, 240, 132), (W_WEATHER, 0, 132, 240, 108)], None, dict(WX, cond=4)),
        ("얼굴 왼쪽 + 시계 오른쪽", [(W_FACE, 0, 0, 132, 240), (W_CLOCK, 132, 0, 108, 120), (W_WEATHER, 132, 120, 108, 120)], None, dict(WX, cond=0, night=True)),
        ("날씨+음악+시계", [(W_WEATHER, 0, 0, 240, 64), (W_MEDIA, 0, 64, 240, 112), (W_CLOCK, 0, 176, 240, 64)], TRACK_DEMO, dict(WX, cond=5, temp=-32)),
        ("얼굴 크게", [(W_FACE, 0, 0, 240, 188), (W_CLOCK, 0, 188, 240, 52)], None, None),
        ("음악 화면 (기본)", [(W_FACE, 0, 0, 240, 132), (W_MEDIA, 0, 132, 240, 108)], TRACK_DEMO, None),
        ("24시간 반쪽 시계", [(W_FACE, 0, 0, 240, 132), (W_CLOCK, 0, 132, 120, 108), (W_WEATHER, 120, 132, 120, 108)], None, dict(WX, cond=2)),
    ]
    stills, names = {}, []
    for name, boxes, media, wx in demos:
        cfg = dict(boxes=boxes, music_boxes=boxes, clock_24h=name.startswith("24"))
        img, box = draw_layout(fp, cfg=cfg, media=media, weather=wx)
        img = draw_face(img, face_sim.Face(0.0, seed=5), 1.0, box=box)
        stills[name] = img
        names.append(name)
    sheet(stills, names, out, cols=3)


def main():
    fp = FontPack(FONT_BIN)
    still = lambda base, seed=5: draw_face(base, face_sim.Face(0.0, seed=seed), 1.0)
    save(still(panel(fp, "clock")), "preview_waiting.png")
    save(still(panel(fp, "clock", status="iPhone · PC 연결됨")), "preview_connected.png")
    save(still(panel(fp, "media", playing=True, app="Music", title="새벽 산책 (Acoustic ver.)",
                     artist="데모 아티스트", pos=84, dur=253)), "preview_playing.png")
    save(still(panel(fp, "media", playing=False, app="Music", title="Paused Track - a long title that scrolls",
                     artist="Demo Artist", pos=131, dur=200)), "preview_paused.png")
    layouts(fp)
    global KOREAN
    KOREAN = False   # the same sheet with the clock's English texts (the default)
    layouts(fp, "preview_layouts_en.png")
    KOREAN = True
    idle_tour(fp)
    dance_tour(fp)


if __name__ == "__main__":
    main()
