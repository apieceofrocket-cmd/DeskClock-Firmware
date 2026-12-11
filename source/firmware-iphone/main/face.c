// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

// Animated robot face (see face.h).
//
// Two glowing eyes with white catch-lights and a small mouth, all in the eye colour.
// Idle it moves through expressions (EXPR). While music plays it dances: each style of music
// (media.h) has a "motion" that moves, squashes and tilts the face on the beat.
// An eye is either open (a rounded box that can have a slanted top lid, a flat bottom lid and a
// round cut from below for a happy crescent) or closed into an arc: "^" (laughing) or "‿" (calm).
// Shapes are rasterized with 4 sub-rows per pixel row and fractional span ends, in integer
// fixed point (Q8 = 1/256 px): the ESP32-C2 has no FPU, so per-pixel work stays integer.
// Glow = the same shape drawn again, grown and faint, underneath.
//
// tools/face_sim.py mirrors this file in Python (used by preview_ui.py). Keep them in step.

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include "esp_random.h"

#include "board.h"
#include "lcd.h"
#include "media.h"
#include "settings.h"
#include "face.h"
#include "beatfx.h"

// The style / dance counts are written out in several headers: keep them in step.
_Static_assert(FACE_STYLES == STYLE_COUNT && STYLES == STYLE_COUNT, "style count differs between headers");

#define EYE_Y     58     // eye centre row
#define EYE_DX    52     // eye centre distance from the screen centre
#define EYE_SCALE 1.15f  // eye size relative to the EXPR table
#define MOUTH_Y   113    // mouth centre row
#define VIVID     320    // colour saturation boost, 256 = none (the panel looks pale otherwise)
#define CHEER_S   2.8    // how long the face cheers when a track starts

enum { K_BOX, K_TEAR, K_ARC };                  // shape kinds
enum { ES_OPEN, ES_LAUGH, ES_CALM };            // eye styles: open, "^" arc, "‿" arc
enum { M_NONE, M_SMILE, M_GRIN, M_LAUGH, M_GASP, M_CAT, M_FLAT, M_FROWN, M_POUT };
enum { FX_BLUSH = 1, FX_TEAR = 2, FX_BUBBLE = 4, FX_BOUNCE = 8, FX_GLOSSY = 16, FX_DOZE = 32 };
enum {
    MO_NONE, MO_CHEER, MO_POP, MO_ROCK, MO_HIPHOP, MO_EDM, MO_BALLAD, MO_JAZZ, MO_CLASSIC, MO_GROOVE, MO_WATCH,
    MO_BOUNCE, MO_BOX, MO_SHAKE, MO_HEART, MO_SPIN, MO_SIDEHOP,
};

// Dance ids of the app (settings.h dance_map): 0 = the style's own, 1..8 the style dances,
// 9..14 the extra ones, 15 = no dance (the face only keeps its look).
static const uint8_t DANCE_MOTION[DANCE_COUNT] = {
    MO_NONE, MO_POP, MO_ROCK, MO_HIPHOP, MO_EDM, MO_BALLAD, MO_JAZZ, MO_CLASSIC, MO_GROOVE,
    MO_BOUNCE, MO_BOX, MO_SHAKE, MO_HEART, MO_SPIN, MO_SIDEHOP, MO_NONE,
};

// How big the moves are for each style of music (media.h STYLE_*): calm music sways a little,
// upbeat music moves a lot. Whatever dance the user picked, the music sets its size.
static const float ENERGY[STYLE_COUNT] = {
    [STYLE_POP] = 1.15f, [STYLE_ROCK] = 1.35f, [STYLE_HIPHOP] = 1.0f, [STYLE_EDM] = 1.3f,
    [STYLE_BALLAD] = 0.45f, [STYLE_JAZZ] = 0.7f, [STYLE_CLASSICAL] = 0.5f, [STYLE_GROOVE] = 0.85f,
    [STYLE_VIDEO] = 0.5f,
};
#define REACT_SURPRISE_S 1.1    // a notification: curious this long ...
#define REACT_S          3.4    // ... then pleased until this long after it came in

// One eye. w/h/r in px; lid = top lid cut (fraction of h); tilt = lid slope, + = inner corner
// lower, - = outer corner lower (sad); smile = how far a round cut from below reaches up
// (fraction of h, happy crescent); blid = bottom lid cut (fraction of h).
typedef struct { float dx, dy, w, h, r, lid, tilt, smile, blid; } eye_t;
#define EYE_N 9   // face_step() eases an eye as an array of this many floats
_Static_assert(sizeof(eye_t) == EYE_N * sizeof(float), "eye_t must be EYE_N floats");

typedef struct {
    uint8_t style_l, style_r;
    eye_t l, r;
    uint8_t c0[3], c1[3];   // colour gradient, top -> bottom
    uint8_t mouth;
    float mouth_dx;         // mouth offset from the centre, px
    uint8_t fx;
    float gaze;             // how far the eyes wander, px
    float bob;              // breathing, px
    uint8_t weight;         // how often it is picked when idle (0 = music only)
    float min_s, max_s;     // how long it lasts, s
    uint8_t motion;         // MO_*: how it moves to the beat
} expr_t;

#define EYE(dx, dy, w, h, r, lid, tilt, smile, blid) {dx, dy, w, h, r, lid, tilt, smile, blid}
#define EYE_ROUND EYE(0, 0, 50, 62, 22, 0, 0, 0, 0)
#define EYE_ARC   EYE(0, 0, 54, 50, 22, 0, 0, 0, 0)

enum {
    E_NEUTRAL, E_HAPPY, E_LAUGH, E_CALM, E_SLEEPY, E_ASLEEP, E_ANGRY, E_SAD,
    E_CURIOUS, E_PLAYFUL, E_SHY, E_BORED, E_SPARKLY, E_SMUG, E_INNOCENT,
    E_CHEER, E_POP, E_ROCK, E_HIPHOP, E_EDM, E_BALLAD, E_JAZZ, E_CLASSIC, E_GROOVE,   // music
    E_JELLY, E_BOXSTEP, E_SHAKE, E_HEART, E_SPIN, E_HOP, E_WATCH,
    E_COUNT
};

static const expr_t EXPR[E_COUNT] = {
    [E_NEUTRAL]   = {ES_OPEN, ES_OPEN, EYE_ROUND, EYE_ROUND,
                     {255, 232, 40}, {255, 175, 0}, M_SMILE, 0, 0, 14, 1.5f, 6, 15, 30},
    [E_HAPPY]     = {ES_OPEN, ES_OPEN, EYE(0, -2, 56, 52, 26, 0, 0, 0.5f, 0), EYE(0, -2, 56, 52, 26, 0, 0, 0.5f, 0),
                     {255, 220, 0}, {255, 120, 0}, M_GRIN, 0, FX_BLUSH, 4, 3, 4, 8, 15},
    [E_LAUGH]     = {ES_LAUGH, ES_LAUGH, EYE_ARC, EYE_ARC,
                     {255, 175, 30}, {255, 70, 70}, M_LAUGH, 0, FX_BLUSH | FX_BOUNCE, 0, 0, 3, 5, 9},
    [E_CALM]      = {ES_CALM, ES_CALM, EYE(0, 4, 54, 50, 22, 0, 0, 0, 0), EYE(0, 4, 54, 50, 22, 0, 0, 0, 0),
                     {80, 255, 190}, {0, 185, 150}, M_SMILE, 0, FX_BLUSH, 0, 2.5f, 3, 8, 14},
    [E_SLEEPY]    = {ES_OPEN, ES_OPEN, EYE(0, 4, 54, 58, 22, 0.6f, 0, 0, 0.05f), EYE(0, 4, 54, 58, 22, 0.6f, 0, 0, 0.05f),
                     {190, 140, 255}, {120, 60, 255}, M_FLAT, 0, FX_DOZE, 2, 2, 3, 12, 20},
    [E_ASLEEP]    = {ES_CALM, ES_CALM, EYE(0, 8, 50, 50, 22, 0, 0, 0, 0), EYE(0, 8, 50, 50, 22, 0, 0, 0, 0),
                     {150, 125, 255}, {80, 55, 235}, M_FLAT, 0, FX_BUBBLE, 0, 3, 2, 12, 22},
    [E_ANGRY]     = {ES_OPEN, ES_OPEN, EYE(0, 4, 46, 50, 18, 0.17f, 0.26f, 0, 0), EYE(0, 4, 46, 50, 18, 0.17f, 0.26f, 0, 0),
                     {255, 200, 110}, {255, 150, 60}, M_POUT, 0, FX_BLUSH, 3, 1, 2, 4, 7},
    [E_SAD]       = {ES_OPEN, ES_OPEN, EYE(0, 4, 48, 56, 22, 0.28f, -0.45f, 0, 0), EYE(0, 4, 48, 56, 22, 0.28f, -0.45f, 0, 0),
                     {90, 150, 255}, {40, 70, 230}, M_FROWN, 0, FX_TEAR, 2, 1, 2, 8, 14},
    [E_CURIOUS]   = {ES_OPEN, ES_OPEN, EYE(-2, 4, 48, 40, 18, 0.15f, 0, 0, 0.1f), EYE(0, -4, 56, 68, 20, 0, 0, 0, 0),
                     {100, 255, 150}, {0, 200, 110}, M_GASP, 6, 0, 10, 1, 3, 8, 14},
    [E_PLAYFUL]   = {ES_LAUGH, ES_OPEN, EYE_ARC, EYE_ROUND,
                     {255, 110, 235}, {170, 60, 255}, M_SMILE, 4, FX_BLUSH, 3, 1.5f, 3, 5, 9},
    [E_SHY]       = {ES_OPEN, ES_OPEN, EYE(0, 10, 48, 52, 19, 0.1f, 0, 0, 0), EYE(0, 10, 48, 52, 19, 0.1f, 0, 0, 0),
                     {255, 170, 110}, {255, 90, 130}, M_SMILE, 0, FX_BLUSH, 3, 1, 2, 8, 14},
    [E_BORED]     = {ES_OPEN, ES_OPEN, EYE(0, 0, 56, 60, 22, 0.5f, 0, 0, 0.08f), EYE(0, 0, 56, 60, 22, 0.5f, 0, 0, 0.08f),
                     {120, 215, 225}, {50, 130, 170}, M_FLAT, 0, 0, 16, 0.5f, 2, 10, 18},
    [E_SPARKLY]   = {ES_OPEN, ES_OPEN, EYE(0, -2, 56, 64, 19, 0, 0, 0, 0), EYE(0, -2, 56, 64, 19, 0, 0, 0, 0),
                     {255, 150, 220}, {150, 90, 255}, M_GRIN, 0, FX_GLOSSY | FX_BOUNCE, 2, 0, 3, 5, 9},
    [E_SMUG]      = {ES_OPEN, ES_OPEN, EYE(0, 2, 54, 52, 22, 0.12f, 0, 0, 0.35f), EYE(0, 2, 54, 52, 22, 0.12f, 0, 0, 0.35f),
                     {200, 255, 60}, {90, 200, 0}, M_CAT, 0, 0, 6, 1.5f, 3, 6, 11},
    [E_INNOCENT]  = {ES_OPEN, ES_OPEN, EYE(0, -6, 50, 60, 18, 0, 0, 0, 0), EYE(0, -6, 50, 60, 18, 0, 0, 0, 0),
                     {80, 240, 255}, {0, 150, 220}, M_SMILE, 0, 0, 5, 1, 2, 6, 10},

    // ---- music (never picked when idle): one look per dance, never crescent or arc eyes
    [E_CHEER    ] = {ES_OPEN, ES_OPEN, EYE(0, -2, 52, 58, 18, 0, 0, 0, 0), EYE(0, -2, 52, 58, 18, 0, 0, 0, 0),
                     {255, 225, 70}, {255, 150, 40}, M_LAUGH, 0, FX_BLUSH | FX_GLOSSY, 0, 0, 0, 0, 0, MO_CHEER},
    [E_POP      ] = {ES_OPEN, ES_OPEN, EYE(0, -2, 50, 60, 19, 0, 0, 0, 0), EYE(0, -2, 50, 60, 19, 0, 0, 0, 0),
                     {255, 225, 70}, {255, 150, 40}, M_GRIN, 0, FX_BLUSH | FX_GLOSSY, 0, 0, 0, 0, 0, MO_POP},
    [E_ROCK     ] = {ES_OPEN, ES_OPEN, EYE(0, -2, 54, 62, 18, 0, 0, 0, 0), EYE(0, -2, 54, 62, 18, 0, 0, 0, 0),
                     {200, 130, 255}, {110, 60, 255}, M_LAUGH, 0, FX_GLOSSY, 0, 0, 0, 0, 0, MO_ROCK},
    [E_HIPHOP   ] = {ES_OPEN, ES_OPEN, EYE(0, 0, 62, 30, 10, 0, 0, 0, 0), EYE(0, 0, 62, 30, 10, 0, 0, 0, 0),
                     {150, 255, 90}, {0, 200, 150}, M_SMILE, 6, 0, 0, 0, 0, 0, 0, MO_HIPHOP},
    [E_EDM      ] = {ES_OPEN, ES_OPEN, EYE(0, -2, 56, 56, 14, 0, 0, 0, 0), EYE(0, -2, 56, 56, 14, 0, 0, 0, 0),
                     {0, 230, 255}, {0, 110, 255}, M_GRIN, 0, FX_GLOSSY, 0, 0, 0, 0, 0, MO_EDM},
    [E_BALLAD   ] = {ES_OPEN, ES_OPEN, EYE(0, 4, 52, 54, 20, 0.45f, 0, 0, 0), EYE(0, 4, 52, 54, 20, 0.45f, 0, 0, 0),
                     {255, 170, 210}, {190, 130, 255}, M_SMILE, 0, FX_BLUSH, 0, 0, 0, 0, 0, MO_BALLAD},
    [E_JAZZ     ] = {ES_OPEN, ES_OPEN, EYE(0, 0, 52, 56, 20, 0.32f, 0, 0, 0), EYE(0, 0, 52, 56, 20, 0.32f, 0, 0, 0),
                     {255, 215, 110}, {230, 150, 60}, M_SMILE, -5, 0, 0, 0, 0, 0, 0, MO_JAZZ},
    [E_CLASSIC  ] = {ES_OPEN, ES_OPEN, EYE(0, -2, 40, 60, 16, 0.12f, 0, 0, 0), EYE(0, -2, 40, 60, 16, 0.12f, 0, 0, 0),
                     {210, 235, 255}, {130, 170, 255}, M_SMILE, 0, 0, 0, 0, 0, 0, 0, MO_CLASSIC},
    [E_GROOVE   ] = {ES_OPEN, ES_OPEN, EYE(0, 0, 50, 62, 22, 0, 0, 0, 0), EYE(0, 0, 50, 62, 22, 0, 0, 0, 0),
                     {255, 232, 40}, {255, 175, 0}, M_SMILE, 0, 0, 0, 0, 0, 0, 0, MO_GROOVE},
    [E_JELLY    ] = {ES_OPEN, ES_OPEN, EYE(0, 2, 60, 44, 18, 0, 0, 0, 0), EYE(0, 2, 60, 44, 18, 0, 0, 0, 0),
                     {130, 255, 190}, {0, 210, 150}, M_GRIN, 0, FX_BLUSH, 0, 0, 0, 0, 0, MO_BOUNCE},
    [E_BOXSTEP  ] = {ES_OPEN, ES_OPEN, EYE(0, 0, 46, 46, 10, 0, 0, 0, 0), EYE(0, 0, 46, 46, 10, 0, 0, 0, 0),
                     {120, 200, 255}, {80, 110, 255}, M_GASP, 0, 0, 0, 0, 0, 0, 0, MO_BOX},
    [E_SHAKE    ] = {ES_OPEN, ES_OPEN, EYE(0, 2, 38, 44, 15, 0, 0, 0, 0), EYE(0, 2, 38, 44, 15, 0, 0, 0, 0),
                     {255, 205, 150}, {255, 160, 110}, M_POUT, 0, FX_BLUSH, 0, 0, 0, 0, 0, MO_SHAKE},
    [E_HEART    ] = {ES_OPEN, ES_OPEN, EYE(0, -2, 50, 58, 19, 0, 0, 0, 0), EYE(0, -2, 50, 58, 19, 0, 0, 0, 0),
                     {255, 150, 205}, {235, 90, 195}, M_SMILE, 0, FX_BLUSH | FX_GLOSSY, 0, 0, 0, 0, 0, MO_HEART},
    [E_SPIN     ] = {ES_OPEN, ES_OPEN, EYE(-2, 2, 42, 48, 16, 0, 0, 0, 0), EYE(0, -3, 52, 62, 19, 0, 0, 0, 0),
                     {175, 150, 255}, {80, 200, 255}, M_GASP, 4, 0, 0, 0, 0, 0, 0, MO_SPIN},
    [E_HOP      ] = {ES_OPEN, ES_OPEN, EYE(0, 0, 44, 52, 18, 0, 0, 0, 0.12f), EYE(0, 0, 44, 52, 18, 0, 0, 0, 0.12f),
                     {230, 255, 120}, {150, 220, 60}, M_CAT, 0, 0, 0, 0, 0, 0, 0, MO_SIDEHOP},
    [E_WATCH    ] = {ES_OPEN, ES_OPEN, EYE(0, 2, 52, 62, 22, 0, 0, 0, 0), EYE(0, 2, 52, 62, 22, 0, 0, 0, 0),
                     {210, 240, 255}, {80, 170, 255}, M_GASP, 0, 0, 6, 0, 0, 0, 0, MO_WATCH},
};

// Expression for each style of music (media.h STYLE_*)
static const uint8_t DANCE[STYLE_COUNT] = {
    [STYLE_POP] = E_POP, [STYLE_ROCK] = E_ROCK, [STYLE_HIPHOP] = E_HIPHOP, [STYLE_EDM] = E_EDM,
    [STYLE_BALLAD] = E_BALLAD, [STYLE_JAZZ] = E_JAZZ, [STYLE_CLASSICAL] = E_CLASSIC, [STYLE_GROOVE] = E_GROOVE,
    [STYLE_VIDEO] = E_WATCH,
};

// EDM: the colour changes on every beat
static const uint8_t EDM_PAL[4][2][3] = {
    {{0, 230, 255}, {0, 110, 255}}, {{255, 80, 220}, {150, 60, 255}},
    {{255, 230, 0}, {255, 120, 0}}, {{80, 255, 120}, {0, 190, 160}},
};

// ---------------------------------------------------------------- shapes (Q8 fixed point)

typedef struct {
    uint8_t kind;
    int32_t cx, cy, w, h, r;    // box: size and corner radius; arc: bounds, centre-line radius
    int32_t lid_y, slope;       // box: keep y >= lid_y + slope * (x - cx) / 256
    int32_t blid_y;             // box: keep y <= blid_y
    int32_t smile_cy, smile_r;  // box: cut away this circle
    uint8_t has_lid, has_blid, has_smile;
    int32_t thick, clip;        // arc: stroke width, where the centre line ends (|x - cx|)
    uint8_t up;                 // arc: 1 = upper half, 0 = lower half
    int32_t grow;               // glow layers: the shape grown by this much
    uint16_t alpha;             // 0..256
    uint8_t c0[3], c1[3];
} shape_t;

#define MAX_SHAPES 32
#define MAXI 4

static shape_t s_sh[MAX_SHAPES];
static int s_nsh;
static int s_px0, s_px1 = 240;              // the face's box on screen
static int s_py0, s_py1 = FACE_DESIGN_H;
static int32_t s_scale = 256;               // Q8 size relative to the design

static inline int32_t Q(float v) { return (int32_t)lroundf(v * 256.0f); }

static uint32_t isqrt32(uint32_t n)
{
    uint32_t res = 0, bit = 1u << 30;
    while (bit > n) bit >>= 2;
    while (bit) {
        if (n >= res + bit) { n -= res + bit; res = (res >> 1) + bit; }
        else res >>= 1;
        bit >>= 2;
    }
    return res;
}

// sqrt(a^2 - b^2) for |b| <= a
static inline int32_t sqrt_diff(int32_t a, int32_t b) { return (int32_t)isqrt32((uint32_t)(a * a - b * b)); }

static int add_iv(int32_t iv[MAXI][2], int n, int32_t a, int32_t b)
{
    if (b > a && n < MAXI) { iv[n][0] = a; iv[n][1] = b; n++; }
    return n;
}

// Sort (at most MAXI) intervals and merge the overlapping ones.
static int merge_iv(int32_t iv[MAXI][2], int n)
{
    for (int i = 1; i < n; i++) {
        for (int j = i; j > 0 && iv[j][0] < iv[j - 1][0]; j--) {
            int32_t a = iv[j][0], b = iv[j][1];
            iv[j][0] = iv[j - 1][0]; iv[j][1] = iv[j - 1][1];
            iv[j - 1][0] = a; iv[j - 1][1] = b;
        }
    }
    int m = 0;
    for (int i = 0; i < n; i++) {
        if (m && iv[i][0] <= iv[m - 1][1]) {
            if (iv[i][1] > iv[m - 1][1]) iv[m - 1][1] = iv[i][1];
        } else {
            iv[m][0] = iv[i][0]; iv[m][1] = iv[i][1]; m++;
        }
    }
    return m;
}

// Horizontal spans of shape s on sub-row y (Q8). Returns how many.
static int spans(const shape_t *s, int32_t y, int32_t iv[MAXI][2])
{
    int32_t e = s->grow, dy = y - s->cy;
    switch (s->kind) {
    case K_BOX: {
        int32_t hw = s->w / 2 + e, hh = s->h / 2 + e, r = s->r + e;
        if (r > hw) r = hw;
        if (r > hh) r = hh;
        int32_t ady = abs(dy);
        if (ady >= hh) return 0;
        int32_t ext = hw;
        if (ady > hh - r) ext = hw - r + sqrt_diff(r, ady - (hh - r));
        int32_t a = s->cx - ext, b = s->cx + ext;
        if (s->has_blid && y > s->blid_y + e) return 0;
        if (s->has_lid) {
            int32_t ly = s->lid_y - e;
            if (s->slope == 0) {
                if (y < ly) return 0;
            } else {
                int32_t xb = s->cx + ((y - ly) << 8) / s->slope;
                if (s->slope > 0) { if (xb < b) b = xb; }
                else { if (xb > a) a = xb; }
            }
        }
        if (b <= a) return 0;
        if (s->has_smile) {
            int32_t sr = s->smile_r - e, dc = y - s->smile_cy;
            if (sr > 0 && abs(dc) < sr) {
                int32_t sx = sqrt_diff(sr, dc);
                int32_t ca = s->cx - sx, cb = s->cx + sx;
                int n = add_iv(iv, 0, a, ca < b ? ca : b);
                return add_iv(iv, n, cb > a ? cb : a, b);
            }
        }
        return add_iv(iv, 0, a, b);
    }
    case K_TEAR: {
        int32_t W = s->w + 2 * e, H = s->h + 2 * e, rr = W / 2;
        int32_t top = s->cy - H / 2, ccy = s->cy + H / 2 - rr;
        if (y < top || y >= ccy + rr) return 0;
        int32_t hw;
        if (y >= ccy) {
            hw = sqrt_diff(rr, y - ccy);
        } else {
            int32_t den = (ccy - top) >> 4;
            hw = den > 0 ? rr * ((y - top) >> 4) / den : rr;
        }
        return add_iv(iv, 0, s->cx - hw, s->cx + hw);
    }
    case K_ARC: {
        // Half ring of centre-line radius r, cut off radially where the centre line reaches
        // |x - cx| = clip, with round caps on the cut ends.
        int32_t half = s->thick / 2 + e, ro = s->r + half, ri = s->r - half;
        int32_t xe = s->clip, ye = sqrt_diff(s->r, xe);
        int32_t into = s->up ? -dy : dy;     // >= 0 on the kept side
        int n = 0;
        if (into >= 0 && into < ro) {
            int32_t xo = sqrt_diff(ro, dy), xi = (ri > 0 && into < ri) ? sqrt_diff(ri, dy) : 0;
            if (ye > 0 && xo > into * xe / ye) xo = into * xe / ye;   // inside the kept angle
            if (xi < xo) {
                n = add_iv(iv, n, s->cx - xo, s->cx - xi);
                n = add_iv(iv, n, s->cx + xi, s->cx + xo);
            }
        }
        int32_t dc = into - ye;              // round caps at both ends of the stroke
        if (abs(dc) < half) {
            int32_t cw = sqrt_diff(half, dc);
            n = add_iv(iv, n, s->cx - xe - cw, s->cx - xe + cw);
            n = add_iv(iv, n, s->cx + xe - cw, s->cx + xe + cw);
        }
        return merge_iv(iv, n);
    }
    }
    return 0;
}

// ---------------------------------------------------------------- rasterizer

static int16_t s_cov[LCD_W];

static inline uint16_t blend256(uint16_t bg, uint16_t fg, int a)
{
    int rb = bg >> 11, gb = (bg >> 5) & 63, bb = bg & 31;
    int rf = fg >> 11, gf = (fg >> 5) & 63, bf = fg & 31;
    int r = (rf * a + rb * (256 - a)) >> 8;
    int g = (gf * a + gb * (256 - a)) >> 8;
    int b = (bf * a + bb * (256 - a)) >> 8;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static void accumulate(int32_t a, int32_t b, int x0, int x1)
{
    if (a < (x0 << 8)) a = x0 << 8;
    if (b > (x1 << 8)) b = x1 << 8;
    if (b <= a) return;
    int ia = a >> 8, ib = b >> 8;
    if (ia == ib) { s_cov[ia] += (b - a) >> 2; return; }
    s_cov[ia] += (256 - (a & 255)) >> 2;
    for (int x = ia + 1; x < ib; x++) s_cov[x] += 64;
    if (ib < x1) s_cov[ib] += (b & 255) >> 2;
}

static void render_shape(uint16_t *band, int y0, int y1, const shape_t *s)
{
    int32_t hx = s->w / 2 + s->grow + 512, hy = s->h / 2 + s->grow + 512;
    int x0 = (s->cx - hx) >> 8, x1 = ((s->cx + hx) >> 8) + 1;
    int ry0 = (s->cy - hy) >> 8, ry1 = ((s->cy + hy) >> 8) + 1;
    if (x0 < s_px0) x0 = s_px0;
    if (x1 > s_px1) x1 = s_px1;
    if (ry0 < y0) ry0 = y0;
    if (ry0 < 0) ry0 = 0;
    if (ry1 > y1) ry1 = y1;
    if (ry0 < s_py0) ry0 = s_py0;
    if (ry1 > s_py1) ry1 = s_py1;
    if (x1 <= x0 || ry1 <= ry0) return;

    int32_t gtop = s->cy - s->h / 2 - s->grow, gspan = s->h + 2 * s->grow;
    if (gspan < 256) gspan = 256;
    int32_t iv[MAXI][2];

    for (int y = ry0; y < ry1; y++) {
        memset(s_cov + x0, 0, (size_t)(x1 - x0) * sizeof s_cov[0]);
        bool any = false;
        for (int k = 0; k < 4; k++) {
            int n = spans(s, (y << 8) + 32 + k * 64, iv);
            for (int i = 0; i < n; i++) accumulate(iv[i][0], iv[i][1], x0, x1);
            if (n) any = true;
        }
        if (!any) continue;

        int32_t gt = (((y << 8) + 128 - gtop) << 8) / gspan;
        if (gt < 0) gt = 0;
        if (gt > 256) gt = 256;
        int r = s->c0[0] + ((s->c1[0] - s->c0[0]) * gt >> 8);
        int g = s->c0[1] + ((s->c1[1] - s->c0[1]) * gt >> 8);
        int b = s->c0[2] + ((s->c1[2] - s->c0[2]) * gt >> 8);
        uint16_t col = RGB565(r, g, b);

        uint16_t *line = band + (y - y0) * LCD_W;
        for (int x = x0; x < x1; x++) {
            int c = s_cov[x];
            if (!c) continue;
            if (c > 256) c = 256;
            int a = (c * s->alpha) >> 8;
            line[x] = a >= 256 ? col : blend256(line[x], col, a);
        }
    }
}

void face_render(uint16_t *band, int y0, int band_h)
{
    if (y0 >= s_py1 || y0 + band_h <= s_py0) return;
    for (int i = 0; i < s_nsh; i++) render_shape(band, y0, y0 + band_h, &s_sh[i]);
}

// ---------------------------------------------------------------- building the frame

static const uint8_t WHITE[3] = {255, 255, 255};
static const uint8_t PINK[3] = {255, 95, 140};
static const int GROW[3] = {9, 4, 0}, GLOW_ALPHA[3] = {34, 70, 256};

// Push each channel away from the grey of the same brightness (white and greys stay as they are).
static void vivid(const uint8_t in[3], uint8_t out[3])
{
    int lum = (in[0] * 77 + in[1] * 150 + in[2] * 29) >> 8;
    for (int i = 0; i < 3; i++) {
        int v = lum + (((in[i] - lum) * VIVID) >> 8);
        out[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
}

static shape_t *new_shape(uint8_t kind, float cx, float cy, float w, float h, const uint8_t c0[3],
                          const uint8_t c1[3], int alpha)
{
    if (s_nsh >= MAX_SHAPES || alpha <= 0) return NULL;
    shape_t *s = &s_sh[s_nsh++];
    memset(s, 0, sizeof *s);
    s->kind = kind;
    s->cx = Q(cx); s->cy = Q(cy); s->w = Q(w); s->h = Q(h);
    s->r = Q(fminf(w, h) / 2);
    s->alpha = (uint16_t)(alpha > 256 ? 256 : alpha);
    vivid(c0, s->c0);
    vivid(c1, s->c1);
    return s;
}

static void new_circle(float cx, float cy, float rad, const uint8_t c[3], int alpha)
{
    new_shape(K_BOX, cx, cy, 2 * rad, 2 * rad, c, c, alpha);
}

// Half ring: centre (cx, cy), centre-line radius rad, stroke width thick, kept half-width clip.
static shape_t *new_arc(float cx, float cy, float rad, float thick, float clip, bool up,
                        const uint8_t c0[3], const uint8_t c1[3], int alpha)
{
    float ext = 2 * rad + thick;
    shape_t *s = new_shape(K_ARC, cx, cy, ext, ext, c0, c1, alpha);
    if (!s) return NULL;
    s->r = Q(rad);
    s->thick = Q(thick);
    s->clip = Q(fminf(clip, rad));
    s->up = up;
    return s;
}

// head offset, tilt, eye scale, right-eye wink, zoom of the whole face
typedef struct { float hx, hy, tilt, sx, sy, wink, zoom; } pose_t;
#define POSE_N 7   // poses are blended as arrays of this many floats
_Static_assert(sizeof(pose_t) == POSE_N * sizeof(float), "pose_t must be POSE_N floats");

static struct {
    bool init;
    int cur;
    double t_end, last_t;
    eye_t p[2];
    uint8_t style[2], pend_style[2];
    uint8_t mouth, pend_mouth;
    double mouth_t0;            // when the mouth last changed (it fades in)
    float mouth_dx;
    float c0[3], c1[3];
    bool blinking, second_blink;
    double blink_t0, next_blink;
    float gx, gy, tgx, tgy;
    double next_gaze;
    bool music;                 // dancing (or cheering) to a track
    uint32_t seq;               // media seq of the last cheer
    double cheer_t0;
    float beat;
    uint8_t motion;             // MO_* of the dance being danced (the user may pick another)
    uint32_t notify_seq;        // the last notification seen
    double react_t0;            // when the face started reacting to one (0 = not reacting)
    pose_t pose;                // what is drawn
    pose_t pose_from;           // the pose when the dance last changed (cross-fade from it)
    double pose_t0;
    int pose_motion;
    float energy;               // how big the moves are (ENERGY of the style, smoothed)
} S;

static void add_open_eye(int side, const eye_t *p, float cx, float cy, float sx, float sy, float blink,
                         const uint8_t c0[3], const uint8_t c1[3], bool glossy, double t)
{
    float w = p->w * sx, h = p->h * sy;
    float hb = h * (1 - blink);
    if (hb < 3) hb = 3;
    float slope = side ? -p->tilt : p->tilt;
    float lid_y = cy - hb / 2 + p->lid * hb, blid_y = cy + hb / 2 - p->blid * hb;

    for (int layer = 0; layer < 3; layer++) {
        shape_t *s = new_shape(K_BOX, cx, cy, w, hb, c0, c1, GLOW_ALPHA[layer]);
        if (!s) return;
        s->grow = GROW[layer] << 8;
        s->r = Q(fminf(p->r * fminf(sx, sy), fminf(w, hb) / 2));
        if (p->lid > 0.01f) {
            s->has_lid = 1;
            s->lid_y = Q(lid_y);
            s->slope = Q(slope);
        }
        if (p->blid > 0.01f) {
            s->has_blid = 1;
            s->blid_y = Q(blid_y);
        }
        if (p->smile > 0.01f) {
            float rr = w * 0.8f;
            s->has_smile = 1;
            s->smile_r = Q(rr);
            s->smile_cy = Q(cy + hb / 2 - p->smile * hb + rr);
        }
    }

    // Catch-lights: a big one high on the outer side, a small one low on the inner side,
    // kept inside the visible part of the eye.
    float open = 1 - blink, out = side ? 1.0f : -1.0f;
    float rad = w * (glossy ? 0.17f : 0.12f), rad2 = rad * 0.45f;
    float hx = cx + out * w * 0.18f;
    float top = (p->lid > 0.01f ? lid_y + fabsf(slope) * rad + slope * (hx - cx) : cy - hb / 2) + rad + 3;
    float hy = fmaxf(cy - h * 0.2f * open, top);
    float bottom = cy + hb / 2;
    if (p->blid > 0.01f) bottom = fminf(bottom, blid_y);
    if (p->smile > 0.01f) bottom = fminf(bottom, cy + hb / 2 - p->smile * hb);
    int a = (int)(235 * open * open);
    if (glossy) a = (int)(a * (0.8f + 0.2f * sinf((float)(t * 5.0))));
    if (hy + rad < bottom - 2) {
        new_circle(hx, hy, rad, WHITE, a);
        if (glossy) new_circle(hx - out * rad * 1.3f, hy + rad * 0.9f, rad * 0.3f, WHITE, a);
    }
    float lx = cx - out * w * 0.16f, ly = cy + h * 0.18f * open;
    if (ly - rad2 > top - rad && ly + rad2 < bottom - 2) new_circle(lx, ly, rad2, WHITE, a * 3 / 4);
}

static void add_arc_eye(const eye_t *p, float cx, float cy, float sx, float sy, bool laugh,
                        const uint8_t c0[3], const uint8_t c1[3])
{
    float w = p->w * sx, h = p->h * sy;
    float rad = w * 0.42f, thick = fmaxf(7, w * 0.24f);
    float ay = laugh ? cy + h * 0.3f : cy - h * 0.3f;   // a shallow arc, centred on the eye
    static const int AGROW[2] = {3, 0}, AALPHA[2] = {55, 256};   // a thin stroke wants a tight glow
    for (int layer = 0; layer < 2; layer++) {
        shape_t *s = new_arc(cx, ay, rad, thick, rad * 0.9f, laugh, c0, c1, AALPHA[layer]);
        if (s) s->grow = AGROW[layer] << 8;
    }
}

// Mouths are small, gentle and drawn without a glow (a glow around something this small looks
// smudged). A smile only lifts its corners a little.
static void add_mouth(int m, float mx, float my, const uint8_t c0[3], const uint8_t c1[3], int a)
{
    switch (m) {
    case M_SMILE:
        new_arc(mx, my - 14, 16, 4.5f, 10, false, c0, c1, a);
        break;
    case M_GRIN:
        new_arc(mx, my - 17, 20, 5, 13, false, c0, c1, a);
        break;
    case M_FROWN:
        new_arc(mx, my + 13, 15, 4.5f, 9, true, c0, c1, a);
        break;
    case M_POUT:     // a small, short pout (cute-angry)
        new_arc(mx, my + 8, 8, 4.5f, 5.5f, true, c0, c1, a);
        break;
    case M_CAT:      // "ω"
        new_arc(mx - 6, my - 3, 6, 4, 6, false, c0, c1, a);
        new_arc(mx + 6, my - 3, 6, 4, 6, false, c0, c1, a);
        break;
    case M_GASP: {   // a small open mouth: a box with only slightly rounded corners (never round)
        shape_t *s = new_shape(K_BOX, mx, my + 1, 13, 11, c0, c1, a);
        if (s) s->r = Q(3.5f);
        break;
    }
    case M_FLAT:
        new_shape(K_BOX, mx, my, 20, 5, c0, c1, a);
        break;
    case M_LAUGH: {  // small open "D" mouth (no tongue)
        shape_t *s = new_shape(K_BOX, mx, my - 5, 26, 24, c0, c1, a);
        if (s) { s->has_lid = 1; s->lid_y = s->cy; }
        break;
    }
    default:
        break;
    }
}

// ---------------------------------------------------------------- placement

#define FACE_DESIGN_W 190   // how wide the face is drawn (eyes and their glow) at scale 1

void face_place(int x0, int y0, int w, int h)
{
    s_px0 = x0;
    s_px1 = x0 + w;
    s_py0 = y0;
    s_py1 = y0 + h;
    // smaller boxes shrink the face; taller ones grow it a little (if it still fits across)
    float sc = h < FACE_DESIGN_H ? h / (float)FACE_DESIGN_H : fminf(1.2f, fmaxf(1, (h - 10) / (float)FACE_DESIGN_H));
    sc = fminf(sc, w / (float)FACE_DESIGN_W);
    s_scale = (int32_t)lroundf(sc * 256);
}

// Moves and scales the frame's shapes from the design panel to the face's rows.
static void place_shapes(void)
{
    float zoom = S.pose.zoom > 0.05f ? S.pose.zoom : 1;
    if (s_scale == 256 && s_px0 + s_px1 == 240 && s_py0 == 0 && s_py1 == FACE_DESIGN_H && zoom == 1) return;
    const int32_t k = (int32_t)lroundf(s_scale * zoom), XD = Q(120), XS = Q((s_px0 + s_px1) / 2.0f);
    const int32_t YD = Q(FACE_DESIGN_H / 2.0f), YS = Q((s_py0 + s_py1) / 2.0f);
#define SX(v) ((v) = XS + ((v) - XD) * k / 256)
#define SY(v) ((v) = YS + ((v) - YD) * k / 256)
#define SZ(v) ((v) = (v) * k / 256)
    for (int i = 0; i < s_nsh; i++) {
        shape_t *s = &s_sh[i];
        SX(s->cx);
        SY(s->cy); SY(s->lid_y); SY(s->blid_y); SY(s->smile_cy);
        SZ(s->w); SZ(s->h); SZ(s->r); SZ(s->thick); SZ(s->clip); SZ(s->grow); SZ(s->smile_r);
    }
#undef SX
#undef SY
#undef SZ
}

static void build(double t, float blink)
{
    const expr_t *e = &EXPR[S.cur];
    const pose_t *o = &S.pose;
    s_nsh = 0;

    float bob = sinf((float)(t * 6.2832 / 3.2)) * e->bob;
    if (e->fx & FX_BUBBLE) bob = sinf((float)(t * 6.2832 / 5.0)) * e->bob;   // slow sleep breathing
    if (e->fx & FX_BOUNCE) bob -= fabsf(sinf((float)(t * 5.0))) * 4;

    uint8_t c0[3], c1[3];
    for (int i = 0; i < 3; i++) { c0[i] = (uint8_t)lroundf(S.c0[i]); c1[i] = (uint8_t)lroundf(S.c1[i]); }

    float ecx[2], ecy[2];
    for (int side = 0; side < 2; side++) {
        const eye_t *p = &S.p[side];
        float sgn = side ? 1.0f : -1.0f;
        ecx[side] = 120 + sgn * EYE_DX + p->dx + S.gx + o->hx;
        ecy[side] = EYE_Y + p->dy + S.gy + bob + o->hy + sgn * o->tilt;
        float near = EYE_SCALE * (1 + sgn * S.gx * 0.004f);   // the eye on the look side is nearer
        float bl = side ? fmaxf(blink, o->wink) : blink;
        if (S.style[side] == ES_OPEN) {
            add_open_eye(side, p, ecx[side], ecy[side], near * o->sx, near * o->sy, bl, c0, c1,
                         (e->fx & FX_GLOSSY) != 0, t);
        } else {
            add_arc_eye(p, ecx[side], ecy[side], near * o->sx, near * o->sy, S.style[side] == ES_LAUGH, c0, c1);
        }
    }

    if (e->fx & FX_BLUSH) {
        for (int side = 0; side < 2; side++) {
            float sgn = side ? 1.0f : -1.0f;
            new_shape(K_BOX, ecx[side] + sgn * 16, EYE_Y + 43 + S.gy * 0.5f + bob + o->hy + sgn * o->tilt,
                      26, 11, PINK, PINK, 140);
        }
    }

    float mx = 120 + S.mouth_dx + S.gx * 0.7f + o->hx, my = MOUTH_Y + S.gy * 0.6f + bob + o->hy * 0.9f;
    float fade = (float)((t - S.mouth_t0) / 0.25);
    add_mouth(S.mouth, mx, my, c0, c1, fade >= 1 ? 256 : (int)(256 * fade));

    if (e->fx & FX_TEAR) {
        static const uint8_t T0[3] = {160, 215, 255}, T1[3] = {60, 140, 255};
        float u = (float)fmod(t, 1.8) / 1.8f;
        float a = u < 0.75f ? 1 : (1 - u) / 0.25f;
        // falls a little below the eye and fades, well away from the mouth
        new_shape(K_TEAR, ecx[1] + 14, EYE_Y + 30 + u * 16, 9, 13, T0, T1, (int)(230 * a));
    }
    if (e->fx & FX_BUBBLE) {   // small sleep bubbles drifting up past the right eye
        static const uint8_t B[3] = {170, 200, 255};
        for (int k = 0; k < 2; k++) {
            float u = (float)fmod(t / 3.0 + k * 0.5, 1.0);
            float a = u < 0.2f ? u / 0.2f : u > 0.7f ? (1 - u) / 0.3f : 1;
            new_circle(ecx[1] + 34 + 8 * u + 3 * sinf((float)(u * 6.2832)), EYE_Y - 28 - 22 * u,
                       2.5f + 3.5f * u, B, (int)(150 * a));
        }
    }
    place_shapes();
}

// ---------------------------------------------------------------- dancing

// A beat "hit": quick rise at the start of the beat (phase p), then a decay of rate k.
static float hit(float p, float k)
{
    return p < 0.06f ? p / 0.06f : expf(-k * (p - 0.06f));
}

static float ease(float u)
{
    u = u < 0 ? 0 : u > 1 ? 1 : u;
    return u * u * (3 - 2 * u);
}

// A side (-1 or +1) that changes every `period` beats. The move takes `move` beats and ends
// exactly on the beat that starts the next period, so every sway lands on a beat ("둠칫").
static float step_side(float b, float period, float move)
{
    float n = floorf(b / period), q = b - n * period;
    float side = ((int)n & 1) ? 1.0f : -1.0f;
    float u = (q - (period - move)) / move;
    return u <= 0 ? side : side * (1 - 2 * ease(u));
}

// Where the face is at this moment of the dance (before the music's energy scales it).
// Every accent (a landing, a nod, a snap to the side) falls on a beat.
static pose_t dance_pose(int motion, double t)
{
    const float PI = 3.14159265f;
    pose_t o = {0, 0, 0, 1, 1, 0, 1};
    float b = S.beat, p = b - floorf(b);
    int n = (int)floorf(b);
    switch (motion) {
    case MO_CHEER: {   // quick hops with a wiggle (time based: it starts before the beat is known)
        float u = (float)(t - S.cheer_t0), k = fabsf(sinf(u * PI * 2.5f));
        o.hy = -11 * k;
        o.sy = 0.9f + 0.1f * k;
        o.sx = 1.08f - 0.08f * k;
        o.hx = 5 * sinf(u * PI * 1.25f);
        o.tilt = 4 * sinf(u * PI * 1.25f);
        break;
    }
    case MO_POP: {     // "통통": a hop on every beat (landing on it, squashed), side to side every two
        float k = sinf(PI * p), land = hit(p, 9);
        o.hy = -10 * k + 2 * land;
        o.sy = 1 - 0.12f * land + 0.04f * k;
        o.sx = 1 + 0.08f * land - 0.03f * k;
        o.hx = 7 * step_side(b, 2, 0.5f);
        o.tilt = 3 * step_side(b, 2, 0.5f);
        break;
    }
    case MO_ROCK: {    // head-banging: a hard nod down on every beat, hardest on the 1 and 3
        float d = hit(p, 7) * ((n & 1) ? 0.75f : 1.0f);
        o.hy = 14 * d - 4;
        o.sy = 1 - 0.15f * d;
        o.sx = 1 + 0.07f * d;
        o.hx = 3 * step_side(b, 4, 0.5f);
        o.tilt = 4 * step_side(b, 2, 0.3f);
        break;
    }
    case MO_HIPHOP: {  // "까딱": a nod on every beat, deeper on the back beat (2 and 4), leaning in
        float d = hit(p, 6) * ((n & 1) ? 1.0f : 0.55f), s = step_side(b, 2, 0.35f);
        o.hy = 10 * d - 2;
        o.sx = 1 + 0.04f * d;
        o.hx = 7 * s;
        o.tilt = 5 * s;
        break;
    }
    case MO_EDM: {     // "쿵쿵": the eyes pump on every beat (and change colour, see face_step)
        float d = hit(p, 9);
        o.sx = o.sy = 1 + 0.2f * d;
        o.hy = -4 * d;
        o.hx = 6 * step_side(b, 1, 0.25f);
        break;
    }
    case MO_BALLAD: {  // a slow glide from side to side, arriving on every other beat
        float s = step_side(b, 2, 1.6f);
        o.hx = 9 * s;
        o.tilt = 5 * s;
        o.hy = 1.5f * hit(p, 3) - 0.5f;
        break;
    }
    case MO_JAZZ: {    // swing: a nod on the beat and a smaller one on the swung off-beat
        float d = hit(p, 8) + (p >= 0.667f ? 0.6f * hit(p - 0.667f, 8) : 0), s = step_side(b, 2, 0.6f);
        o.hy = 5 * d - 1;
        o.hx = 5 * s;
        o.tilt = 4 * s;
        if ((n & 3) == 3) o.wink = sinf(PI * p);   // a wink every fourth beat
        break;
    }
    case MO_CLASSIC: { // a waltz: a dip on the first beat of every three, gliding side to side
        float q = fmodf(b, 3.0f), s = step_side(b, 3, 2.2f);
        o.hx = 7 * s;
        o.tilt = 4 * s;
        o.hy = 3 * hit(q, 2.5f) - 1;
        o.sx = o.sy = 1 + 0.03f * hit(q, 2);
        break;
    }
    case MO_GROOVE: {  // "둠칫": a short dip on every beat, a step to the side every two
        float d = hit(p, 7), s = step_side(b, 2, 0.3f);
        o.hy = 7 * d - 1.5f;
        o.sy = 1 - 0.05f * d;
        o.hx = 5 * s;
        o.tilt = 2.5f * s;
        break;
    }
    case MO_BOUNCE: {  // jelly: a high jump on every beat, squashed flat on landing, stretched in the air
        float k = sinf(PI * p), land = hit(p, 8);
        o.hy = -14 * k + 3 * land;
        o.sy = 1 - 0.22f * land + 0.08f * k;
        o.sx = 1 + 0.16f * land - 0.05f * k;
        break;
    }
    case MO_BOX: {     // box step: one corner of a square per beat, arriving on the beat
        static const int8_t CX[4] = {-1, 1, 1, -1}, CY[4] = {-1, -1, 1, 1};
        int i = n & 3, j = (n + 1) & 3;
        float u = ease((p - 0.65f) / 0.35f);
        o.hx = 9 * (CX[i] + (CX[j] - CX[i]) * u);
        o.hy = 5 * (CY[i] + (CY[j] - CY[i]) * u);
        o.sy = 1 - 0.06f * hit(p, 9);
        o.tilt = 2 * (CX[i] + (CX[j] - CX[i]) * u);
        break;
    }
    case MO_SHAKE: {   // "도리도리": snaps to one side on the beat and back, the other side next beat
        float side = (n & 1) ? 1.0f : -1.0f, d = hit(p, 5);
        o.hx = 10 * side * d;
        o.tilt = -3 * side * d;
        o.hy = 1.5f * d;
        break;
    }
    case MO_HEART: {   // "두근두근": two quick swells on every beat, like a heartbeat
        float d = hit(p, 10) + (p >= 0.22f ? 0.65f * hit(p - 0.22f, 10) : 0);
        o.sx = o.sy = 1 + 0.13f * d;
        o.hy = -2 * d;
        break;
    }
    case MO_SPIN: {    // hops on the beat; on every fourth beat it turns all the way round
        float q = fmodf(b, 4.0f);
        if (q >= 3) {
            float u = q - 3;
            o.sx = fmaxf(0.1f, fabsf(cosf(PI * u)));
            o.hx = 7 * sinf(2 * PI * u);
            o.hy = -6 * sinf(PI * u);
        } else {
            o.hy = -6 * sinf(PI * p) + 2 * hit(p, 8);
            o.sy = 1 - 0.08f * hit(p, 8);
        }
        break;
    }
    case MO_SIDEHOP: { // "깡총": hops from side to side, landing on each beat
        float land = hit(p, 9);
        o.hx = 11 * cosf(PI * b);
        o.hy = -11 * sinf(PI * p) + 2 * land;
        o.tilt = -4 * sinf(PI * b);
        o.sy = 1 - 0.1f * land;
        o.sx = 1 + 0.06f * land;
        break;
    }
    default:           // MO_NONE, MO_WATCH: still
        break;
    }
    return o;
}

// A special move (beatfx.h), u beats into it; the downbeat is at u = FX_LEAD.
static pose_t special_pose(int sp, float u)
{
    const float PI = 3.14159265f, OFF = 230;   // far enough to leave the face's row
    pose_t o = {0, 0, 0, 1, 1, 0, 1};
    float v = u - FX_LEAD;                      // beats after the downbeat (< 0: before)
    switch (sp) {
    case SP_LAUNCH:    // crouch, jump out of sight, fall back on the downbeat, "띠용띠용"
        if (u < 0.5f) {
            float c = ease(u / 0.5f);
            o.hy = 6 * c;
            o.sy = 1 - 0.22f * c;
            o.sx = 1 + 0.12f * c;
        } else if (u < 0.9f) {
            float k = (u - 0.5f) / 0.4f;
            o.hy = 6 - (6 + OFF) * k * k;
            o.sy = 1.25f;
            o.sx = 0.82f;
        } else if (v < -0.8f) {
            o.hy = -OFF;
        } else if (v < 0) {
            float k = (v + 0.8f) / 0.8f;
            o.hy = -OFF * (1 - k * k);
            o.sy = 1.2f;
            o.sx = 0.86f;
        } else {
            float w = expf(-2.4f * v) * cosf(4 * PI * v);
            o.hy = 5 * w;
            o.sy = 1 - 0.32f * w;
            o.sx = 1 + 0.22f * w;
            o.tilt = 3 * expf(-2.4f * v) * sinf(4 * PI * v);
        }
        break;
    case SP_ZOOM:      // one zoom step in on each beat, far out on the downbeat, spring back
        if (v < 0) {
            float s = floorf(u), f = u - s;
            o.zoom = 1 + 0.11f * (s + ease(f / 0.25f));
            o.hy = -2 * hit(f, 8);
        } else {
            o.zoom = 1 - 0.38f * expf(-2.6f * v) * cosf(3 * PI * v);
            o.sx = o.sy = 1 + 0.1f * expf(-4 * v);
        }
        break;
    case SP_BOUNCES: { // a ball coming to rest: big hops on the beats, then quick little ones
        static const float H1[3] = {18, 11, 6}, H2[4] = {4, 2.8f, 1.8f, 1};
        float k, h, d;
        if (v < 0) {
            int i = (int)u;
            k = u - i;
            h = H1[i < 3 ? i : 2];
            d = hit(k, 9) * h / 18;
        } else {
            float w = v * 2;
            int j = (int)w;
            k = w - j;
            h = H2[j < 4 ? j : 3];
            d = j == 0 ? hit(k, 9) : hit(k, 9) * 0.3f;
        }
        o.hy = -h * 4 * k * (1 - k) + 3 * d;
        o.sy = 1 - 0.16f * d + 0.04f * (1 - d) * sinf(PI * k);
        o.sx = 1 + 0.11f * d;
        break;
    }
    case SP_PEEK:      // lean back, whoosh off to the left, slide in from the right on the downbeat
        if (u < 0.4f) {
            float c = ease(u / 0.4f);
            o.hx = 7 * c;
            o.tilt = 3 * c;
        } else if (u < 1.0f) {
            float k = (u - 0.4f) / 0.6f;
            o.hx = 7 - 247 * k * k;
            o.sx = 1.12f;
            o.sy = 0.92f;
            o.tilt = -3;
        } else if (v < -1) {
            o.hx = -240;
        } else if (v < 0) {
            float k = v + 1;                     // 0 .. 1, slowing down as it arrives
            o.hx = 240 * (1 - k) * (1 - k);
            o.tilt = -4 * (1 - k);
        } else {
            float w = expf(-3 * v);
            o.hx = -8 * w * sinf(4 * PI * v);
            o.tilt = 5 * expf(-2.5f * v) * sinf(4 * PI * v);
            o.sx = 1 + 0.08f * w * cosf(4 * PI * v);
        }
        break;
    case SP_QUAKE:     // a shudder that grows, then a zoom punch on the downbeat
        if (v < 0) {
            float a = u / FX_LEAD;
            o.hx = 5 * a * sinf(2 * PI * 6 * u);
            o.hy = 2 * a * sinf(2 * PI * 7 * u);
            o.tilt = 3 * a * sinf(2 * PI * 5 * u);
            o.zoom = 1 + 0.08f * a;
        } else {
            o.zoom = 1 + 0.36f * expf(-3.2f * v) * cosf(2.4f * PI * v);
            o.sy = 1 - 0.12f * expf(-6 * v);
        }
        break;
    default:
        break;
    }
    return o;
}

// ---------------------------------------------------------------- animation

// The music look that goes with a dance (each dance has its own face)
static int expr_for_motion(int motion, int fallback)
{
    for (int i = E_POP; i < E_COUNT; i++)
        if (EXPR[i].motion == motion) return i;
    return fallback;
}

static float frand(float a, float b)
{
    float u = (float)(esp_random() >> 8) / 16777216.0f;   // [0, 1)
    return a + (b - a) * u;
}

static void start_blink(double t, bool twice)
{
    if (S.blinking) return;
    S.blinking = true;
    S.blink_t0 = t;
    S.second_blink = twice;
}

static bool pending(void)
{
    return S.style[0] != S.pend_style[0] || S.style[1] != S.pend_style[1] || S.mouth != S.pend_mouth;
}

// 0 = open, 1 = closed. A new eye style or mouth takes over while the eyes are closed.
static float blink_amount(double t)
{
    if (!S.blinking) return 0;
    double u = t - S.blink_t0;
    if (u < 0.07) return (float)(u / 0.07);
    if (pending()) {   // closed (or past it: a slow frame may skip the closed moment)
        if (S.mouth != S.pend_mouth) S.mouth_t0 = t;
        S.style[0] = S.pend_style[0];
        S.style[1] = S.pend_style[1];
        S.mouth = S.pend_mouth;
    }
    if (u < 0.11) return 1;
    if (u < 0.20) return (float)(1 - (u - 0.11) / 0.09);
    if (S.second_blink) { S.second_blink = false; S.blink_t0 = t; return 0; }
    S.blinking = false;
    return 0;
}

static void set_expr(double t, int next, double dur)
{
    S.cur = next;
    S.t_end = t + dur;
    S.pend_style[0] = EXPR[next].style_l;
    S.pend_style[1] = EXPR[next].style_r;
    S.pend_mouth = EXPR[next].mouth;
    if (pending() || frand(0, 1) < 0.5f) start_blink(t, false);
}

static face_prefs_t s_prefs = {FACE_RANDOM, (1u << FACE_IDLE_COUNT) - 1, true, true, true, {0}};

void face_set_prefs(const face_prefs_t *p)
{
    if (memcmp(p, &s_prefs, sizeof *p) == 0) return;
    s_prefs = *p;
    S.t_end = 0;   // choose again on the next step
}

static bool allowed(int i) { return i < FACE_IDLE_COUNT && ((s_prefs.enabled >> i) & 1); }

static void pick_next(double t, int hour)
{
    if (s_prefs.fixed < FACE_IDLE_COUNT) {
        set_expr(t, s_prefs.fixed, 3600);
        return;
    }
    int next = -1;
    if (S.cur != E_NEUTRAL && allowed(E_NEUTRAL) && frand(0, 1) < 0.45f) next = E_NEUTRAL;
    if (next < 0) {
        bool night = hour >= 23 || (hour >= 0 && hour < 6);
        int w[FACE_IDLE_COUNT], total = 0;
        for (int i = 0; i < FACE_IDLE_COUNT; i++) {
            bool sleepy = i == E_SLEEPY || i == E_ASLEEP;
            w[i] = (i == S.cur || !allowed(i)) ? 0 : EXPR[i].weight * ((night && sleepy) ? 4 : 1);
            total += w[i];
        }
        if (total == 0) {   // one expression (or none) enabled
            next = allowed(S.cur) ? S.cur : E_NEUTRAL;
            for (int i = 0; i < FACE_IDLE_COUNT && !allowed(next); i++) if (allowed(i)) next = i;
        } else {
            int pick = (int)frand(0, (float)total);
            for (int i = 0; i < FACE_IDLE_COUNT; i++) {
                pick -= w[i];
                if (pick < 0) { next = i; break; }
            }
            if (next < 0) next = E_NEUTRAL;
        }
    }
    set_expr(t, next, frand(EXPR[next].min_s, EXPR[next].max_s));
}

void face_step(double t, int hour, const face_music_t *music, uint32_t notify_seq)
{
    if (!S.init) {
        memset(&S, 0, sizeof S);
        S.init = true;
        S.cur = E_NEUTRAL;
        S.t_end = t + 8;
        S.p[0] = EXPR[E_NEUTRAL].l;
        S.p[1] = EXPR[E_NEUTRAL].r;
        S.mouth = S.pend_mouth = EXPR[E_NEUTRAL].mouth;
        S.mouth_t0 = t - 1;
        for (int i = 0; i < 3; i++) { S.c0[i] = EXPR[E_NEUTRAL].c0[i]; S.c1[i] = EXPR[E_NEUTRAL].c1[i]; }
        S.next_blink = t + 2;
        S.next_gaze = t + 1;
        S.last_t = t;
        S.pose = S.pose_from = (pose_t){0, 0, 0, 1, 1, 0, 1};
        S.energy = 1;
    }
    float dt = (float)(t - S.last_t);
    if (dt < 0) dt = 0;
    if (dt > 0.25f) dt = 0.25f;
    S.last_t = t;

    // A notification: look curious, then pleased; then carry on.
    if (notify_seq != S.notify_seq) {
        S.notify_seq = notify_seq;
        if (s_prefs.react && notify_seq) S.react_t0 = t;
    }
    bool reacting = S.react_t0 > 0 && t - S.react_t0 < REACT_S;
    if (!reacting) S.react_t0 = 0;

    // Music: cheer when a track starts, then dance; back to idle expressions when it stops.
    bool playing = music && music->playing;
    int want = -1;              // a music / reaction expression, or -1: idle
    S.motion = MO_NONE;         // set below only while dancing or cheering
    if (reacting) {
        want = t - S.react_t0 < REACT_SURPRISE_S ? E_CURIOUS : E_HAPPY;
        if (playing && music->seq != S.seq) { S.seq = music->seq; S.cheer_t0 = t - CHEER_S; }
    } else if (playing) {
        S.beat = music->beat;
        if (music->seq != S.seq) {
            S.seq = music->seq;
            S.cheer_t0 = t;
        }
        if (s_prefs.cheer && t - S.cheer_t0 < CHEER_S) {
            want = E_CHEER;
            S.motion = MO_CHEER;
        } else if (s_prefs.dance) {
            int st = music->style < STYLE_COUNT ? music->style : STYLE_GROOVE;
            want = DANCE[st];
            uint8_t d = s_prefs.dance_map[st];
            S.motion = d && d < sizeof DANCE_MOTION ? DANCE_MOTION[d] : EXPR[want].motion;
            want = expr_for_motion(S.motion, want);   // "no dance" keeps the style's look
        }
    }
    if (want >= 0) {
        if (S.cur != want || !S.music) set_expr(t, want, 0);
        S.music = true;
    } else if (S.music) {
        S.music = false;
        pick_next(t, hour);
    } else if (t >= S.t_end) {
        pick_next(t, hour);
    }
    const expr_t *e = &EXPR[S.cur];

    if (pending()) start_blink(t, false);
    if (!S.blinking && t >= S.next_blink) {
        start_blink(t, frand(0, 1) < 0.18f);
        S.next_blink = t + frand(1.8f, 5.5f);
    }
    if (t >= S.next_gaze) {
        S.tgx = frand(-e->gaze, e->gaze);
        S.tgy = frand(-e->gaze * 0.35f, e->gaze * 0.35f);
        if (frand(0, 1) < 0.3f) S.tgx = S.tgy = 0;
        if (e->motion == MO_WATCH) S.tgy += 6;   // looking down at the "screen"
        S.next_gaze = t + frand(0.7f, 3.0f);
    }

    float kg = dt / (dt + 0.05f), ke = dt / (dt + 0.09f);
    int motion = S.motion;
    float kc = dt / (dt + (motion == MO_EDM ? 0.06f : 0.25f));
    S.gx += (S.tgx - S.gx) * kg;
    S.gy += (S.tgy - S.gy) * kg;
    S.mouth_dx += (e->mouth_dx - S.mouth_dx) * ke;

    for (int side = 0; side < 2; side++) {
        eye_t T = side ? e->r : e->l;
        if (e->fx & FX_DOZE) {
            T.lid += 0.08f * sinf((float)(t * 1.1));
            if (fmod(t, 7.0) > 5.6) T.lid = 0.92f;     // dozing off
        }
        eye_t *P = &S.p[side];
        float *pf = &P->dx;
        const float *tf = &T.dx;
        for (int i = 0; i < EYE_N; i++) pf[i] += (tf[i] - pf[i]) * ke;
    }

    const uint8_t *tc0 = e->c0, *tc1 = e->c1;
    if (motion == MO_EDM) {
        int k = (int)floorf(S.beat) & 3;
        tc0 = EDM_PAL[k][0];
        tc1 = EDM_PAL[k][1];
    }
    for (int i = 0; i < 3; i++) {
        S.c0[i] += (tc0[i] - S.c0[i]) * kc;
        S.c1[i] += (tc1[i] - S.c1[i]) * kc;
    }

    // The music's energy sets the size of the moves (faster music a little bigger).
    float want_e = 1;
    if (S.music && S.cur != E_CHEER && music) {
        want_e = ENERGY[music->style < STYLE_COUNT ? music->style : STYLE_GROOVE];
        if (music->bpm > 0) want_e *= fminf(1.2f, fmaxf(0.85f, 0.85f + (music->bpm - 90) / 200));
    }
    S.energy += (want_e - S.energy) * (dt / (dt + 0.5f));
    pose_t target = dance_pose(motion, t);
    target.hx *= S.energy;
    target.hy *= S.energy;
    target.tilt *= S.energy;
    target.sx = 1 + (target.sx - 1) * S.energy;
    target.sy = 1 + (target.sy - 1) * S.energy;

    // Upbeat music: a special move around the start of every section (beatfx.h). It takes over
    // from the dance, blending in and out.
    float su = 0;
    int sp = SP_NONE;
    if (S.music && S.cur != E_CHEER && motion != MO_NONE && music && music->playing)
        sp = fx_special(S.beat, music->seq, music->style, &su);
    if (sp != SP_NONE) {
        pose_t q = special_pose(sp, su);
        float w = fminf(ease(su / 0.3f), ease((FX_SPECIAL - su) / 0.4f));
        float *pt = &target.hx;
        const float *pq = &q.hx;
        for (int i = 0; i < POSE_N; i++) pt[i] += (pq[i] - pt[i]) * w;
    }

    // No smoothing while dancing (it would put the moves behind the beat); a change of dance
    // cross-fades from where the face was.
    if (motion != S.pose_motion) {
        S.pose_from = S.pose;
        S.pose_t0 = t;
        S.pose_motion = motion;
    }
    float u = ease((float)((t - S.pose_t0) / 0.35));
    float *pp = &S.pose.hx;
    const float *pf = &S.pose_from.hx, *pw = &target.hx;
    for (int i = 0; i < POSE_N; i++) pp[i] = pf[i] + (pw[i] - pf[i]) * u;

    build(t, blink_amount(t));
}
