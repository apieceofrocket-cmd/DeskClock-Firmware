# SPDX-License-Identifier: GPL-3.0-only
# DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
# Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
# this attribution must be kept unchanged in every copy and modified version.

"""Python copy of main/face.c (and the style constants of main/media.h), for previews on the PC
(preview_ui.py). Keep them in step:
same tables, same integer math (C division truncates toward zero, hence cdiv)."""
import math

import beatfx
import random

LCD_W = 240
FACE_PANEL_H = 132          # FACE_DESIGN_H in face.c
PY = [0, FACE_PANEL_H]      # rows the face occupies on screen (face_place)
PX = [0, LCD_W]             # ... and its columns
FACE_DESIGN_W = 190
EYE_Y, EYE_DX, EYE_SCALE, MOUTH_Y = 58, 52, 1.15, 113
VIVID = 320
CHEER_S = 2.8

K_BOX, K_TEAR, K_ARC = range(3)
ES_OPEN, ES_LAUGH, ES_CALM = range(3)
M_NONE, M_SMILE, M_GRIN, M_LAUGH, M_GASP, M_CAT, M_FLAT, M_FROWN, M_POUT = range(9)
FX_BLUSH, FX_TEAR, FX_BUBBLE, FX_BOUNCE, FX_GLOSSY, FX_DOZE = (1 << i for i in range(6))
(MO_NONE, MO_CHEER, MO_POP, MO_ROCK, MO_HIPHOP, MO_EDM, MO_BALLAD, MO_JAZZ, MO_CLASSIC, MO_GROOVE, MO_WATCH,
 MO_BOUNCE, MO_BOX, MO_SHAKE, MO_HEART, MO_SPIN, MO_SIDEHOP) = range(17)
DANCE_MOTION = [MO_NONE, MO_POP, MO_ROCK, MO_HIPHOP, MO_EDM, MO_BALLAD, MO_JAZZ, MO_CLASSIC, MO_GROOVE,
                MO_BOUNCE, MO_BOX, MO_SHAKE, MO_HEART, MO_SPIN, MO_SIDEHOP, MO_NONE]
# media.h
STYLE_POP, STYLE_ROCK, STYLE_HIPHOP, STYLE_EDM, STYLE_BALLAD, STYLE_JAZZ, STYLE_CLASSICAL, STYLE_GROOVE, STYLE_VIDEO = range(9)
STYLE_NAMES = ["pop", "rock", "hiphop", "edm", "ballad", "jazz", "classical", "groove", "video"]
DEFAULT_BPM = [118, 140, 92, 126, 72, 112, 66, 100, 60]
ENERGY = [1.15, 1.35, 1.0, 1.3, 0.45, 0.7, 0.5, 0.85, 0.5]
FIELDS = ("dx", "dy", "w", "h", "r", "lid", "tilt", "smile", "blid")


def EYE(*v):
    return dict(zip(FIELDS, v))


EYE_ROUND = EYE(0, 0, 50, 62, 22, 0, 0, 0, 0)
EYE_ARC = EYE(0, 0, 54, 50, 22, 0, 0, 0, 0)

# name: (style_l, style_r, left, right, c0, c1, mouth, mouth_dx, fx, gaze, bob, weight, min_s, max_s[, motion])
EXPR = [
    ("neutral", ES_OPEN, ES_OPEN, EYE_ROUND, EYE_ROUND,
     (255, 232, 40), (255, 175, 0), M_SMILE, 0, 0, 14, 1.5, 6, 15, 30),
    ("happy", ES_OPEN, ES_OPEN, EYE(0, -2, 56, 52, 26, 0, 0, 0.5, 0), EYE(0, -2, 56, 52, 26, 0, 0, 0.5, 0),
     (255, 220, 0), (255, 120, 0), M_GRIN, 0, FX_BLUSH, 4, 3, 4, 8, 15),
    ("laugh", ES_LAUGH, ES_LAUGH, EYE_ARC, EYE_ARC,
     (255, 175, 30), (255, 70, 70), M_LAUGH, 0, FX_BLUSH | FX_BOUNCE, 0, 0, 3, 5, 9),
    ("calm", ES_CALM, ES_CALM, EYE(0, 4, 54, 50, 22, 0, 0, 0, 0), EYE(0, 4, 54, 50, 22, 0, 0, 0, 0),
     (80, 255, 190), (0, 185, 150), M_SMILE, 0, FX_BLUSH, 0, 2.5, 3, 8, 14),
    ("sleepy", ES_OPEN, ES_OPEN, EYE(0, 4, 54, 58, 22, 0.6, 0, 0, 0.05), EYE(0, 4, 54, 58, 22, 0.6, 0, 0, 0.05),
     (190, 140, 255), (120, 60, 255), M_FLAT, 0, FX_DOZE, 2, 2, 3, 12, 20),
    ("asleep", ES_CALM, ES_CALM, EYE(0, 8, 50, 50, 22, 0, 0, 0, 0), EYE(0, 8, 50, 50, 22, 0, 0, 0, 0),
     (150, 125, 255), (80, 55, 235), M_FLAT, 0, FX_BUBBLE, 0, 3, 2, 12, 22),
    ("angry", ES_OPEN, ES_OPEN, EYE(0, 4, 46, 50, 18, 0.17, 0.26, 0, 0), EYE(0, 4, 46, 50, 18, 0.17, 0.26, 0, 0),
     (255, 200, 110), (255, 150, 60), M_POUT, 0, FX_BLUSH, 3, 1, 2, 4, 7),
    ("sad", ES_OPEN, ES_OPEN, EYE(0, 4, 48, 56, 22, 0.28, -0.45, 0, 0), EYE(0, 4, 48, 56, 22, 0.28, -0.45, 0, 0),
     (90, 150, 255), (40, 70, 230), M_FROWN, 0, FX_TEAR, 2, 1, 2, 8, 14),
    ("curious", ES_OPEN, ES_OPEN, EYE(-2, 4, 48, 40, 18, 0.15, 0, 0, 0.1), EYE(0, -4, 56, 68, 20, 0, 0, 0, 0),
     (100, 255, 150), (0, 200, 110), M_GASP, 6, 0, 10, 1, 3, 8, 14),
    ("playful", ES_LAUGH, ES_OPEN, EYE_ARC, EYE_ROUND,
     (255, 110, 235), (170, 60, 255), M_SMILE, 4, FX_BLUSH, 3, 1.5, 3, 5, 9),
    ("shy", ES_OPEN, ES_OPEN, EYE(0, 10, 48, 52, 19, 0.1, 0, 0, 0), EYE(0, 10, 48, 52, 19, 0.1, 0, 0, 0),
     (255, 170, 110), (255, 90, 130), M_SMILE, 0, FX_BLUSH, 3, 1, 2, 8, 14),
    ("bored", ES_OPEN, ES_OPEN, EYE(0, 0, 56, 60, 22, 0.5, 0, 0, 0.08), EYE(0, 0, 56, 60, 22, 0.5, 0, 0, 0.08),
     (120, 215, 225), (50, 130, 170), M_FLAT, 0, 0, 16, 0.5, 2, 10, 18),
    ("sparkly", ES_OPEN, ES_OPEN, EYE(0, -2, 56, 64, 19, 0, 0, 0, 0), EYE(0, -2, 56, 64, 19, 0, 0, 0, 0),
     (255, 150, 220), (150, 90, 255), M_GRIN, 0, FX_GLOSSY | FX_BOUNCE, 2, 0, 3, 5, 9),
    ("smug", ES_OPEN, ES_OPEN, EYE(0, 2, 54, 52, 22, 0.12, 0, 0, 0.35), EYE(0, 2, 54, 52, 22, 0.12, 0, 0, 0.35),
     (200, 255, 60), (90, 200, 0), M_CAT, 0, 0, 6, 1.5, 3, 6, 11),
    ("innocent", ES_OPEN, ES_OPEN, EYE(0, -6, 50, 60, 18, 0, 0, 0, 0), EYE(0, -6, 50, 60, 18, 0, 0, 0, 0),
     (80, 240, 255), (0, 150, 220), M_SMILE, 0, 0, 5, 1, 2, 6, 10),
    # ---- music (never picked when idle): one look per dance
    ("cheer", ES_OPEN, ES_OPEN, EYE(0, -2, 52, 58, 18, 0, 0, 0, 0), EYE(0, -2, 52, 58, 18, 0, 0, 0, 0),
     (255, 225, 70), (255, 150, 40), M_LAUGH, 0, FX_BLUSH | FX_GLOSSY, 0, 0, 0, 0, 0, MO_CHEER),
    ("pop", ES_OPEN, ES_OPEN, EYE(0, -2, 50, 60, 19, 0, 0, 0, 0), EYE(0, -2, 50, 60, 19, 0, 0, 0, 0),
     (255, 225, 70), (255, 150, 40), M_GRIN, 0, FX_BLUSH | FX_GLOSSY, 0, 0, 0, 0, 0, MO_POP),
    ("rock", ES_OPEN, ES_OPEN, EYE(0, -2, 54, 62, 18, 0, 0, 0, 0), EYE(0, -2, 54, 62, 18, 0, 0, 0, 0),
     (200, 130, 255), (110, 60, 255), M_LAUGH, 0, FX_GLOSSY, 0, 0, 0, 0, 0, MO_ROCK),
    ("hiphop", ES_OPEN, ES_OPEN, EYE(0, 0, 62, 30, 10, 0, 0, 0, 0), EYE(0, 0, 62, 30, 10, 0, 0, 0, 0),
     (150, 255, 90), (0, 200, 150), M_SMILE, 6, 0, 0, 0, 0, 0, 0, MO_HIPHOP),
    ("edm", ES_OPEN, ES_OPEN, EYE(0, -2, 56, 56, 14, 0, 0, 0, 0), EYE(0, -2, 56, 56, 14, 0, 0, 0, 0),
     (0, 230, 255), (0, 110, 255), M_GRIN, 0, FX_GLOSSY, 0, 0, 0, 0, 0, MO_EDM),
    ("ballad", ES_OPEN, ES_OPEN, EYE(0, 4, 52, 54, 20, 0.45, 0, 0, 0), EYE(0, 4, 52, 54, 20, 0.45, 0, 0, 0),
     (255, 170, 210), (190, 130, 255), M_SMILE, 0, FX_BLUSH, 0, 0, 0, 0, 0, MO_BALLAD),
    ("jazz", ES_OPEN, ES_OPEN, EYE(0, 0, 52, 56, 20, 0.32, 0, 0, 0), EYE(0, 0, 52, 56, 20, 0.32, 0, 0, 0),
     (255, 215, 110), (230, 150, 60), M_SMILE, -5, 0, 0, 0, 0, 0, 0, MO_JAZZ),
    ("classic", ES_OPEN, ES_OPEN, EYE(0, -2, 40, 60, 16, 0.12, 0, 0, 0), EYE(0, -2, 40, 60, 16, 0.12, 0, 0, 0),
     (210, 235, 255), (130, 170, 255), M_SMILE, 0, 0, 0, 0, 0, 0, 0, MO_CLASSIC),
    ("groove", ES_OPEN, ES_OPEN, EYE(0, 0, 50, 62, 22, 0, 0, 0, 0), EYE(0, 0, 50, 62, 22, 0, 0, 0, 0),
     (255, 232, 40), (255, 175, 0), M_SMILE, 0, 0, 0, 0, 0, 0, 0, MO_GROOVE),
    ("jelly", ES_OPEN, ES_OPEN, EYE(0, 2, 60, 44, 18, 0, 0, 0, 0), EYE(0, 2, 60, 44, 18, 0, 0, 0, 0),
     (130, 255, 190), (0, 210, 150), M_GRIN, 0, FX_BLUSH, 0, 0, 0, 0, 0, MO_BOUNCE),
    ("boxstep", ES_OPEN, ES_OPEN, EYE(0, 0, 46, 46, 10, 0, 0, 0, 0), EYE(0, 0, 46, 46, 10, 0, 0, 0, 0),
     (120, 200, 255), (80, 110, 255), M_GASP, 0, 0, 0, 0, 0, 0, 0, MO_BOX),
    ("shake", ES_OPEN, ES_OPEN, EYE(0, 2, 38, 44, 15, 0, 0, 0, 0), EYE(0, 2, 38, 44, 15, 0, 0, 0, 0),
     (255, 205, 150), (255, 160, 110), M_POUT, 0, FX_BLUSH, 0, 0, 0, 0, 0, MO_SHAKE),
    ("heart", ES_OPEN, ES_OPEN, EYE(0, -2, 50, 58, 19, 0, 0, 0, 0), EYE(0, -2, 50, 58, 19, 0, 0, 0, 0),
     (255, 150, 205), (235, 90, 195), M_SMILE, 0, FX_BLUSH | FX_GLOSSY, 0, 0, 0, 0, 0, MO_HEART),
    ("spin", ES_OPEN, ES_OPEN, EYE(-2, 2, 42, 48, 16, 0, 0, 0, 0), EYE(0, -3, 52, 62, 19, 0, 0, 0, 0),
     (175, 150, 255), (80, 200, 255), M_GASP, 4, 0, 0, 0, 0, 0, 0, MO_SPIN),
    ("hop", ES_OPEN, ES_OPEN, EYE(0, 0, 44, 52, 18, 0, 0, 0, 0.12), EYE(0, 0, 44, 52, 18, 0, 0, 0, 0.12),
     (230, 255, 120), (150, 220, 60), M_CAT, 0, 0, 0, 0, 0, 0, 0, MO_SIDEHOP),
    ("watch", ES_OPEN, ES_OPEN, EYE(0, 2, 52, 62, 22, 0, 0, 0, 0), EYE(0, 2, 52, 62, 22, 0, 0, 0, 0),
     (210, 240, 255), (80, 170, 255), M_GASP, 0, 0, 6, 0, 0, 0, 0, MO_WATCH),
]
EXPR = [e if len(e) == 16 else e + (MO_NONE,) for e in EXPR]
NAMES = [e[0] for e in EXPR]
E_NEUTRAL, E_SLEEPY, E_ASLEEP = NAMES.index("neutral"), NAMES.index("sleepy"), NAMES.index("asleep")
E_CHEER = NAMES.index("cheer")
IDLE_NAMES = NAMES[:E_CHEER]
(X_SL, X_SR, X_L, X_R, X_C0, X_C1, X_MOUTH, X_MDX, X_FX, X_GAZE, X_BOB, X_WEIGHT, X_MIN, X_MAX, X_MOTION) = range(1, 16)
DANCE = [NAMES.index(n) for n in ("pop", "rock", "hiphop", "edm", "ballad", "jazz", "classic", "groove", "watch")]
EDM_PAL = [((0, 230, 255), (0, 110, 255)), ((255, 80, 220), (150, 60, 255)),
           ((255, 230, 0), (255, 120, 0)), ((80, 255, 120), (0, 190, 160))]

WHITE, PINK = (255, 255, 255), (255, 95, 140)
GROW, GLOW_ALPHA = (9, 4, 0), (34, 70, 256)


def cdiv(a, b):
    q = abs(a) // abs(b)
    return q if (a >= 0) == (b >= 0) else -q


def lround(v):
    return int(math.floor(v + 0.5)) if v >= 0 else -int(math.floor(-v + 0.5))


def Q(v):
    return lround(v * 256.0)


def isqrt(n):
    return math.isqrt(max(0, n))


def sqrt_diff(a, b):
    return isqrt(a * a - b * b)


def rgb565(r, g, b):
    return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3)


def from565(c):
    r, g, b = c >> 11, (c >> 5) & 63, c & 31
    return (r << 3 | r >> 2, g << 2 | g >> 4, b << 3 | b >> 2)


def blend256(bg, fg, a):
    rb, gb, bb = bg >> 11, (bg >> 5) & 63, bg & 31
    rf, gf, bf = fg >> 11, (fg >> 5) & 63, fg & 31
    return (((rf * a + rb * (256 - a)) >> 8) << 11) | (((gf * a + gb * (256 - a)) >> 8) << 5) | ((bf * a + bb * (256 - a)) >> 8)


def vivid(c):
    lum = (c[0] * 77 + c[1] * 150 + c[2] * 29) >> 8
    return tuple(max(0, min(255, lum + (((v - lum) * VIVID) >> 8))) for v in c)


class Shape:
    def __init__(self, kind, cx, cy, w, h, c0, c1, alpha):
        self.kind = kind
        self.cx, self.cy, self.w, self.h = Q(cx), Q(cy), Q(w), Q(h)
        self.r = Q(min(w, h) / 2)
        self.lid_y = self.slope = self.blid_y = self.smile_cy = self.smile_r = 0
        self.has_lid = self.has_blid = self.has_smile = False
        self.thick = self.clip = 0
        self.up = False
        self.grow = 0
        self.alpha = min(256, alpha)
        self.c0, self.c1 = vivid(c0), vivid(c1)


def add_iv(iv, a, b):
    if b > a and len(iv) < 4:
        iv.append([a, b])


def merge_iv(iv):
    iv.sort(key=lambda p: p[0])
    out = []
    for a, b in iv:
        if out and a <= out[-1][1]:
            out[-1][1] = max(out[-1][1], b)
        else:
            out.append([a, b])
    return out


def spans(s, y):
    e, dy, iv = s.grow, y - s.cy, []
    if s.kind == K_BOX:
        hw, hh, r = s.w // 2 + e, s.h // 2 + e, s.r + e
        r = min(r, hw, hh)
        ady = abs(dy)
        if ady >= hh:
            return iv
        ext = hw
        if ady > hh - r:
            ext = hw - r + sqrt_diff(r, ady - (hh - r))
        a, b = s.cx - ext, s.cx + ext
        if s.has_blid and y > s.blid_y + e:
            return iv
        if s.has_lid:
            ly = s.lid_y - e
            if s.slope == 0:
                if y < ly:
                    return iv
            else:
                xb = s.cx + cdiv((y - ly) << 8, s.slope)
                if s.slope > 0:
                    b = min(b, xb)
                else:
                    a = max(a, xb)
        if b <= a:
            return iv
        if s.has_smile:
            sr, dc = s.smile_r - e, y - s.smile_cy
            if sr > 0 and abs(dc) < sr:
                sx = sqrt_diff(sr, dc)
                ca, cb = s.cx - sx, s.cx + sx
                add_iv(iv, a, min(ca, b))
                add_iv(iv, max(cb, a), b)
                return iv
        add_iv(iv, a, b)
        return iv
    if s.kind == K_TEAR:
        W, H = s.w + 2 * e, s.h + 2 * e
        rr = W // 2
        top, ccy = s.cy - H // 2, s.cy + H // 2 - rr
        if y < top or y >= ccy + rr:
            return iv
        if y >= ccy:
            hw = sqrt_diff(rr, y - ccy)
        else:
            den = (ccy - top) >> 4
            hw = rr * ((y - top) >> 4) // den if den > 0 else rr
        add_iv(iv, s.cx - hw, s.cx + hw)
        return iv
    if s.kind == K_ARC:
        half = cdiv(s.thick, 2) + e
        ro, ri = s.r + half, s.r - half
        xe = s.clip
        ye = sqrt_diff(s.r, xe)
        into = -dy if s.up else dy
        if 0 <= into < ro:
            xo = sqrt_diff(ro, dy)
            if ye > 0:
                xo = min(xo, cdiv(into * xe, ye))
            xi = sqrt_diff(ri, dy) if (ri > 0 and into < ri) else 0
            if xi < xo:
                add_iv(iv, s.cx - xo, s.cx - xi)
                add_iv(iv, s.cx + xi, s.cx + xo)
        dc = into - ye
        if abs(dc) < half:
            cw = sqrt_diff(half, dc)
            add_iv(iv, s.cx - xe - cw, s.cx - xe + cw)
            add_iv(iv, s.cx + xe - cw, s.cx + xe + cw)
        return merge_iv(iv)
    return iv


def render_shape(px, s):
    """px: dict-like 2D access px[x, y] of RGB565 ints for rows 0..FACE_PANEL_H-1."""
    hx, hy = s.w // 2 + s.grow + 512, s.h // 2 + s.grow + 512
    x0, x1 = max(PX[0], (s.cx - hx) >> 8), min(PX[1], ((s.cx + hx) >> 8) + 1)
    ry0, ry1 = max(PY[0], (s.cy - hy) >> 8), min(PY[1], ((s.cy + hy) >> 8) + 1)
    if x1 <= x0 or ry1 <= ry0:
        return
    gtop, gspan = s.cy - s.h // 2 - s.grow, max(256, s.h + 2 * s.grow)
    for y in range(ry0, ry1):
        cov = [0] * (x1 - x0)
        anyc = False
        for k in range(4):
            for a, b in spans(s, (y << 8) + 32 + k * 64):
                anyc = True
                a, b = max(a, x0 << 8), min(b, x1 << 8)
                if b <= a:
                    continue
                ia, ib = a >> 8, b >> 8
                if ia == ib:
                    cov[ia - x0] += (b - a) >> 2
                    continue
                cov[ia - x0] += (256 - (a & 255)) >> 2
                for x in range(ia + 1, ib):
                    cov[x - x0] += 64
                if ib < x1:
                    cov[ib - x0] += (b & 255) >> 2
        if not anyc:
            continue
        gt = max(0, min(256, cdiv(((y << 8) + 128 - gtop) << 8, gspan)))
        col = rgb565(*(s.c0[i] + ((s.c1[i] - s.c0[i]) * gt >> 8) for i in range(3)))
        for i, c in enumerate(cov):
            if not c:
                continue
            a = (min(c, 256) * s.alpha) >> 8
            x = x0 + i
            px[x, y] = col if a >= 256 else blend256(px[x, y], col, a)


def hit(p, k):
    return p / 0.06 if p < 0.06 else math.exp(-k * (p - 0.06))


def special_pose(sp, u):
    """face.c special_pose()."""
    PI, OFF = math.pi, 230
    hx = hy = tilt = wink = 0.0
    sx = sy = zoom = 1.0
    v = u - beatfx.FX_LEAD
    exp, cos, sin = math.exp, math.cos, math.sin
    if sp == beatfx.SP_LAUNCH:
        if u < 0.5:
            c = ease(u / 0.5)
            hy, sy, sx = 6 * c, 1 - 0.22 * c, 1 + 0.12 * c
        elif u < 0.9:
            k = (u - 0.5) / 0.4
            hy, sy, sx = 6 - (6 + OFF) * k * k, 1.25, 0.82
        elif v < -0.8:
            hy = -OFF
        elif v < 0:
            k = (v + 0.8) / 0.8
            hy, sy, sx = -OFF * (1 - k * k), 1.2, 0.86
        else:
            w = exp(-2.4 * v) * cos(4 * PI * v)
            hy, sy, sx = 5 * w, 1 - 0.32 * w, 1 + 0.22 * w
            tilt = 3 * exp(-2.4 * v) * sin(4 * PI * v)
    elif sp == beatfx.SP_ZOOM:
        if v < 0:
            st = math.floor(u)
            f = u - st
            zoom, hy = 1 + 0.11 * (st + ease(f / 0.25)), -2 * hit(f, 8)
        else:
            zoom = 1 - 0.38 * exp(-2.6 * v) * cos(3 * PI * v)
            sx = sy = 1 + 0.1 * exp(-4 * v)
    elif sp == beatfx.SP_BOUNCES:
        H1, H2 = (18, 11, 6), (4, 2.8, 1.8, 1)
        if v < 0:
            i = int(u)
            k = u - i
            h = H1[min(i, 2)]
            d = hit(k, 9) * h / 18
        else:
            w = v * 2
            j = int(w)
            k = w - j
            h = H2[min(j, 3)]
            d = hit(k, 9) if j == 0 else hit(k, 9) * 0.3
        hy = -h * 4 * k * (1 - k) + 3 * d
        sy = 1 - 0.16 * d + 0.04 * (1 - d) * sin(PI * k)
        sx = 1 + 0.11 * d
    elif sp == beatfx.SP_PEEK:
        if u < 0.4:
            c = ease(u / 0.4)
            hx, tilt = 7 * c, 3 * c
        elif u < 1.0:
            k = (u - 0.4) / 0.6
            hx, sx, sy, tilt = 7 - 247 * k * k, 1.12, 0.92, -3
        elif v < -1:
            hx = -240
        elif v < 0:
            k = v + 1
            hx, tilt = 240 * (1 - k) ** 2, -4 * (1 - k)
        else:
            w = exp(-3 * v)
            hx = -8 * w * sin(4 * PI * v)
            tilt = 5 * exp(-2.5 * v) * sin(4 * PI * v)
            sx = 1 + 0.08 * w * cos(4 * PI * v)
    elif sp == beatfx.SP_QUAKE:
        if v < 0:
            a = u / beatfx.FX_LEAD
            hx, hy = 5 * a * sin(2 * PI * 6 * u), 2 * a * sin(2 * PI * 7 * u)
            tilt, zoom = 3 * a * sin(2 * PI * 5 * u), 1 + 0.08 * a
        else:
            zoom = 1 + 0.36 * exp(-3.2 * v) * cos(2.4 * PI * v)
            sy = 1 - 0.12 * exp(-6 * v)
    return [hx, hy, tilt, sx, sy, wink, zoom]


def ease(u):
    u = min(1.0, max(0.0, u))
    return u * u * (3 - 2 * u)


def step_side(b, period, move):
    n = math.floor(b / period)
    q = b - n * period
    side = 1.0 if n & 1 else -1.0
    u = (q - (period - move)) / move
    return side if u <= 0 else side * (1 - 2 * ease(u))


class Face:
    def __init__(self, t, seed=1, script=None):
        self.rng = random.Random(seed)
        self.script = list(script or [])   # forced (name, seconds) idle expressions, for previews
        e = EXPR[E_NEUTRAL]
        self.cur = E_NEUTRAL
        self.t_end = t + 8
        self.p = [dict(e[X_L]), dict(e[X_R])]
        self.style, self.pend_style = [ES_OPEN, ES_OPEN], [ES_OPEN, ES_OPEN]
        self.mouth = self.pend_mouth = e[X_MOUTH]
        self.mouth_t0, self.mouth_dx = t - 1, 0.0
        self.c0, self.c1 = list(map(float, e[X_C0])), list(map(float, e[X_C1]))
        self.blinking = self.second_blink = False
        self.blink_t0, self.next_blink = 0.0, t + 2
        self.gx = self.gy = self.tgx = self.tgy = 0.0
        self.next_gaze = t + 1
        self.last_t = t
        self.music, self.seq, self.cheer_t0, self.beat = False, 0, -100.0, 0.0
        self.pose = [0.0, 0.0, 0.0, 1.0, 1.0, 0.0, 1.0]   # hx, hy, tilt, sx, sy, wink, zoom
        self.pose_from, self.pose_t0, self.pose_motion = list(self.pose), 0.0, -1
        self.energy, self.motion = 1.0, MO_NONE
        self.shapes = []

    # ---- building the frame

    def new_shape(self, kind, cx, cy, w, h, c0, c1, alpha):
        if len(self.shapes) >= 32 or alpha <= 0:
            return None
        s = Shape(kind, cx, cy, w, h, c0, c1, int(alpha))
        self.shapes.append(s)
        return s

    def new_circle(self, cx, cy, rad, c, alpha):
        self.new_shape(K_BOX, cx, cy, 2 * rad, 2 * rad, c, c, alpha)

    def new_arc(self, cx, cy, rad, thick, clip, up, c0, c1, alpha):
        ext = 2 * rad + thick
        s = self.new_shape(K_ARC, cx, cy, ext, ext, c0, c1, alpha)
        if s:
            s.r, s.thick, s.clip, s.up = Q(rad), Q(thick), Q(min(clip, rad)), up
        return s

    def add_open_eye(self, side, p, cx, cy, sx, sy, blink, c0, c1, glossy, t):
        w, h = p["w"] * sx, p["h"] * sy
        hb = max(3.0, h * (1 - blink))
        slope = -p["tilt"] if side else p["tilt"]
        lid_y, blid_y = cy - hb / 2 + p["lid"] * hb, cy + hb / 2 - p["blid"] * hb
        for layer in range(3):
            s = self.new_shape(K_BOX, cx, cy, w, hb, c0, c1, GLOW_ALPHA[layer])
            if not s:
                return
            s.grow = GROW[layer] << 8
            s.r = Q(min(p["r"] * min(sx, sy), min(w, hb) / 2))
            if p["lid"] > 0.01:
                s.has_lid, s.lid_y, s.slope = True, Q(lid_y), Q(slope)
            if p["blid"] > 0.01:
                s.has_blid, s.blid_y = True, Q(blid_y)
            if p["smile"] > 0.01:
                rr = w * 0.8
                s.has_smile, s.smile_r = True, Q(rr)
                s.smile_cy = Q(cy + hb / 2 - p["smile"] * hb + rr)

        opn, out = 1 - blink, (1.0 if side else -1.0)
        rad = w * (0.17 if glossy else 0.12)
        rad2 = rad * 0.45
        hx = cx + out * w * 0.18
        top = (lid_y + abs(slope) * rad + slope * (hx - cx) if p["lid"] > 0.01 else cy - hb / 2) + rad + 3
        hy = max(cy - h * 0.2 * opn, top)
        bottom = cy + hb / 2
        if p["blid"] > 0.01:
            bottom = min(bottom, blid_y)
        if p["smile"] > 0.01:
            bottom = min(bottom, cy + hb / 2 - p["smile"] * hb)
        a = int(235 * opn * opn)
        if glossy:
            a = int(a * (0.8 + 0.2 * math.sin(t * 5.0)))
        if hy + rad < bottom - 2:
            self.new_circle(hx, hy, rad, WHITE, a)
            if glossy:
                self.new_circle(hx - out * rad * 1.3, hy + rad * 0.9, rad * 0.3, WHITE, a)
        lx, ly = cx - out * w * 0.16, cy + h * 0.18 * opn
        if ly - rad2 > top - rad and ly + rad2 < bottom - 2:
            self.new_circle(lx, ly, rad2, WHITE, a * 3 // 4)

    def add_arc_eye(self, p, cx, cy, sx, sy, laugh, c0, c1):
        w, h = p["w"] * sx, p["h"] * sy
        rad, thick = w * 0.42, max(7.0, w * 0.24)
        ay = cy + h * 0.3 if laugh else cy - h * 0.3
        for grow, alpha in ((3, 55), (0, 256)):
            s = self.new_arc(cx, ay, rad, thick, rad * 0.9, laugh, c0, c1, alpha)
            if s:
                s.grow = grow << 8

    def add_mouth(self, m, mx, my, c0, c1, a):
        # small, gentle, no glow (as face.c)
        if m == M_SMILE:
            self.new_arc(mx, my - 14, 16, 4.5, 10, False, c0, c1, a)
        elif m == M_GRIN:
            self.new_arc(mx, my - 17, 20, 5, 13, False, c0, c1, a)
        elif m == M_FROWN:
            self.new_arc(mx, my + 13, 15, 4.5, 9, True, c0, c1, a)
        elif m == M_POUT:
            self.new_arc(mx, my + 8, 8, 4.5, 5.5, True, c0, c1, a)
        elif m == M_CAT:
            self.new_arc(mx - 6, my - 3, 6, 4, 6, False, c0, c1, a)
            self.new_arc(mx + 6, my - 3, 6, 4, 6, False, c0, c1, a)
        elif m == M_GASP:   # a small open mouth: a box with only slightly rounded corners
            s = self.new_shape(K_BOX, mx, my + 1, 13, 11, c0, c1, a)
            if s:
                s.r = Q(3.5)
        elif m == M_FLAT:
            self.new_shape(K_BOX, mx, my, 20, 5, c0, c1, a)
        elif m == M_LAUGH:
            s = self.new_shape(K_BOX, mx, my - 5, 26, 24, c0, c1, a)
            if s:
                s.has_lid, s.lid_y = True, s.cy

    def build(self, t, blink):
        e = EXPR[self.cur]
        fx = e[X_FX]
        hx, hy, tilt, psx, psy, wink, _zoom = self.pose
        self.shapes = []
        bob = math.sin(t * 6.2832 / 3.2) * e[X_BOB]
        if fx & FX_BUBBLE:
            bob = math.sin(t * 6.2832 / 5.0) * e[X_BOB]
        if fx & FX_BOUNCE:
            bob -= abs(math.sin(t * 5.0)) * 4
        c0 = [lround(v) for v in self.c0]
        c1 = [lround(v) for v in self.c1]
        ecx, ecy = [0, 0], [0, 0]
        for side in (0, 1):
            p = self.p[side]
            sgn = 1 if side else -1
            ecx[side] = 120 + sgn * EYE_DX + p["dx"] + self.gx + hx
            ecy[side] = EYE_Y + p["dy"] + self.gy + bob + hy + sgn * tilt
            near = EYE_SCALE * (1 + sgn * self.gx * 0.004)
            bl = max(blink, wink) if side else blink
            if self.style[side] == ES_OPEN:
                self.add_open_eye(side, p, ecx[side], ecy[side], near * psx, near * psy, bl, c0, c1,
                                  bool(fx & FX_GLOSSY), t)
            else:
                self.add_arc_eye(p, ecx[side], ecy[side], near * psx, near * psy, self.style[side] == ES_LAUGH, c0, c1)
        if fx & FX_BLUSH:
            for side in (0, 1):
                sgn = 1 if side else -1
                self.new_shape(K_BOX, ecx[side] + sgn * 16, EYE_Y + 43 + self.gy * 0.5 + bob + hy + sgn * tilt,
                               26, 11, PINK, PINK, 140)
        mx, my = 120 + self.mouth_dx + self.gx * 0.7 + hx, MOUTH_Y + self.gy * 0.6 + bob + hy * 0.9
        fade = (t - self.mouth_t0) / 0.25
        self.add_mouth(self.mouth, mx, my, c0, c1, 256 if fade >= 1 else int(256 * fade))
        if fx & FX_TEAR:
            u = math.fmod(t, 1.8) / 1.8
            a = 1 if u < 0.75 else (1 - u) / 0.25
            self.new_shape(K_TEAR, ecx[1] + 14, EYE_Y + 30 + u * 16, 9, 13, (160, 215, 255), (60, 140, 255), int(230 * a))
        if fx & FX_BUBBLE:
            for k in range(2):
                u = math.fmod(t / 3.0 + k * 0.5, 1.0)
                a = u / 0.2 if u < 0.2 else (1 - u) / 0.3 if u > 0.7 else 1
                self.new_circle(ecx[1] + 34 + 8 * u + 3 * math.sin(u * 6.2832), EYE_Y - 28 - 22 * u,
                                2.5 + 3.5 * u, (170, 200, 255), int(150 * a))

    # ---- dancing

    def dance_pose(self, motion, t):
        PI = math.pi
        hx = hy = tilt = wink = 0.0
        sx = sy = 1.0
        b = self.beat
        n = math.floor(b)
        p = b - n
        if motion == MO_CHEER:
            u = t - self.cheer_t0
            k = abs(math.sin(u * PI * 2.5))
            hy, sy, sx = -11 * k, 0.9 + 0.1 * k, 1.08 - 0.08 * k
            hx, tilt = 5 * math.sin(u * PI * 1.25), 4 * math.sin(u * PI * 1.25)
        elif motion == MO_POP:
            k, land = math.sin(PI * p), hit(p, 9)
            hy, sy, sx = -10 * k + 2 * land, 1 - 0.12 * land + 0.04 * k, 1 + 0.08 * land - 0.03 * k
            hx, tilt = 7 * step_side(b, 2, 0.5), 3 * step_side(b, 2, 0.5)
        elif motion == MO_ROCK:
            d = hit(p, 7) * (0.75 if n & 1 else 1.0)
            hy, sy, sx = 14 * d - 4, 1 - 0.15 * d, 1 + 0.07 * d
            hx, tilt = 3 * step_side(b, 4, 0.5), 4 * step_side(b, 2, 0.3)
        elif motion == MO_HIPHOP:
            d, s = hit(p, 6) * (1.0 if n & 1 else 0.55), step_side(b, 2, 0.35)
            hy, sx, hx, tilt = 10 * d - 2, 1 + 0.04 * d, 7 * s, 5 * s
        elif motion == MO_EDM:
            d = hit(p, 9)
            sx = sy = 1 + 0.2 * d
            hy, hx = -4 * d, 6 * step_side(b, 1, 0.25)
        elif motion == MO_BALLAD:
            s = step_side(b, 2, 1.6)
            hx, tilt, hy = 9 * s, 5 * s, 1.5 * hit(p, 3) - 0.5
        elif motion == MO_JAZZ:
            d = hit(p, 8) + (0.6 * hit(p - 0.667, 8) if p >= 0.667 else 0)
            s = step_side(b, 2, 0.6)
            hy, hx, tilt = 5 * d - 1, 5 * s, 4 * s
            if (n & 3) == 3:
                wink = math.sin(PI * p)
        elif motion == MO_CLASSIC:
            q, s = math.fmod(b, 3.0), step_side(b, 3, 2.2)
            hx, tilt, hy = 7 * s, 4 * s, 3 * hit(q, 2.5) - 1
            sx = sy = 1 + 0.03 * hit(q, 2)
        elif motion == MO_GROOVE:
            d, s = hit(p, 7), step_side(b, 2, 0.3)
            hy, sy, hx, tilt = 7 * d - 1.5, 1 - 0.05 * d, 5 * s, 2.5 * s
        elif motion == MO_BOUNCE:
            k, land = math.sin(PI * p), hit(p, 8)
            hy, sy, sx = -14 * k + 3 * land, 1 - 0.22 * land + 0.08 * k, 1 + 0.16 * land - 0.05 * k
        elif motion == MO_BOX:
            CX, CY = (-1, 1, 1, -1), (-1, -1, 1, 1)
            i, j = n & 3, (n + 1) & 3
            u = ease((p - 0.65) / 0.35)
            x, y = CX[i] + (CX[j] - CX[i]) * u, CY[i] + (CY[j] - CY[i]) * u
            hx, hy, sy, tilt = 9 * x, 5 * y, 1 - 0.06 * hit(p, 9), 2 * x
        elif motion == MO_SHAKE:
            side, d = (1.0 if n & 1 else -1.0), hit(p, 5)
            hx, tilt, hy = 10 * side * d, -3 * side * d, 1.5 * d
        elif motion == MO_HEART:
            d = hit(p, 10) + (0.65 * hit(p - 0.22, 10) if p >= 0.22 else 0)
            sx = sy = 1 + 0.13 * d
            hy = -2 * d
        elif motion == MO_SPIN:
            q = math.fmod(b, 4.0)
            if q >= 3:
                u = q - 3
                sx = max(0.1, abs(math.cos(PI * u)))
                hx, hy = 7 * math.sin(2 * PI * u), -6 * math.sin(PI * u)
            else:
                hy, sy = -6 * math.sin(PI * p) + 2 * hit(p, 8), 1 - 0.08 * hit(p, 8)
        elif motion == MO_SIDEHOP:
            land = hit(p, 9)
            hx, hy = 11 * math.cos(PI * b), -11 * math.sin(PI * p) + 2 * land
            tilt, sy, sx = -4 * math.sin(PI * b), 1 - 0.1 * land, 1 + 0.06 * land
        return [hx, hy, tilt, sx, sy, wink, 1.0]

    # ---- animation

    def frand(self, a, b):
        return a + (b - a) * self.rng.random()

    def start_blink(self, t, twice):
        if self.blinking:
            return
        self.blinking, self.blink_t0, self.second_blink = True, t, twice

    def pending(self):
        return self.style != self.pend_style or self.mouth != self.pend_mouth

    def blink_amount(self, t):
        if not self.blinking:
            return 0.0
        u = t - self.blink_t0
        if u < 0.07:
            return u / 0.07
        if self.pending():
            if self.mouth != self.pend_mouth:
                self.mouth_t0 = t
            self.style = list(self.pend_style)
            self.mouth = self.pend_mouth
        if u < 0.11:
            return 1.0
        if u < 0.20:
            return 1 - (u - 0.11) / 0.09
        if self.second_blink:
            self.second_blink, self.blink_t0 = False, t
            return 0.0
        self.blinking = False
        return 0.0

    def set_expr(self, t, nxt, dur):
        self.cur = nxt
        self.t_end = t + dur
        e = EXPR[nxt]
        self.pend_style = [e[X_SL], e[X_SR]]
        self.pend_mouth = e[X_MOUTH]
        if self.pending() or self.frand(0, 1) < 0.5:
            self.start_blink(t, False)

    def pick_next(self, t, hour):
        if self.script:
            name, dur = self.script.pop(0)
            self.set_expr(t, NAMES.index(name), dur)
            return
        nxt = E_NEUTRAL
        if self.cur == E_NEUTRAL or self.frand(0, 1) >= 0.45:
            night = hour >= 23 or 0 <= hour < 6
            w = [0 if i == self.cur else EXPR[i][X_WEIGHT] * (4 if night and i in (E_SLEEPY, E_ASLEEP) else 1)
                 for i in range(len(EXPR))]
            pick = int(self.frand(0, sum(w)))
            for i, wi in enumerate(w):
                pick -= wi
                if pick < 0:
                    nxt = i
                    break
        self.set_expr(t, nxt, self.frand(EXPR[nxt][X_MIN], EXPR[nxt][X_MAX]))

    def step(self, t, hour=12, music=None):
        """music: None, or dict(playing, style, beat, seq) like face_music_t."""
        dt = max(0.0, min(0.25, t - self.last_t))
        self.last_t = t
        if music and music["playing"]:
            self.beat = music["beat"]
            if music["seq"] != self.seq:
                self.seq, self.cheer_t0 = music["seq"], t
            st = music["style"] if music["style"] < len(DANCE) else STYLE_GROOVE
            want = E_CHEER if t - self.cheer_t0 < CHEER_S else DANCE[st]
            d = music.get("dance", 0)
            self.motion = EXPR[want][X_MOTION] if want == E_CHEER or not d else DANCE_MOTION[d]
            if want != E_CHEER:
                want = next((i for i in range(E_CHEER + 1, len(EXPR)) if EXPR[i][X_MOTION] == self.motion), want)
            if self.cur != want or not self.music:
                self.set_expr(t, want, 0)
            self.music = True
        elif self.music:
            self.music = False
            self.set_expr(t, E_NEUTRAL, self.frand(EXPR[E_NEUTRAL][X_MIN], EXPR[E_NEUTRAL][X_MAX]))
        elif t >= self.t_end:
            self.pick_next(t, hour)
        e = EXPR[self.cur]
        if self.pending():
            self.start_blink(t, False)
        if not self.blinking and t >= self.next_blink:
            self.start_blink(t, self.frand(0, 1) < 0.18)
            self.next_blink = t + self.frand(1.8, 5.5)
        if t >= self.next_gaze:
            g = e[X_GAZE]
            self.tgx, self.tgy = self.frand(-g, g), self.frand(-g * 0.35, g * 0.35)
            if self.frand(0, 1) < 0.3:
                self.tgx = self.tgy = 0.0
            if e[X_MOTION] == MO_WATCH:
                self.tgy += 6
            self.next_gaze = t + self.frand(0.7, 3.0)
        kg, ke, kp = dt / (dt + 0.05), dt / (dt + 0.09), dt / (dt + 0.04)
        motion = self.motion if self.music else e[X_MOTION]
        kc = dt / (dt + (0.06 if motion == MO_EDM else 0.25))
        self.gx += (self.tgx - self.gx) * kg
        self.gy += (self.tgy - self.gy) * kg
        self.mouth_dx += (e[X_MDX] - self.mouth_dx) * ke
        for side in (0, 1):
            T = dict(e[X_R] if side else e[X_L])
            if e[X_FX] & FX_DOZE:
                T["lid"] += 0.08 * math.sin(t * 1.1)
                if math.fmod(t, 7.0) > 5.6:
                    T["lid"] = 0.92
            P = self.p[side]
            for f in FIELDS:
                P[f] += (T[f] - P[f]) * ke
        tc0, tc1 = e[X_C0], e[X_C1]
        if motion == MO_EDM:
            tc0, tc1 = EDM_PAL[math.floor(self.beat) & 3]
        for i in range(3):
            self.c0[i] += (tc0[i] - self.c0[i]) * kc
            self.c1[i] += (tc1[i] - self.c1[i]) * kc
        want_e = 1.0
        if self.music and self.cur != E_CHEER and music:
            want_e = ENERGY[music["style"] if music["style"] < len(ENERGY) else STYLE_GROOVE]
            if music.get("bpm", 0) > 0:
                want_e *= min(1.2, max(0.85, 0.85 + (music["bpm"] - 90) / 200))
        self.energy += (want_e - self.energy) * (dt / (dt + 0.5)) if dt > 0 else 0
        want = self.dance_pose(motion, t)
        E = self.energy
        want = [want[0] * E, want[1] * E, want[2] * E, 1 + (want[3] - 1) * E, 1 + (want[4] - 1) * E, want[5], 1.0]
        if self.music and self.cur != E_CHEER and motion != MO_NONE and music:
            sp, su = beatfx.fx_special(self.beat, music["seq"], music["style"])
            if sp != beatfx.SP_NONE:
                q = special_pose(sp, su)
                w = min(ease(su / 0.3), ease((beatfx.FX_SPECIAL - su) / 0.4))
                want = [a + (b - a) * w for a, b in zip(want, q)]
        if motion != self.pose_motion:
            self.pose_from, self.pose_t0, self.pose_motion = list(self.pose), t, motion
        u = ease((t - self.pose_t0) / 0.35)
        self.pose = [a + (b - a) * u for a, b in zip(self.pose_from, want)]
        self.build(t, self.blink_amount(t))
        self.place_shapes()

    def place(self, x0, y0, w, h):
        """face_place(): the face's box on screen; it is scaled to fit."""
        PX[0], PX[1] = x0, x0 + w
        PY[0], PY[1] = y0, y0 + h
        sc = h / FACE_PANEL_H if h < FACE_PANEL_H else min(1.2, max(1.0, (h - 10) / FACE_PANEL_H))
        sc = min(sc, w / FACE_DESIGN_W)
        self.scale = lround(sc * 256)

    def place_shapes(self):
        zoom = self.pose[6] if self.pose[6] > 0.05 else 1.0
        k = lround(getattr(self, "scale", 256) * zoom)
        if k == 256 and PX[0] + PX[1] == 240 and PY[0] == 0 and PY[1] == FACE_PANEL_H:
            return
        XD, XS, YD, YS = Q(120), Q((PX[0] + PX[1]) / 2), Q(FACE_PANEL_H / 2), Q((PY[0] + PY[1]) / 2)
        sx = lambda v: XS + cdiv((v - XD) * k, 256)
        sy = lambda v: YS + cdiv((v - YD) * k, 256)
        sz = lambda v: cdiv(v * k, 256)
        for sh in self.shapes:
            sh.cx = sx(sh.cx)
            sh.cy, sh.lid_y, sh.blid_y, sh.smile_cy = sy(sh.cy), sy(sh.lid_y), sy(sh.blid_y), sy(sh.smile_cy)
            for a in ("w", "h", "r", "thick", "clip", "grow", "smile_r"):
                setattr(sh, a, sz(getattr(sh, a)))

    def render(self, px):
        for s in self.shapes:
            render_shape(px, s)
