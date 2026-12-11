# SPDX-License-Identifier: GPL-3.0-only
# DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
# Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
# this attribution must be kept unchanged in every copy and modified version.

"""Every dance side by side, with the screen effects of upbeat music (mirrors face.c dance_pose
and ui.c beat_effects). Writes preview_dances_all.gif.

The first eight tiles are each style of music with its own dance (and size of moves); the last
six are the extra dances the app can pick, shown as they move to pop music."""
import math
import os

from PIL import Image, ImageDraw, ImageFont

import face_sim
from preview_ui import draw_face

HERE = os.path.dirname(os.path.abspath(__file__))
W, H = 240, 176
BG = (8, 10, 14)
FONT = ImageFont.truetype("C:/Windows/Fonts/malgunbd.ttf", 15)
NOTE = ImageFont.truetype("C:/Windows/Fonts/seguisym.ttf", 20)

FX_ENERGY = {0: 1.0, 1: 1.0, 2: 0.55, 3: 1.0}
FX_COL = {0: ((255, 120, 200), (255, 220, 90)), 1: ((255, 170, 40), (255, 240, 150)),
          2: ((150, 255, 90), (90, 220, 255)), 3: ((0, 230, 255), (255, 80, 220))}
EDM_FX = [(0, 230, 255), (255, 80, 220), (255, 230, 0), (80, 255, 120)]

TILES = [  # (label, style, dance id)
    ("팝 · 통통 튀기", 0, 0), ("록 · 헤드뱅잉", 1, 0), ("힙합 · 고개 까딱", 2, 0), ("EDM · 쿵쿵 + 색", 3, 0),
    ("발라드 · 좌우로 천천히", 4, 0), ("재즈 · 스윙 + 윙크", 5, 0), ("클래식 · 3박자 왈츠", 6, 0),
    ("장르 모름 · 둠칫둠칫", 7, 0),
    ("젤리 점프 (팝)", 0, 9), ("박스 스텝 (팝)", 0, 10), ("도리도리 (팝)", 0, 11),
    ("두근두근 (팝)", 0, 12), ("빙글빙글 (팝)", 0, 13), ("깡총 좌우 (팝)", 0, 14),
]


def rnd(i):
    i = (i * 2654435761) & 0xFFFFFFFF
    i ^= i >> 15
    i = (i * 2246822519) & 0xFFFFFFFF
    i ^= i >> 13
    return (i & 0xFFFF) / 65536.0


def fade(c, a):
    a = min(1.0, max(0.0, a))
    return tuple(int(BG[k] + (c[k] - BG[k]) * a) for k in range(3))


def hit(p, k):
    return p / 0.06 if p < 0.06 else math.exp(-k * (p - 0.06))


def effects(img, style, beat, cx, cy, reach):
    if style not in FX_ENERGY:
        return
    d = ImageDraw.Draw(img)
    e = FX_ENERGY[style]
    n = math.floor(beat)
    p = beat - n
    c0 = EDM_FX[n & 3] if style == 3 else FX_COL[style][0]
    c1 = EDM_FX[(n + 2) & 3] if style == 3 else FX_COL[style][1]
    if style != 2 or n & 1:
        r = 30 + reach * (1 - (1 - p) ** 2)
        th = 4 if style == 1 else 3
        d.ellipse((cx - r, cy - r, cx + r, cy + r), outline=fade(c0, (1 - p) ** 2 * 0.65 * e), width=th)
    every = 2 if style == 1 else 4
    q = math.fmod(beat, every)
    if q < 1.5 and style != 2:
        u = q / 1.5
        out = 1 - (1 - u) ** 2
        burst = n // every
        for i in range(10):
            ang = (i + rnd(burst * 13 + i) * 0.6) * 6.2832 / 10
            dist = 34 + (reach + 10) * out * (0.7 + 0.3 * rnd(burst * 7 + i))
            sz = 3.2 - 2.4 * u
            x, y = cx + math.cos(ang) * dist, cy + math.sin(ang) * dist * 0.8
            d.ellipse((x - sz, y - sz, x + sz, y + sz), fill=fade(c1 if i & 1 else c0, 1 - u))
    if style == 0:
        for i in range(4):
            u = math.fmod(beat / 4 + i * 0.25, 1.0)
            x = (W - 30 if i & 1 else 12) + 6 * math.sin(u * 6.2832 + i)
            y = cy + reach * 0.45 - u * reach * 0.9 - 10
            d.text((x, y), "♫" if i & 2 else "♪", fill=fade(c0 if i & 1 else c1, math.sin(math.pi * u) * 0.8), font=NOTE)
    if style == 3:
        f = fade(c0, hit(p, 5))
        d.rectangle((0, 0, W - 1, 2), fill=f)
        d.rectangle((0, 134 - 3, W - 1, 133), fill=f)
        d.rectangle((0, 0, 2, 133), fill=f)
        d.rectangle((W - 3, 0, W - 1, 133), fill=f)


def main():
    faces = []
    for label, style, dance in TILES:
        f = face_sim.Face(0.0, seed=4 + len(faces))
        f.seq, f.cheer_t0 = 1, -100.0
        faces.append(f)
    fps, secs, cols = 12, 6.0, 4
    frames = []
    for k in range(int(fps * secs)):
        t = 1.0 + k / fps
        sheet = Image.new("RGB", (cols * (W + 6), math.ceil(len(TILES) / cols) * (H + 6)), (24, 26, 32))
        for i, (label, style, dance) in enumerate(TILES):
            bpm = face_sim.DEFAULT_BPM[style]
            beat = t * bpm / 60
            base = Image.new("RGB", (W, 134), BG)
            effects(base, style, beat, 120, 67, 90)
            img = draw_face(base, faces[i], t, music=dict(playing=True, style=style, beat=beat, seq=1, bpm=bpm, dance=dance))
            tile = Image.new("RGB", (W, H), BG)
            tile.paste(img, (0, 0))
            dd = ImageDraw.Draw(tile)
            dd.text((8, 140), label, fill=(235, 235, 235), font=FONT)
            # a beat light: lit on each beat, so the moves can be checked against it
            on = hit(beat - math.floor(beat), 6)
            dd.ellipse((W - 22, 144, W - 10, 156), fill=fade((255, 255, 255), 0.25 + 0.75 * on))
            dd.text((8, 158), f"{bpm} BPM", fill=(140, 140, 150), font=FONT)
            sheet.paste(tile, ((i % cols) * (W + 6), (i // cols) * (H + 6)))
        frames.append(sheet.convert("P", palette=Image.ADAPTIVE, colors=200))
    out = os.path.join(HERE, "preview_dances_all.gif")
    frames[0].save(out, save_all=True, append_images=frames[1:], duration=int(1000 / fps), loop=0)
    print(out, len(frames))


if __name__ == "__main__":
    main()
