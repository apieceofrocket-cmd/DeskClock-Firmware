#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
# Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
# this attribution must be kept unchanged in every copy and modified version.

"""Draft of the redesigned (cuter) face, for the user's review before face.c changes.

Renders every idle expression at the panel's real resolution (240 x 132, 4x4 supersampled like
face.c) and writes draft_faces.png (current vs. new) and draft_faces_new.png. The shapes used here
are the ones face.c can draw (ellipse with lid / bottom-lid / smile cuts, stroked arcs with round
caps, circles, pills), so an approved draft ports straight to the firmware.
"""
import math
import os

import numpy as np
from PIL import Image, ImageDraw, ImageFont

HERE = os.path.dirname(os.path.abspath(__file__))
W, H, SS = 240, 132, 4
BG = (8, 10, 14)
FONT = os.path.join(HERE, "fonts", "NotoSansKR-Bold.otf")

# ---------------------------------------------------------------- layout of the new face
EYE_Y, EYE_DX = 62, 48         # eye centres: lower and a little closer than before (58 / 52)
MOUTH_Y = 101                  # mouth right under the eyes (was 113: it floated away)
BLUSH_Y = 89

_ys, _xs = np.mgrid[0:H * SS, 0:W * SS]
YS = (_ys + 0.5) / SS
XS = (_xs + 0.5) / SS


class Canvas:
    def __init__(self):
        self.rgb = np.zeros((H * SS, W * SS, 3), np.float32)
        self.rgb[:] = BG

    def paint(self, mask, c0, c1=None, alpha=1.0, y0=None, y1=None):
        """Fill mask with a vertical gradient c0 -> c1 between rows y0 and y1."""
        if c1 is None:
            c1 = c0
        if y0 is None:
            rows = np.where(mask.any(axis=1))[0]
            if len(rows) == 0:
                return
            y0, y1 = rows[0] / SS, rows[-1] / SS
        t = np.clip((YS - y0) / max(1e-3, (y1 - y0)), 0, 1)[..., None]
        col = np.array(c0, np.float32) * (1 - t) + np.array(c1, np.float32) * t
        a = mask.astype(np.float32)[..., None] * alpha
        self.rgb = self.rgb * (1 - a) + col * a

    def image(self, scale=3):
        img = Image.fromarray(np.clip(self.rgb, 0, 255).astype(np.uint8))
        img = img.resize((W, H), Image.BOX)              # 4x4 supersampling, as on the clock
        return img.resize((W * scale, H * scale), Image.NEAREST)


# ---------------------------------------------------------------- shapes

def ellipse(cx, cy, w, h, lid=0.0, tilt=0.0, blid=0.0, smile=0.0, grow=0.0):
    """Ellipse eye. lid: top cut (fraction of h) with slope tilt (+ = inner corner lower);
    blid: bottom cut; smile: a round cut from below (happy crescent)."""
    a, b = w / 2 + grow, h / 2 + grow
    m = ((XS - cx) / a) ** 2 + ((YS - cy) / b) ** 2 <= 1
    if lid > 0:
        ly = cy - h / 2 + lid * h - grow
        m &= YS >= ly + tilt * (XS - cx)
    if blid > 0:
        m &= YS <= cy + h / 2 - blid * h + grow
    if smile > 0:
        rr = w * 0.85
        scy = cy + h / 2 - smile * h + rr
        m &= (XS - cx) ** 2 + (YS - scy) ** 2 >= (rr - grow) ** 2
    return m


def box(cx, cy, w, h, lid=0.0, tilt=0.0, blid=0.0, smile=0.0, grow=0.0, r=None):
    """Rounded-rectangle eye (corner radius r), with the same cuts as ellipse()."""
    hw, hh = w / 2 + grow, h / 2 + grow
    r = (BOX_R if r is None else r) + grow
    dx = np.maximum(np.abs(XS - cx) - (hw - r), 0)
    dy = np.maximum(np.abs(YS - cy) - (hh - r), 0)
    m = (dx * dx + dy * dy <= r * r) & (np.abs(XS - cx) <= hw) & (np.abs(YS - cy) <= hh)
    if lid > 0:
        ly = cy - h / 2 + lid * h - grow
        m &= YS >= ly + tilt * (XS - cx)
    if blid > 0:
        m &= YS <= cy + h / 2 - blid * h + grow
    if smile > 0:
        rr = w * 0.85
        scy = cy + h / 2 - smile * h + rr
        m &= (XS - cx) ** 2 + (YS - scy) ** 2 >= (rr - grow) ** 2
    return m


BOX_R = 12          # eye corner radius: clearly a rounded rectangle, not a round eye


def circle(cx, cy, r):
    return (XS - cx) ** 2 + (YS - cy) ** 2 <= r * r


def pill(cx, cy, w, h):
    r = min(w, h) / 2
    dx = np.maximum(np.abs(XS - cx) - (w / 2 - r), 0)
    dy = np.maximum(np.abs(YS - cy) - (h / 2 - r), 0)
    return dx * dx + dy * dy <= r * r


def arc(cx, cy, r, thick, a0, a1):
    """Stroke along a circle from angle a0 to a1 (degrees, 0 = right, 90 = down), round caps."""
    ang = np.degrees(np.arctan2(YS - cy, XS - cx)) % 360
    lo, hi = a0 % 360, a1 % 360
    inside = (ang >= lo) & (ang <= hi) if lo <= hi else (ang >= lo) | (ang <= hi)
    d = np.sqrt((XS - cx) ** 2 + (YS - cy) ** 2)
    m = inside & (np.abs(d - r) <= thick / 2)
    for a in (a0, a1):
        ex, ey = cx + r * math.cos(math.radians(a)), cy + r * math.sin(math.radians(a))
        m |= (XS - ex) ** 2 + (YS - ey) ** 2 <= (thick / 2) ** 2
    return m


def seg(x0, y0, x1, y1, t):
    """A stroke with round ends from (x0, y0) to (x1, y1), t wide."""
    dx, dy = x1 - x0, y1 - y0
    l2 = dx * dx + dy * dy
    u = np.clip(((XS - x0) * dx + (YS - y0) * dy) / l2, 0, 1)
    px, py = x0 + u * dx, y0 + u * dy
    return (XS - px) ** 2 + (YS - py) ** 2 <= (t / 2) ** 2


def tri(ax, ay, bx, by, cx, cy):
    def side(x0, y0, x1, y1):
        return (x1 - x0) * (YS - y0) - (y1 - y0) * (XS - x0)
    s1, s2, s3 = side(ax, ay, bx, by), side(bx, by, cx, cy), side(cx, cy, ax, ay)
    return ((s1 >= 0) & (s2 >= 0) & (s3 >= 0)) | ((s1 <= 0) & (s2 <= 0) & (s3 <= 0))


def sparkle(cx, cy, s):
    """A four-pointed twinkle (two thin crossed diamonds)."""
    dx, dy = np.abs(XS - cx), np.abs(YS - cy)
    return (dx / (s * 0.28) + dy / s <= 1) | (dx / s + dy / (s * 0.28) <= 1)


# ---------------------------------------------------------------- face parts

WHITE = (255, 255, 255)
BLUSH = (255, 135, 175)
TONGUE = (255, 110, 150)


def open_eye(cv, side, cx, cy, e, c0, c1, glossy=False, anim=None):
    """anim (animated drafts): dict(gaze=(x, y), blink=0..1, lights="move"|"none"|"fixed",
    jitter=(x, y), twinkle=0..1)."""
    anim = anim or {}
    w, h = e["w"], e["h"]
    blink = anim.get("blink", 0.0)
    h = max(3.0, h * (1 - blink))
    tilt = e.get("tilt", 0) * (1 if side else -1) * -1
    kw = dict(lid=e.get("lid", 0), tilt=tilt, blid=e.get("blid", 0), smile=e.get("smile", 0))
    cv.paint(box(cx, cy, w, h, grow=4, **kw), c0, c1, alpha=0.10)   # a soft, faint glow
    cv.paint(box(cx, cy, w, h, grow=1.8, **kw), c0, c1, alpha=0.22)
    body = box(cx, cy, w, h, r=min(BOX_R, h / 2), **kw)
    cv.paint(body, c0, c1, y0=cy - h / 2, y1=cy + h / 2)
    lights = anim.get("lights", "fixed")
    if lights == "none":
        return
    # Catch-lights: the same side on both eyes (one light source), a big one up-left and a small
    # one down-right; clipped to the visible eye. "move": they slide further than the eye in the
    # direction it looks (like light on a curved, glossy eye), sit somewhere a little different
    # after each blink, fade while the eye closes and now and then twinkle.
    look = e.get("look", (0, 0))
    gx, gy = anim.get("gaze", (0, 0)) if lights == "move" else (0, 0)
    jx, jy = anim.get("jitter", (0, 0)) if lights == "move" else (0, 0)
    open_ = 1 - blink
    a = open_ * open_
    tw = anim.get("twinkle", 0.0) if lights == "move" else 0.0
    r1 = w * (0.2 if glossy else 0.17) * (1 + 0.25 * tw)
    hx = cx - w * 0.17 + look[0] + gx * 0.45 + jx
    hy = cy - h * 0.17 + look[1] + gy * 0.45 + jy
    if e.get("lid", 0) > 0:      # keep the big light whole, under the lid
        hy = max(hy, cy - h / 2 + e["lid"] * h + r1 + 2)
    if a > 0.05:
        cv.paint(circle(hx, hy, r1) & body, WHITE, alpha=0.95 * a)
        cv.paint(circle(cx + w * 0.17 + look[0] + gx * 0.3 - jx * 0.5, cy + h * 0.16 + look[1] + gy * 0.3,
                        w * 0.075) & body, WHITE, alpha=0.85 * a)
        if glossy or tw > 0.05:
            k = max(tw, 1.0 if glossy else 0.0)
            cv.paint(sparkle(hx + r1 * 1.3, hy - r1 * 0.5, 4 + 3 * tw) & body, WHITE, alpha=0.9 * k * a)


def arc_eye(cv, cx, cy, w, kind, c0, c1):
    """^ (laugh) or ‿ (calm, closed) eye: a thick, rounded stroke."""
    r, t = w * 0.36, max(7.0, w * 0.2)
    if kind == "laugh":
        m = arc(cx, cy + r * 0.55, r, t, 205, 335)
    elif kind == "wink":
        m = arc(cx, cy + r * 0.35, r * 0.8, t * 0.9, 215, 325)
    else:
        m = arc(cx, cy - r * 0.55, r, t, 25, 155)
    cv.paint(m, c0, c1)


def mouth(cv, kind, mx, my, c):
    """No round mouths: strokes, small boxes and a triangle."""
    if kind == "smile":          # small, gentle ‿
        cv.paint(arc(mx, my - 7, 8, 3.6, 35, 145), c)
    elif kind == "grin":         # a little wider
        cv.paint(arc(mx, my - 9, 11, 3.8, 30, 150), c)
    elif kind == "open":         # laughing: a small open mouth, flat on top, no tongue
        cv.paint(box(mx, my - 1, 18, 10, r=4) & (YS >= my - 6) | box(mx, my - 3, 18, 6, r=1.5), c)
    elif kind == "gasp":         # surprised: a small upright box
        cv.paint(box(mx, my, 9, 10, r=2.5), c)
    elif kind == "v":            # innocent: a tiny "ㅅ"
        cv.paint(seg(mx - 5, my + 2.5, mx, my - 2, 3.2) | seg(mx, my - 2, mx + 5, my + 2.5, 3.2), c)
    elif kind == "slant":        # curious: a short line, a little tilted
        cv.paint(seg(mx - 6, my + 2, mx + 6, my - 2, 3.4), c)
    elif kind == "smirk":        # playful: a lopsided smile, one side lifted
        cv.paint(arc(mx + 1, my - 9, 10, 3.6, 25, 120), c)
    elif kind == "tri":          # (not used)
        cv.paint(tri(mx - 7, my + 5, mx + 7, my + 5, mx, my - 6) & ~tri(mx - 3.2, my + 2.6, mx + 3.2, my + 2.6, mx, my - 1.6), c)
    elif kind == "sleep":        # asleep: a short, relaxed line
        cv.paint(seg(mx - 4, my, mx + 4, my + 1, 3.2), c)
    elif kind == "cat":          # ω
        cv.paint(arc(mx - 5, my - 3, 5, 3.4, 20, 160), c)
        cv.paint(arc(mx + 5, my - 3, 5, 3.4, 20, 160), c)
    elif kind == "flat":
        cv.paint(seg(mx - 6, my, mx + 6, my, 3.6), c)
    elif kind == "frown":        # soft, small ⌒
        cv.paint(arc(mx, my + 8, 8, 3.6, 215, 325), c)
    elif kind == "tongue":       # smile with the tip of the tongue out
        cv.paint(box(mx + 3, my + 3, 7, 9, r=2.5) & (YS > my - 1), TONGUE)
        cv.paint(arc(mx, my - 7, 9, 3.6, 35, 145), c)
    elif kind == "wavy":         # shy, wobbly ~
        cv.paint(arc(mx - 4, my + 2, 4, 3.2, 200, 340), c)
        cv.paint(arc(mx + 4, my - 2, 4, 3.2, 20, 160), c)


def blush(cv, ex, side, strength=1.0):
    out = 1 if side else -1
    cx = ex + out * 14
    for g, a in ((4, 0.22), (2, 0.35), (0, 0.6)):
        cv.paint(ellipse(cx, BLUSH_Y, 22 + 2 * g, 9 + 2 * g), BLUSH, alpha=a * strength)


# ---------------------------------------------------------------- expressions

def E(w=44, h=54, **kw):
    return dict(w=w, h=h, **kw)


#   name, Korean, left eye, right eye (dict = open eye, str = arc eye), colours, mouth, extras
FACES = [
    ("neutral", "기본", E(), E(), (110, 215, 255), (45, 125, 255), "smile", {}),
    ("happy", "기쁨", E(46, 50, smile=0.2), E(46, 50, smile=0.2), (255, 215, 90), (255, 150, 60), "grin", {"blush": 1}),
    ("laugh", "웃음", "laugh", "laugh", (255, 200, 90), (255, 130, 90), "open", {"blush": 1}),
    ("calm", "평온", "calm", "calm", (130, 245, 205), (40, 195, 170), "smile", {"blush": 0.7}),
    ("sleepy", "졸림", E(46, 50, lid=0.55), E(46, 50, lid=0.55), (190, 170, 255), (125, 105, 245), "flat", {}),
    ("asleep", "잠", "calm", "calm", (170, 160, 255), (110, 95, 235), "sleep", {"bubble": 1, "dy": 4}),
    ("surprised", "놀람", E(50, 58), E(50, 58), (170, 225, 255), (75, 155, 255), "gasp", {"dy": -3}),
    ("sad", "슬픔", E(42, 48, lid=0.3, tilt=-0.4, look=(0, 3)), E(42, 48, lid=0.3, tilt=-0.4, look=(0, 3)),
     (130, 175, 255), (75, 115, 240), "frown", {"tear": 1}),
    ("curious", "궁금", E(42, 48, look=(4, -2)), E(48, 56, look=(4, -2)), (130, 240, 175), (45, 200, 135), "slant",
     {"mdx": 6, "tilt": 4}),
    ("playful", "장난", "wink", E(), (255, 150, 220), (205, 105, 255), "smirk", {"blush": 1}),
    ("shy", "수줍음", E(38, 44, look=(-3, 4)), E(38, 44, look=(-3, 4)), (255, 180, 150), (255, 125, 150), "wavy",
     {"blush": 1.5, "dy": 4}),
    ("bored", "심심", E(46, 50, lid=0.4, look=(-6, 2)), E(46, 50, lid=0.4, look=(-6, 2)), (145, 210, 225), (90, 160, 195),
     "flat", {"mdx": -5}),
    ("sparkly", "반짝", E(50, 56), E(50, 56), (255, 170, 230), (175, 125, 255), "grin",
     {"glossy": 1, "sparkles": 1, "blush": 0.7}),
    ("smug", "뿌듯", E(46, 50, lid=0.42, smile=0.16, look=(3, 2)), E(46, 50, lid=0.42, smile=0.16, look=(3, 2)), (205, 240, 110),
     (125, 210, 65), "cat", {}),
    ("innocent", "순수", E(46, 56, look=(0, -4)), E(46, 56, look=(0, -4)), (135, 230, 255), (65, 170, 240), "v",
     {"dy": -2}),
]


def draw(face, t=0.35, anim=None, scale=3):
    name, ko, le, re, c0, c1, m, fx = face
    cv = Canvas()
    gx, gy = (anim or {}).get("gaze", (0, 0))
    dy = fx.get("dy", 0) + gy * 0.5
    ex = [120 - EYE_DX + gx * 0.5, 120 + EYE_DX + gx * 0.5]
    tilt = fx.get("tilt", 0)
    for side, e in enumerate((le, re)):
        cx, cy = ex[side], EYE_Y + dy + (tilt if side else -tilt)
        if isinstance(e, dict):
            open_eye(cv, side, cx, cy, e, c0, c1, glossy=bool(fx.get("glossy")), anim=anim)
        else:
            arc_eye(cv, cx, cy, 46, e, c0, c1)
    if fx.get("blush"):
        for side in (0, 1):
            blush(cv, ex[side], side, fx["blush"])
    mouth(cv, m, 120 + fx.get("mdx", 0) + gx * 0.35, MOUTH_Y + dy * 0.6, c0)
    if fx.get("tear"):
        tx, ty = ex[1] + 17, EYE_Y + 34
        drop = circle(tx, ty + 2, 3.6) | ((np.abs(XS - tx) <= (YS - (ty - 5)) * 0.42) & (YS <= ty + 2) & (YS >= ty - 5))
        cv.paint(drop, (160, 210, 255), (90, 150, 255))
    if fx.get("bubble"):
        for k, (bx, by, r) in enumerate(((ex[1] + 30, EYE_Y - 26, 3), (ex[1] + 38, EYE_Y - 38, 4.5))):
            cv.paint(circle(bx, by, r) & ~circle(bx, by, r - 1.6), (180, 200, 255), alpha=0.8)
    if fx.get("sparkles"):
        for (sx, sy, s) in ((22, 24, 8), (218, 30, 6), (206, 104, 5)):
            cv.paint(sparkle(sx, sy, s), (255, 240, 170), alpha=0.9)
    return cv.image(scale)


def label(img, text, font):
    out = Image.new("RGB", (img.width, img.height + 44), BG)
    out.paste(img, (0, 0))
    d = ImageDraw.Draw(out)
    tw = d.textlength(text, font=font)
    d.text(((img.width - tw) / 2, img.height + 6), text, fill=(200, 210, 220), font=font)
    return out


def sheet(tiles, cols, gap=12):
    w, h = tiles[0].width, tiles[0].height
    rows = (len(tiles) + cols - 1) // cols
    out = Image.new("RGB", (cols * w + (cols + 1) * gap, rows * h + (rows + 1) * gap), (24, 26, 32))
    for i, t in enumerate(tiles):
        out.paste(t, (gap + (i % cols) * (w + gap), gap + (i // cols) * (h + gap)))
    return out


def main():
    font = ImageFont.truetype(FONT, 26)
    tiles = [label(draw(f), f"{i + 1}. {f[1]}", font) for i, f in enumerate(FACES)]
    new = sheet(tiles, 5)
    new.save(os.path.join(HERE, "draft_faces_new.png"))
    print("draft_faces_new.png", new.size)
    # before / after
    old = Image.open(os.path.join(HERE, "preview_faces.png"))
    old = old.resize((new.width, int(old.height * new.width / old.width)))
    f2 = ImageFont.truetype(FONT, 40)
    out = Image.new("RGB", (new.width, old.height + new.height + 140), (24, 26, 32))
    d = ImageDraw.Draw(out)
    d.text((20, 10), "지금 표정", fill=(230, 230, 230), font=f2)
    out.paste(old, (0, 70))
    d.text((20, old.height + 80), "새 시안 5 (혀 모두 없음)", fill=(230, 230, 230), font=f2)
    out.paste(new, (0, old.height + 140))
    out.save(os.path.join(HERE, "draft_faces.png"))


def lerp_path(path, t):
    """Piecewise smooth interpolation of (time, value) keys."""
    for (t0, v0), (t1, v1) in zip(path, path[1:]):
        if t0 <= t <= t1:
            u = (t - t0) / (t1 - t0)
            u = u * u * (3 - 2 * u)
            return tuple(a + (b - a) * u for a, b in zip(v0, v1))
    return path[-1][1]


GAZE = [(0, (0, 0)), (0.8, (0, 0)), (1.1, (-8, -2)), (2.3, (-8, -2)), (2.6, (8, 1)), (3.9, (8, 1)),
        (4.2, (0, 4)), (5.0, (0, 4)), (5.3, (0, 0)), (6.0, (0, 0))]
BLINKS = (1.75, 4.6)
JITTER = [(-1.0, (0, 0)), (1.75, (0, 0)), (1.85, (2, 1)), (4.6, (2, 1)), (4.7, (-1, 2)), (7, (-1, 2))]


def anim_at(t, lights):
    blink = 0.0
    for b in BLINKS:
        u = t - b
        if 0 <= u < 0.07:
            blink = u / 0.07
        elif 0.07 <= u < 0.11:
            blink = 1.0
        elif 0.11 <= u < 0.2:
            blink = 1 - (u - 0.11) / 0.09
    tw = max(0.0, 1 - abs(t - 3.3) / 0.35)
    return dict(gaze=lerp_path(GAZE, t), blink=blink, lights=lights, jitter=lerp_path(JITTER, t), twinkle=tw)


def lights_gif():
    """Catch-lights that move (A) vs. none (B), on four faces."""
    font = ImageFont.truetype(FONT, 22)
    picks = [0, 1, 6, 12]
    frames = []
    for k in range(int(6.0 * 12)):
        t = k / 12
        cols = []
        for mode, title in (("move", "A. 하이라이트가 움직임"), ("none", "B. 하이라이트 없음")):
            tiles = [draw(FACES[i], anim=anim_at(t, mode), scale=2) for i in picks]
            w, h = tiles[0].size
            col = Image.new("RGB", (2 * w + 8, 2 * h + 8 + 40), (24, 26, 32))
            ImageDraw.Draw(col).text((10, 6), title, fill=(230, 230, 230), font=font)
            for j, tile in enumerate(tiles):
                col.paste(tile, ((j % 2) * (w + 8), 40 + (j // 2) * (h + 8)))
            cols.append(col)
        frame = Image.new("RGB", (cols[0].width * 2 + 24, cols[0].height), (24, 26, 32))
        frame.paste(cols[0], (0, 0))
        frame.paste(cols[1], (cols[0].width + 24, 0))
        frames.append(frame.convert("P", palette=Image.ADAPTIVE, colors=128))
    out = os.path.join(HERE, "draft_lights.gif")
    frames[0].save(out, save_all=True, append_images=frames[1:], duration=83, loop=0)
    print(out, len(frames))


if __name__ == "__main__":
    import sys
    if "lights" in sys.argv:
        lights_gif()
    else:
        main()
