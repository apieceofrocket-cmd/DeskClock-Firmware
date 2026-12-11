# SPDX-License-Identifier: GPL-3.0-only
# DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
# Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
# this attribution must be kept unchanged in every copy and modified version.

"""The show of upbeat music (mirrors ui.c beat_effects / bg_effect and face.c special moves):
background effects that change every 4 bars, and the face's special moves on each drop.
Writes preview_show.gif."""
import math
import os

from PIL import Image, ImageDraw, ImageFont

import beatfx as B
import face_sim
from preview_ui import draw_face

HERE = os.path.dirname(os.path.abspath(__file__))
W, FH, H = 240, 150, 196
BG = (8, 10, 14)
FONT = ImageFont.truetype("C:/Windows/Fonts/malgunbd.ttf", 15)
NOTE = ImageFont.truetype("C:/Windows/Fonts/seguisym.ttf", 20)
PAL = {0: [(255, 120, 200), (255, 220, 90), (120, 240, 200), (130, 190, 255)],
       1: [(190, 120, 255), (255, 170, 40), (255, 240, 150), (120, 160, 255)],
       2: [(150, 255, 90), (90, 220, 255), (230, 255, 120), (120, 255, 200)]}
EDM = [(0, 230, 255), (255, 80, 220), (255, 230, 0), (80, 255, 120)]
BG_NAMES = ["링", "불꽃", "색종이", "빛살", "네모 물결", "별 반짝", "조명", "막대", "음표", "하트", "테두리"]
SP_NAMES = {1: "점프 → 띠용", 2: "줌인 → 줌아웃", 3: "통통 튀기", 4: "슝 → 반대편 등장", 5: "부들부들 → 쾅"}


def rnd(i):
    i = (i * 2654435761) & 0xFFFFFFFF
    i ^= i >> 15
    i = (i * 2246822519) & 0xFFFFFFFF
    i ^= i >> 13
    return (i & 0xFFFF) / 65536.0


def col(st, i):
    return EDM[i & 3] if st == 3 else PAL[st][i & 3]


def fade(c, a):
    a = min(1.0, max(0.0, a))
    return tuple(int(BG[k] + (c[k] - BG[k]) * a) for k in range(3))


def bh(p, k):
    return p / 0.06 if p < 0.06 else math.exp(-k * (p - 0.06))


def circle(d, x, y, r, c):
    d.ellipse((x - r, y - r, x + r, y + r), fill=c)


def bg_effect(d, kind, st, beat, cx, cy, reach, top, bottom):
    n = math.floor(beat)
    p = beat - n
    pulse = bh(p, 5)
    c0, c1 = col(st, n), col(st, n + 1)
    if kind == B.BG_RINGS:
        if st == 2 and not n & 1:
            return
        r = 30 + reach * (1 - (1 - p) ** 2)
        d.ellipse((cx - r, cy - r, cx + r, cy + r), outline=fade(c0, (1 - p) ** 2 * 0.65), width=3)
    elif kind == B.BG_SPARKS:
        every = 2 if st == 1 else 4
        q = math.fmod(beat, every)
        if q >= 1.5:
            return
        u = q / 1.5
        out = 1 - (1 - u) ** 2
        burst = n // every
        for i in range(10):
            ang = (i + rnd(burst * 13 + i) * 0.6) * 6.2832 / 10
            dist = 34 + (reach + 10) * out * (0.7 + 0.3 * rnd(burst * 7 + i))
            circle(d, cx + math.cos(ang) * dist, cy + math.sin(ang) * dist * 0.8, 3.2 - 2.4 * u, fade(col(st, i), 1 - u))
    elif kind == B.BG_CONFETTI:
        span = bottom - top + 20
        for i in range(14):
            sp = 9 + 7 * rnd(i * 3 + 1)
            y = top - 10 + math.fmod((beat + 0.3 * pulse) * sp + rnd(i * 3 + 2) * span, span)
            x = rnd(i * 3 + 3) * W + 6 * math.sin(beat * 1.3 + i)
            w, h = (5, 3) if (n + i) & 1 else (3, 5)
            d.rectangle((x, y, x + w - 1, y + h - 1), fill=fade(col(st, i), 0.75))
    elif kind == B.BG_RAYS:
        for i in range(10):
            a = i * 6.2832 / 10 + beat * 0.25
            r0, r1 = 44, 44 + reach * (0.35 + 0.35 * pulse)
            d.line((cx + math.cos(a) * r0, cy + math.sin(a) * r0 * 0.85, cx + math.cos(a) * r1, cy + math.sin(a) * r1 * 0.85),
                   fill=fade(c0 if i & 1 else c1, 0.25 + 0.35 * pulse), width=2)
    elif kind == B.BG_SQUARES:
        r = 30 + reach * (1 - (1 - p) ** 2)
        rot = 0.785 if n & 1 else 0
        pts = [(cx + math.cos(rot + 0.785 + k * 1.5708) * r, cy + math.sin(rot + 0.785 + k * 1.5708) * r) for k in range(4)]
        d.line(pts + [pts[0]], fill=fade(c0, (1 - p) ** 2 * 0.7), width=3)
    elif kind == B.BG_STARS:
        for i in range(3):
            x = 16 + rnd(n * 11 + i) * (W - 32)
            y = top + 10 + rnd(n * 17 + i) * (bottom - top - 20)
            s = 2 + 6 * (1 - (1 - p) ** 2)
            c = fade(col(st, i + n), 1 - p)
            d.line((x - s, y, x + s, y), fill=c, width=2)
            d.line((x, y - s, x, y + s), fill=c, width=2)
    elif kind == B.BG_BEAMS:
        side = 1.0 if n & 1 else -1.0
        u = min(1, p / 0.3)
        e = u * u * (3 - 2 * u)
        sw = side * (2 * e - 1)
        for k in range(2):
            bx = W - 4 if k else 4
            tip = cx + (1 if k else -1) * 30 + sw * 55
            d.polygon([(bx, bottom), (tip - 22, top), (tip + 22, top)], fill=fade(c0 if k else c1, 0.16 + 0.1 * pulse))
    elif kind == B.BG_EQ:
        for i in range(12):
            h = 4 + 20 * (0.3 + 0.7 * rnd(n * 31 + i)) * pulse
            d.rectangle((8 + i * 19, bottom - h, 8 + i * 19 + 11, bottom), fill=fade(col(st, i // 3), 0.55))
    elif kind == B.BG_NOTES:
        for i in range(4):
            u = math.fmod(beat / 4 + i * 0.25, 1.0)
            x = (W - 30 if i & 1 else 12) + 6 * math.sin(u * 6.2832 + i)
            y = cy + reach * 0.45 - u * reach * 0.9 - 10
            d.text((x, y), "♫" if i & 2 else "♪", fill=fade(col(st, i), math.sin(math.pi * u) * 0.8), font=NOTE)
    elif kind == B.BG_HEARTS:
        for i in range(4):
            u = math.fmod(beat / 6 + i * 0.25, 1.0)
            x = (W - 24 if i & 1 else 22) + 8 * math.sin(u * 9 + i)
            y = bottom - 8 - u * (bottom - top - 10)
            s = 4 * (1 + 0.35 * pulse)
            c = fade(col(st, 0), math.sin(math.pi * u) * 0.75)
            circle(d, x - s * 0.5, y, s * 0.55, c)
            circle(d, x + s * 0.5, y, s * 0.55, c)
            d.polygon([(x - s * 1.05, y + s * 0.15), (x + s * 1.05, y + s * 0.15), (x, y + s * 1.3)], fill=c)
    elif kind == B.BG_FRAME:
        f = fade(c0, bh(p, 5))
        d.rectangle((0, 0, W - 1, 2), fill=f)
        d.rectangle((0, FH - 3, W - 1, FH - 1), fill=f)
        d.rectangle((0, 0, 2, FH - 1), fill=f)
        d.rectangle((W - 3, 0, W - 1, FH - 1), fill=f)


def show(img, st, beat, seq):
    d = ImageDraw.Draw(img)
    cx, cy, reach, top, bottom = 120, FH / 2, 120, 0, FH
    kinds = B.fx_backgrounds(beat, seq, st)
    for k in kinds:
        bg_effect(d, k, st, beat, cx, cy, reach, top, bottom)
    sp, u = B.fx_special(beat, seq, st)
    v = u - B.FX_LEAD
    if sp == B.SP_LAUNCH and u > 0.6 and v < -0.2:
        for i in range(6):
            x = 30 + i * 36 + 8 * rnd(i)
            y = bottom - math.fmod(u * 260 + i * 47, bottom - top + 30)
            d.line((x, y, x, y + 18), fill=fade(col(st, i), 0.45), width=2)
    if sp == B.SP_PEEK and u > 0.5 and v < 0:
        for i in range(5):
            y = top + 14 + i * (bottom - top - 28) / 4
            x = math.fmod(u * 400 + i * 61, W + 60) - 30
            d.line((W - x, y, W - x + 26, y), fill=fade(col(st, i), 0.4), width=2)
    if sp and 0 <= v < 1:
        e = 1 - (1 - v) ** 2
        r = 40 + reach * 1.2 * e
        d.ellipse((cx - r, cy - r, cx + r, cy + r), outline=fade(col(st, 0), (1 - v) * 0.8), width=5)
        if sp == B.SP_LAUNCH:
            for i in range(6):
                side, k = (1 if i & 1 else -1), (i >> 1) + 1
                circle(d, cx + side * (30 + 26 * k * e), cy + 44 - 6 * e * k, 3 + 3 * (1 - v), fade(col(st, 2), (1 - v) * 0.7))
    return kinds, sp


TILES = [("팝", 0, 1, 10.0), ("록", 1, 2, 10.0), ("EDM", 3, 1, 10.0), ("힙합", 2, 1, 18.0)]


def main():
    faces = []
    for i in range(len(TILES)):
        f = face_sim.Face(0.0, seed=11 + i)
        f.seq, f.cheer_t0 = TILES[i][2], -100.0
        faces.append(f)
    fps, secs = 12, 13.0
    frames = []
    for k in range(int(fps * secs)):
        t = 1.0 + k / fps
        sheet = Image.new("RGB", (2 * (W + 6), 2 * (H + 6)), (24, 26, 32))
        for i, (label, st, seq, b0) in enumerate(TILES):
            bpm = face_sim.DEFAULT_BPM[st]
            beat = b0 + (t - 1.0) * bpm / 60
            base = Image.new("RGB", (W, FH), BG)
            kinds, sp = show(base, st, beat, seq)
            img = draw_face(base, faces[i], t, music=dict(playing=True, style=st, beat=beat, seq=seq, bpm=bpm),
                            rows=(0, FH))
            tile = Image.new("RGB", (W, H), BG)
            tile.paste(img, (0, 0))
            dd = ImageDraw.Draw(tile)
            dd.text((8, FH + 4), f"{label} · 배경: " + ", ".join(BG_NAMES[x] for x in kinds), fill=(235, 235, 235), font=FONT)
            dd.text((8, FH + 24), ("특별 동작: " + SP_NAMES[sp]) if sp else f"{bpm} BPM",
                    fill=(255, 210, 120) if sp else (140, 140, 150), font=FONT)
            on = bh(beat - math.floor(beat), 6)
            dd.ellipse((W - 22, FH + 8, W - 10, FH + 20), fill=fade((255, 255, 255), 0.25 + 0.75 * on))
            sheet.paste(tile, ((i % 2) * (W + 6), (i // 2) * (H + 6)))
        frames.append(sheet.convert("P", palette=Image.ADAPTIVE, colors=200))
    out = os.path.join(HERE, "preview_show.gif")
    frames[0].save(out, save_all=True, append_images=frames[1:], duration=int(1000 / fps), loop=0)
    print(out, len(frames))


if __name__ == "__main__":
    main()
