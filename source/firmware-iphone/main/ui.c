// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

// The screen (240x240). The phone app sets two screens, the normal one and the one shown while a
// track plays (and for a while after it pauses), each with up to six widgets in boxes (settings.h):
//   face     the animated face (face.c), scaled to its box
//   clock    time, seconds, date, connection status
//   media    now playing: app, title, artist, progress (and a small clock if the screen has none)
//   weather  what the phone app last sent: icon, temperature, condition, high / low, place
//   lyrics   the line being sung (lyrics.h), and the next one
//   notify   the latest message notification (notify.h)
//   analog   a clock with hands
//   dday     days until / since a date the user set
//   memo     a short text the user wrote
//   calendar this month (tall box) or this week (short box)
//   eq       bars that bounce to the beat (still waves when nothing plays)
// Default: face (240 x 132) over clock (240 x 108); while music plays, face over media. Each widget picks a full, compact or one-line
// form for the size of its box. A new notification pops up for a few seconds beside the face.
// Background decorations (stars, snow, ...) are drawn behind everything.
//
// Each frame is described as a short list of drawing operations, then rendered in 16-row
// bands; a band is sent to the LCD only if it changed.

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#include "board.h"
#include "lcd.h"
#include "font.h"
#include "media.h"
#include "ble.h"
#include "face.h"
#include "settings.h"
#include "notify.h"
#include "lyrics.h"
#include "beatfx.h"
#include "ui.h"

#define PAUSE_HOLD_US (10 * 1000000LL)   // after a pause the music screen stays this long
#define BEAT_LEAD_S   0.08f              // the face moves this much ahead (smoothing + LCD delay)
#define FRAME_MS      50                 // ~20 fps for the face
#define WAITING_TEXT  tx("Waiting for Phone · PC", "Phone · PC 연결 대기 중")

#define BAND_H 16
#define NBANDS (LCD_H / BAND_H)

#define C_BG     RGB565(8, 10, 14)
#define C_FG     RGB565(235, 240, 245)
#define C_DIM    RGB565(130, 140, 150)
#define C_ACCENT RGB565(0, 230, 200)
#define C_TRACK  RGB565(45, 52, 60)
#define C_SUN    RGB565(255, 196, 40)
#define C_MOON   RGB565(255, 236, 170)
#define C_CLOUD  RGB565(205, 215, 228)
#define C_DCLOUD RGB565(130, 142, 158)
#define C_RAIN   RGB565(70, 160, 255)
#define C_BOLT   RGB565(255, 220, 0)
#define C_CARD   RGB565(24, 28, 38)
#define C_LYRIC  RGB565(255, 205, 235)
#define C_SUNDAY RGB565(255, 120, 120)
#define C_SATDAY RGB565(120, 170, 255)

#define WEATHER_OLD_US (6 * 3600 * 1000000LL)   // older weather is not shown

// ---------------------------------------------------------------- drawing operations

enum { OP_RECT, OP_TEXT, OP_PLAY, OP_CIRCLE, OP_TRI, OP_LINE };

typedef struct {
    uint8_t kind;
    uint8_t font;
    uint16_t color;
    int16_t x, y, w, h; // rect; for text: clip box x..x+w, y = line top
    int16_t scroll;     // text pen starts at x - scroll
    int16_t p[6];       // circle: centre x, y, radius (Q4); triangle: three points;
                        // line: x0, y0, x1, y1, half width (Q4)
    const char *str;
} op_t;

#define MAX_OPS 320      // six busy widgets + effects + a pop-up
static op_t s_ops[MAX_OPS];
static int s_nops;
static int s_nbg;       // the first s_nbg ops are background decorations, drawn under the face

static op_t *new_op(void) { return s_nops < MAX_OPS ? &s_ops[s_nops++] : NULL; }

// Filled, anti-aliased circle (coordinates may be fractional)
static void add_circle(float cx, float cy, float r, uint16_t c)
{
    op_t *o = new_op();
    if (!o) return;
    *o = (op_t){.kind = OP_CIRCLE, .x = (int)(cx - r) - 1, .y = (int)(cy - r) - 1, .w = (int)(2 * r) + 3,
                .h = (int)(2 * r) + 3, .color = c};
    o->p[0] = (int16_t)lroundf(cx * 16);
    o->p[1] = (int16_t)lroundf(cy * 16);
    o->p[2] = (int16_t)lroundf(r * 16);
}

static void add_tri(int x0, int y0, int x1, int y1, int x2, int y2, uint16_t c)
{
    op_t *o = new_op();
    if (!o) return;
    int lo = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2);
    int hi = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);
    *o = (op_t){.kind = OP_TRI, .y = (int16_t)lo, .h = (int16_t)(hi - lo + 1), .color = c,
                .p = {(int16_t)x0, (int16_t)y0, (int16_t)x1, (int16_t)y1, (int16_t)x2, (int16_t)y2}};
}

// A stroke with round ends from (x0, y0) to (x1, y1), width wd
static void add_line(float x0, float y0, float x1, float y1, float wd, uint16_t c)
{
    op_t *o = new_op();
    if (!o) return;
    float r = wd / 2 + 1;
    float lo_x = fminf(x0, x1) - r, hi_x = fmaxf(x0, x1) + r, lo_y = fminf(y0, y1) - r, hi_y = fmaxf(y0, y1) + r;
    *o = (op_t){.kind = OP_LINE, .x = (int16_t)lo_x, .y = (int16_t)lo_y, .w = (int16_t)(hi_x - lo_x + 2),
                .h = (int16_t)(hi_y - lo_y + 2), .color = c};
    o->p[0] = (int16_t)lroundf(x0 * 16);
    o->p[1] = (int16_t)lroundf(y0 * 16);
    o->p[2] = (int16_t)lroundf(x1 * 16);
    o->p[3] = (int16_t)lroundf(y1 * 16);
    o->p[4] = (int16_t)lroundf(wd * 8);
}

static void add_rect(int x, int y, int w, int h, uint16_t c)
{
    if (w <= 0 || h <= 0) return;
    op_t *o = new_op();
    if (o) *o = (op_t){.kind = OP_RECT, .x = (int16_t)x, .y = (int16_t)y, .w = (int16_t)w, .h = (int16_t)h, .color = c};
}

static void add_text(int font, int x, int y, int clip_w, const char *s, uint16_t c, int scroll)
{
    op_t *o = new_op();
    if (o) *o = (op_t){.kind = OP_TEXT, .x = (int16_t)x, .y = (int16_t)y, .w = (int16_t)clip_w,
                       .h = (int16_t)font_line_h(font), .color = c, .font = (uint8_t)font, .str = s,
                       .scroll = (int16_t)scroll};
}

static void add_play(int x, int y, int w, int h, uint16_t c)
{
    op_t *o = new_op();
    if (o) *o = (op_t){.kind = OP_PLAY, .x = (int16_t)x, .y = (int16_t)y, .w = (int16_t)w, .h = (int16_t)h, .color = c};
}

// ---------------------------------------------------------------- text helpers

static uint32_t utf8_next(const char **ps)
{
    const uint8_t *s = (const uint8_t *)*ps;
    uint32_t c = s[0];
    if (c < 0x80) { *ps += 1; return c; }
    if ((c & 0xC0) == 0x80) { *ps += 1; return 0xFFFD; }
    int n = c >= 0xF0 ? 4 : c >= 0xE0 ? 3 : 2;
    c &= 0xFF >> (n + 1);
    for (int i = 1; i < n; i++) {
        if ((s[i] & 0xC0) != 0x80) { *ps += i; return 0xFFFD; }
        c = (c << 6) | (s[i] & 0x3F);
    }
    *ps += n;
    return c;
}

// Emoji, their joiners / variation selectors and other symbols the fonts lack are left out
// (messages are full of them); any other missing character shows as "?".
static bool invisible(uint32_t cp)
{
    return cp == 0x200D || (cp >= 0xFE00 && cp <= 0xFE0F) || cp >= 0x1F000 ||
           (cp >= 0x2600 && cp <= 0x27BF && cp != 0x2605 && cp != 0x2606 && cp != 0x266A && cp != 0x266B) ||
           (cp >= 0x2B00 && cp <= 0x2BFF) || cp == 0x20E3;
}

static bool glyph_or_fallback(int font, uint32_t cp, glyph_t *g)
{
    if (font_glyph(font, cp, g)) return true;
    return !invisible(cp) && font_glyph(font, '?', g);
}

static int text_width(int font, const char *s)
{
    int w = 0;
    glyph_t g;
    while (*s) {
        uint32_t cp = utf8_next(&s);
        if (glyph_or_fallback(font, cp, &g)) w += g.adv;
    }
    return w;
}

// Pixel offset for text that is wider than its box: pause, scroll left, pause, scroll back.
static int marquee(int text_w, int box_w, double t)
{
    if (text_w <= box_w) return 0;
    double over = text_w - box_w + 6, speed = 30.0, pause = 1.5;
    double run = over / speed;
    double x = fmod(t, 2 * pause + 2 * run);
    if (x < pause) return 0;
    if (x < pause + run) return (int)((x - pause) * speed);
    if (x < 2 * pause + run) return (int)over;
    return (int)(over - (x - 2 * pause - run) * speed);
}

// ---------------------------------------------------------------- band renderer

static inline uint16_t blend(uint16_t bg, uint16_t fg, int a)
{
    int rb = bg >> 11, gb = (bg >> 5) & 63, bb = bg & 31;
    int rf = fg >> 11, gf = (fg >> 5) & 63, bf = fg & 31;
    int r = (rf * a + rb * (255 - a)) / 255;
    int g = (gf * a + gb * (255 - a)) / 255;
    int b = (bf * a + bb * (255 - a)) / 255;
    return (uint16_t)((r << 11) | (g << 5) | b);
}

static void draw_glyph(uint16_t *band, int y0, int gx, int gy, const glyph_t *g, uint16_t color, int cx0, int cx1)
{
    int maxv = (1 << g->bpp) - 1;
    for (int row = 0; row < g->h; row++) {
        int sy = gy + row;
        if (sy < y0 || sy >= y0 + BAND_H) continue;
        uint16_t *line = band + (sy - y0) * LCD_W;
        for (int col = 0; col < g->w; col++) {
            int sx = gx + col;
            if (sx < cx0 || sx >= cx1 || sx < 0 || sx >= LCD_W) continue;
            int bit = (row * g->w + col) * g->bpp;
            int v = (g->bits[bit >> 3] >> (8 - g->bpp - (bit & 7))) & maxv;
            if (!v) continue;
            line[sx] = (v == maxv) ? color : blend(line[sx], color, v * 255 / maxv);
        }
    }
}

static void render_text(uint16_t *band, int y0, const op_t *op)
{
    if (op->y + op->h <= y0 || op->y >= y0 + BAND_H) return;
    int cx0 = op->x, cx1 = op->x + op->w;
    int pen = op->x - op->scroll;
    const char *s = op->str;
    glyph_t g;
    while (*s && pen < cx1) {
        uint32_t cp = utf8_next(&s);
        if (!glyph_or_fallback(op->font, cp, &g)) continue;
        int gx = pen + g.x, gy = op->y + g.y;
        if (g.w && gx + g.w > cx0 && gy < y0 + BAND_H && gy + g.h > y0) {
            draw_glyph(band, y0, gx, gy, &g, op->color, cx0, cx1);
        }
        pen += g.adv;
    }
}

// 4x4 supersampled coverage of a circle (Q4 coordinates) per pixel
static void render_circle(uint16_t *band, int y0, const op_t *op)
{
    int cx = op->p[0], cy = op->p[1], r = op->p[2];
    int r2 = r * r;
    for (int y = op->y; y < op->y + op->h; y++) {
        if (y < y0 || y >= y0 + BAND_H || y < 0) continue;
        uint16_t *line = band + (y - y0) * LCD_W;
        for (int x = op->x < 0 ? 0 : op->x; x < op->x + op->w && x < LCD_W; x++) {
            int n = 0;
            for (int sy = 0; sy < 4; sy++) {
                int dy = y * 16 + sy * 4 + 2 - cy;
                for (int sx = 0; sx < 4; sx++) {
                    int dx = x * 16 + sx * 4 + 2 - cx;
                    n += dx * dx + dy * dy <= r2;
                }
            }
            if (n == 16) line[x] = op->color;
            else if (n) line[x] = blend(line[x], op->color, n * 255 / 16);
        }
    }
}

// Triangle, pixel centres inside (small shapes only: weather icons)
static void render_tri(uint16_t *band, int y0, const op_t *op)
{
    const int16_t *p = op->p;
    int x_lo = p[0], x_hi = p[0];
    for (int i = 2; i < 6; i += 2) {
        if (p[i] < x_lo) x_lo = p[i];
        if (p[i] > x_hi) x_hi = p[i];
    }
    int area = (p[2] - p[0]) * (p[5] - p[1]) - (p[3] - p[1]) * (p[4] - p[0]);
    if (!area) return;
    for (int y = op->y; y < op->y + op->h; y++) {
        if (y < y0 || y >= y0 + BAND_H || y < 0) continue;
        uint16_t *line = band + (y - y0) * LCD_W;
        for (int x = x_lo < 0 ? 0 : x_lo; x <= x_hi && x < LCD_W; x++) {
            int px = 2 * x + 1, py = 2 * y + 1, ok = 1;
            for (int e = 0; e < 3 && ok; e++) {
                int ax = 2 * p[2 * e], ay = 2 * p[2 * e + 1], bx = 2 * p[(2 * e + 2) % 6], by = 2 * p[(2 * e + 3) % 6];
                int c = (bx - ax) * (py - ay) - (by - ay) * (px - ax);
                ok = area > 0 ? c >= 0 : c <= 0;
            }
            if (ok) line[x] = op->color;
        }
    }
}

static uint32_t isqrt_u32(uint32_t n)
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

// Round-ended stroke (Q4 coordinates), anti-aliased by the distance from its centre line
static void render_line(uint16_t *band, int y0, const op_t *op)
{
    int ax = op->p[0], ay = op->p[1], dx = op->p[2] - ax, dy = op->p[3] - ay, half = op->p[4];
    int64_t len2 = (int64_t)dx * dx + (int64_t)dy * dy;
    int64_t lim = (int64_t)(half + 16) * (half + 16);
    for (int y = op->y; y < op->y + op->h; y++) {
        if (y < y0 || y >= y0 + BAND_H || y < 0) continue;
        uint16_t *line = band + (y - y0) * LCD_W;
        int qy = y * 16 + 8 - ay;
        for (int x = op->x < 0 ? 0 : op->x; x < op->x + op->w && x < LCD_W; x++) {
            int qx = x * 16 + 8 - ax;
            int64_t t = (int64_t)qx * dx + (int64_t)qy * dy, d2;
            if (len2 == 0 || t <= 0) {
                d2 = (int64_t)qx * qx + (int64_t)qy * qy;
            } else if (t >= len2) {
                int64_t ex = qx - dx, ey = qy - dy;
                d2 = ex * ex + ey * ey;
            } else {
                int64_t cr = (int64_t)qx * dy - (int64_t)qy * dx;
                d2 = cr * cr / len2;
            }
            if (d2 >= lim) continue;
            int d = (int)isqrt_u32((uint32_t)d2);
            int a = (half + 8 - d) * 255 / 16;
            if (a <= 0) continue;
            line[x] = a >= 255 ? op->color : blend(line[x], op->color, a);
        }
    }
}

// Rectangle, or (OP_PLAY) a right-pointing triangle in the rectangle
static void render_rect(uint16_t *band, int y0, const op_t *op)
{
    for (int y = op->y; y < op->y + op->h; y++) {
        if (y < y0 || y >= y0 + BAND_H) continue;
        int x0 = op->x, x1 = op->x + op->w;
        if (op->kind == OP_PLAY) {
            int half = op->h - 1;
            int d = abs(2 * (y - op->y) - half);
            x1 = op->x + (half ? op->w * (half - d) / half : op->w);
        }
        uint16_t *line = band + (y - y0) * LCD_W;
        for (int x = x0 < 0 ? 0 : x0; x < x1 && x < LCD_W; x++) line[x] = op->color;
    }
}

static void render_op(uint16_t *band, int y0, const op_t *op)
{
    if (op->y + op->h <= y0 || op->y >= y0 + BAND_H) return;
    switch (op->kind) {
    case OP_TEXT: render_text(band, y0, op); break;
    case OP_CIRCLE: render_circle(band, y0, op); break;
    case OP_TRI: render_tri(band, y0, op); break;
    case OP_LINE: render_line(band, y0, op); break;
    default: render_rect(band, y0, op); break;   // OP_RECT, OP_PLAY
    }
}

static void render_band(uint16_t *band, int y0)
{
    for (int i = 0; i < LCD_W * BAND_H; i++) band[i] = C_BG;
    for (int k = 0; k < s_nbg; k++) render_op(band, y0, &s_ops[k]);
    face_render(band, y0, BAND_H);
    for (int k = s_nbg; k < s_nops; k++) render_op(band, y0, &s_ops[k]);
}

// ---------------------------------------------------------------- the screen

static const char *WEEKDAY[7] = {"일", "월", "화", "수", "목", "금", "토"};
static const char *WX_NAME[WX_COUNT] = {"맑음", "구름 조금", "흐림", "안개", "비", "눈", "뇌우"};
// English (the default; settings_t.korean picks the Korean above)
static const char *WEEKDAY_EN[7] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
static const char *WEEKDAY_EN1[7] = {"S", "M", "T", "W", "T", "F", "S"};   // calendar columns
static const char *MONTH_EN[12] = {"January", "February", "March", "April", "May", "June", "July",
                                   "August", "September", "October", "November", "December"};
static const char *WX_NAME_EN[WX_COUNT] = {"Clear", "Partly cloudy", "Cloudy", "Fog", "Rain", "Snow", "Thunder"};

// Where the ink of each font starts below the line top, and how tall it is (digits / text)
static const int INK_TOP[FONT_COUNT] = {3, 4, 27, 9, 15};
static const int INK_H[FONT_COUNT] = {14, 17, 49, 17, 27};
#define LINE_SMALL 19        // line spacing of wrapped text
#define LINE_TITLE 24

static media_t s_m;
static settings_t s_cfg;

// The screen's own texts: English, or Korean when the app picked it
static const char *tx(const char *en, const char *ko) { return s_cfg.korean ? ko : en; }
static const char *weekday_letter(int d) { return s_cfg.korean ? WEEKDAY[d] : WEEKDAY_EN1[d]; }
static weather_t s_wx;
static notif_t s_nt;
static struct tm s_tm;
static bool s_synced;
static int64_t s_now_us;
static double s_t;
static float s_pos;          // where the shown track is now (s)
static float s_beat;         // beats into the track (fractional part = phase)
static bool s_beating;       // music is playing: s_beat means something
static bool s_have_lyrics;   // the shown track has lyrics (and the user wants them)
static bool s_lyrics_row;    // the layout has a lyrics widget: the music widgets keep the artist
static int s_bx, s_bw = LCD_W;   // the box of the widget being drawn: left edge and width
#define BX s_bx
#define BR (s_bx + s_bw)

// text the ops point to: one buffer per use, valid for the frame
static char s_status[48], s_date[48], s_hm[8], s_sec[4], s_small_hm[8], s_pos_txt[16], s_dur_txt[16],
    s_state[48], s_ampm[8], s_temp[8], s_wx_line[64], s_wx_line2[64];
static char s_lyric[160], s_lyric_next[160];
static char s_nt_line[2][256], s_nt_age[24], s_dday_big[16], s_dday_date[32], s_cal_head[32], s_date2[48];
// Wrapped lines. Ops only point at text, so every widget that wraps keeps its own lines:
#define WRAP_LYRICS 0    // 3 lines
#define WRAP_NOTIFY 3    // 3 lines (the notification widget; the pop-up uses the next 3)
#define WRAP_MEMO   9    // up to 7 lines
#define WRAP_LINES  16
static char s_wrap[WRAP_LINES][128];

static void mmss(char *out, size_t cap, float sec)
{
    int s = sec > 0 ? (int)sec : 0;
    snprintf(out, cap, "%d:%02d", (s / 60) % 1000, s % 60);
}

// text whose ink starts at ink_y
static void text_at(int font, int x, int ink_y, int clip_w, const char *s, uint16_t c, int scroll)
{
    add_text(font, x, ink_y - INK_TOP[font], clip_w, s, c, scroll);
}

// One line that scrolls when it is too wide, centred when it fits
static void line_fit(int font, int x, int ink_y, int box, const char *s, uint16_t c)
{
    int w = text_width(font, s);
    if (w <= box) text_at(font, x + (box - w) / 2, ink_y, w + 2, s, c, 0);
    else text_at(font, x, ink_y, box, s, c, marquee(w, box, s_t));
}

// Centred in the widget's box (scrolls if it does not fit)
static void centered(int font, int ink_y, const char *s, uint16_t c) { line_fit(font, BX + 4, ink_y, s_bw - 8, s, c); }

// Breaks s into lines at most width wide (at spaces when it can, else anywhere: Korean has no
// need for spaces) into s_wrap from line `first`. At most max lines; the last one ends in "…"
// if the text does not fit. Returns how many lines it used.
static int wrap(int font, const char *s, int width, int first, int max)
{
    int n = 0;
    if (first + max > WRAP_LINES) max = WRAP_LINES - first;
    while (*s == ' ') s++;
    while (*s && n < max) {
        char *out = s_wrap[first + n];
        const char *p = s, *cut = NULL, *space = NULL;
        int w = 0;
        glyph_t g;
        while (*p) {
            const char *q = p;
            uint32_t cp = utf8_next(&q);
            if (cp == '\n') break;
            int a = glyph_or_fallback(font, cp, &g) ? g.adv : 0;
            if (w + a > width) { cut = p; break; }
            w += a;
            if (cp == ' ') space = p;
            p = q;
        }
        const char *end = *p == '\n' ? p : (cut ? (space && space > s ? space : cut) : p);
        if (end == s && *s != '\n') {   // a single character wider than the line: it gets a line of its own
            end = s;
            utf8_next(&end);
        }
        size_t len = (size_t)(end - s) < sizeof s_wrap[0] - 4 ? (size_t)(end - s) : sizeof s_wrap[0] - 4;
        memcpy(out, s, len);
        out[len] = 0;
        s = end;
        while (*s == ' ' || *s == '\n') s++;
        n++;
        if (*s && n == max) {    // more text than lines: end the last line with "…"
            int lw = text_width(font, out), ew = text_width(font, "…");
            while (len > 0 && lw + ew > width) {
                do len--; while (len > 0 && ((uint8_t)out[len] & 0xC0) == 0x80);
                out[len] = 0;
                lw = text_width(font, out);
            }
            strlcat(out, "…", sizeof s_wrap[0]);
        }
    }
    return n;
}

// "iPhone 연결됨", "iPhone · PC 연결됨", ...
static void connected_text(uint8_t devices, int room)
{
    static const struct { uint8_t bit; const char *name; } DEV[] = {
        {DEV_IPHONE, "iPhone"}, {DEV_PHONE, "Phone"}, {DEV_PC, "PC"},
    };
    s_status[0] = 0;
    for (size_t i = 0; i < sizeof DEV / sizeof DEV[0]; i++) {
        if (!(devices & DEV[i].bit)) continue;
        if (s_status[0]) strlcat(s_status, " · ", sizeof s_status);
        strlcat(s_status, DEV[i].name, sizeof s_status);
    }
    size_t names = strlen(s_status);
    strlcat(s_status, tx(" connected", " 연결됨"), sizeof s_status);
    if (!s_cfg.korean && text_width(FONT_SMALL, s_status) > room) {   // English, narrow box: the short form
        s_status[names] = 0;
        strlcat(s_status, " linked", sizeof s_status);
    }
}

// hours and minutes as set (12 / 24 h), into buf; also s_ampm ("AM" / "PM" or "오전" / "오후")
static void format_hm(char *buf, size_t cap)
{
    if (!s_synced) {
        strlcpy(buf, "--:--", cap);
        s_ampm[0] = 0;
        return;
    }
    int h = s_tm.tm_hour;
    if (s_cfg.clock_24h) {
        snprintf(buf, cap, "%02d:%02d", h % 100, s_tm.tm_min % 100);
        s_ampm[0] = 0;
    } else {
        snprintf(buf, cap, "%d:%02d", h % 12 ? h % 12 : 12, s_tm.tm_min % 100);
        if (s_cfg.ampm_en) strlcpy(s_ampm, h < 12 ? "AM" : "PM", sizeof s_ampm);
        else strlcpy(s_ampm, h < 12 ? "오전" : "오후", sizeof s_ampm);
    }
}

// Into out: "Thursday, December 10" ("12월 10일 목요일"), or "Thu, Dec 10" ("12월 10일 (목)") when that
// is wider than room; empty before the time is known
static void format_date(char *out, size_t cap, int room)
{
    out[0] = 0;
    if (!s_synced) return;
    int mon = s_tm.tm_mon + 1, day = s_tm.tm_mday;
    if (!s_cfg.korean) {
        const char *wd = WEEKDAY_EN[s_tm.tm_wday % 7], *mn = MONTH_EN[(mon - 1) % 12];
        snprintf(out, cap, "%s, %s %d", wd, mn, day);
        if (text_width(FONT_SMALL, out) > room) snprintf(out, cap, "%.3s, %.3s %d", wd, mn, day);
        return;
    }
    const char *wd = WEEKDAY[s_tm.tm_wday % 7];
    snprintf(out, cap, "%d월 %d일 %s요일", mon, day, wd);
    if (text_width(FONT_SMALL, out) > room) snprintf(out, cap, "%d월 %d일 (%s)", mon, day, wd);
}

// AM / PM in its font: the digit font has "AMP", Korean needs a text font
static int ampm_font(void) { return s_cfg.ampm_en ? FONT_SEC : FONT_TITLE; }

// ---- clock: status, big time, date / one line. AM / PM and seconds stand to the right of the
// time; in a narrow box the time is smaller and they go on a line of their own under it.

static void widget_clock(int y, int h)
{
    format_hm(s_hm, sizeof s_hm);
    snprintf(s_sec, sizeof s_sec, "%02d", s_tm.tm_sec % 100);
    format_date(s_date, sizeof s_date, s_bw - 8);
    bool secs = s_cfg.seconds && s_synced;
    int af = ampm_font();
    int w_ap = s_ampm[0] ? text_width(af, s_ampm) : 0, w_sec = secs ? text_width(FONT_SEC, s_sec) : 0;
    int side = w_sec > w_ap ? w_sec : w_ap, room = s_bw - 8;

    if (h >= 56) {
        int tf = FONT_TIME, w_hm = text_width(FONT_TIME, s_hm);
        bool beside = w_hm + (side ? 8 + side : 0) <= room;
        if (!beside) {
            tf = FONT_MID;
            w_hm = text_width(FONT_MID, s_hm);
        }
        if (w_hm <= room) {
            bool extra = !beside && side;   // AM / PM and seconds on their own line
            int need = INK_H[tf] + (extra ? 8 + INK_H[FONT_SEC] : 0);
            bool date = s_date[0] && h >= need + 10 + INK_H[FONT_SMALL];
            if (date) need += 10 + INK_H[FONT_SMALL];
            bool status = h >= need + INK_H[FONT_SMALL] + 8 + 4;
            if (status) need += INK_H[FONT_SMALL] + 8;
            int iy = y + (h - need) / 2;
            if (status) {
                if (s_m.devices) {
                    connected_text(s_m.devices, s_bw - 8);
                    centered(FONT_SMALL, iy, s_status, C_ACCENT);
                } else {
                    centered(FONT_SMALL, iy, WAITING_TEXT, C_DIM);
                }
                iy += INK_H[FONT_SMALL] + 8;
            }
            int total = w_hm + (beside && side ? 8 + side : 0);
            int x = BX + (s_bw - total) / 2;
            text_at(tf, x, iy, w_hm + 2, s_hm, C_FG, 0);
            if (beside && side) {
                int sx = x + w_hm + 8;
                if (w_ap) text_at(af, sx, iy + 1, w_ap + 4, s_ampm, C_ACCENT, 0);
                if (w_sec) text_at(FONT_SEC, sx, iy + INK_H[tf] - INK_H[FONT_SEC], w_sec + 4, s_sec,
                                   w_ap ? C_DIM : C_ACCENT, 0);
            }
            iy += INK_H[tf];
            if (extra) {
                iy += 8;
                int we = w_ap + (w_ap && w_sec ? 8 : 0) + w_sec;
                int ex = BX + (s_bw - we) / 2;
                if (w_ap) text_at(af, ex, iy, w_ap + 2, s_ampm, C_ACCENT, 0);
                if (w_sec) text_at(FONT_SEC, ex + we - w_sec, iy, w_sec + 2, s_sec, w_ap ? C_DIM : C_ACCENT, 0);
                iy += INK_H[FONT_SEC];
            }
            if (date) centered(FONT_SMALL, iy + 10, s_date, C_DIM);
            return;
        }
    }
    // one line: 2:43 PM · date (the date only when there is room)
    int iy = y + (h - INK_H[FONT_SEC]) / 2;
    int w_hm = text_width(FONT_SEC, s_hm);
    const char *d = s_date[0] ? s_date : (s_m.devices ? "" : WAITING_TEXT);
    int w_d = text_width(FONT_SMALL, d);
    int total = w_hm + (w_ap ? 5 + w_ap : 0);
    if (w_d && total + 12 + w_d > s_bw - 16) w_d = 0;
    if (w_d) total += 12 + w_d;
    int x = BX + (s_bw - total) / 2;
    text_at(FONT_SEC, x, iy, w_hm + 2, s_hm, C_FG, 0);
    x += w_hm;
    if (w_ap) {
        text_at(af, x + 5, iy, w_ap + 2, s_ampm, C_ACCENT, 0);
        x += 5 + w_ap;
    }
    if (w_d) text_at(FONT_SMALL, x + 12, iy + INK_H[FONT_SEC] - INK_H[FONT_SMALL], w_d + 2, d, C_DIM, 0);
}

// ---- now playing: full (app + small clock, title, artist or lyric, progress), compact, one line

static void progress_bar(int x, int y, int w)
{
    add_rect(x, y, w, 4, C_TRACK);
    if (s_m.duration > 0) add_rect(x, y, (int)(w * s_pos / s_m.duration), 4, C_ACCENT);
}

static void play_icon(int x, int y, uint16_t c)
{
    if (s_m.playing) {
        add_play(x, y, 9, 11, c);
    } else {
        add_rect(x, y, 3, 11, c);
        add_rect(x + 6, y, 3, 11, c);
    }
}

// The music rows show the lyric themselves when there are lyrics and no lyrics row
static bool lyric_in_media(void) { return s_have_lyrics && !s_lyrics_row; }

// The lyric line to show (or the artist when there are no lyrics), and its colour
static const char *second_line(uint16_t *c)
{
    if (lyric_in_media()) {
        *c = C_LYRIC;
        return s_lyric[0] ? s_lyric : "♪";
    }
    *c = C_DIM;
    return s_m.artist;
}

static void widget_media(int y, int h, bool small_clock)
{
    const int box = s_bw - 24;
    uint16_t state_c = s_m.playing ? C_ACCENT : C_DIM, c2;
    if (!s_m.has_track) {
        centered(FONT_SMALL, y + (h - INK_H[FONT_SMALL]) / 2, tx("Nothing playing", "재생 중인 음악 없음"), C_DIM);
        return;
    }
    const char *line2 = second_line(&c2);
    if (h >= 96) {
        int iy = y + (h - 94) / 2;   // ink of the top row
        int clock_x = BR - 12;
        if (small_clock && s_synced) {
            format_hm(s_small_hm, sizeof s_small_hm);
            int w = text_width(FONT_SEC, s_small_hm);
            clock_x -= w;
            text_at(FONT_SEC, clock_x, iy - 2, w + 2, s_small_hm, C_FG, 0);
        }
        play_icon(BX + 14, iy + 1, state_c);
        strlcpy(s_state, s_m.app[0] ? s_m.app : (s_m.playing ? tx("Playing", "재생 중") : tx("Paused", "일시정지")), sizeof s_state);
        if (lyric_in_media() && s_m.artist[0]) {   // the artist moves up next to the app
            strlcat(s_state, " · ", sizeof s_state);
            strlcat(s_state, s_m.artist, sizeof s_state);
        }
        text_at(FONT_SMALL, BX + 30, iy, clock_x - 8 - (BX + 30), s_state, state_c, 0);
        text_at(FONT_TITLE, BX + 12, iy + 23, box, s_m.title, C_FG, marquee(text_width(FONT_TITLE, s_m.title), box, s_t));
        text_at(FONT_SMALL, BX + 12, iy + 50, box, line2, c2, marquee(text_width(FONT_SMALL, line2), box, s_t));

        mmss(s_pos_txt, sizeof s_pos_txt, s_pos);
        if (s_m.duration > 0) mmss(s_dur_txt, sizeof s_dur_txt, s_m.duration);
        else strlcpy(s_dur_txt, "--:--", sizeof s_dur_txt);
        int wp = text_width(FONT_SMALL, s_pos_txt), wd = text_width(FONT_SMALL, s_dur_txt);
        text_at(FONT_SMALL, BX + 12, iy + 77, wp + 2, s_pos_txt, C_FG, 0);
        text_at(FONT_SMALL, BR - 12 - wd, iy + 77, wd + 2, s_dur_txt, C_DIM, 0);
        int bx = BX + 12 + wp + 8;
        progress_bar(bx, iy + 83, BR - 12 - wd - 8 - bx);
        return;
    }
    if (h >= 60) {   // title, artist or lyric, bar
        int iy = y + (h - 52) / 2;
        int clock_w = 0;
        if (small_clock && s_synced) {
            format_hm(s_small_hm, sizeof s_small_hm);
            clock_w = text_width(FONT_SMALL, s_small_hm) + 8;
            text_at(FONT_SMALL, BR - 12 - clock_w + 8, iy + 2, clock_w, s_small_hm, C_DIM, 0);
        }
        play_icon(BX + 12, iy + 3, state_c);
        int tb = box - 16 - clock_w;
        text_at(FONT_TITLE, BX + 28, iy, tb, s_m.title, C_FG, marquee(text_width(FONT_TITLE, s_m.title), tb, s_t));
        text_at(FONT_SMALL, BX + 12, iy + 26, box, line2, c2, marquee(text_width(FONT_SMALL, line2), box, s_t));
        progress_bar(BX + 12, iy + 48, box);
        return;
    }
    // one line + bar: the lyric if there is one
    int iy = y + (h - 24) / 2;
    play_icon(BX + 12, iy + 1, state_c);
    int tb = box - 16;
    bool lyric = lyric_in_media() && s_lyric[0];
    const char *t1 = lyric ? s_lyric : s_m.title;
    text_at(FONT_SMALL, BX + 28, iy, tb, t1, lyric ? C_LYRIC : C_FG, marquee(text_width(FONT_SMALL, t1), tb, s_t));
    progress_bar(BX + 12, iy + 20, box);
}

// ---- weather

static void cloud(float cx, float cy, float r, uint16_t c)
{
    add_circle(cx - 0.45f * r, cy + 0.15f * r, 0.5f * r, c);
    add_circle(cx + 0.1f * r, cy - 0.15f * r, 0.65f * r, c);
    add_circle(cx + 0.6f * r, cy + 0.2f * r, 0.45f * r, c);
    add_rect((int)(cx - 0.45f * r), (int)(cy + 0.15f * r), (int)(1.05f * r), (int)(0.5f * r), c);
}

static void sun(float cx, float cy, float r)
{
    for (int i = 0; i < 8; i++) {
        float a = i * (float)M_PI / 4;
        add_circle(cx + cosf(a) * r * 1.45f, cy + sinf(a) * r * 1.45f, fmaxf(1.2f, r * 0.16f), C_SUN);
    }
    add_circle(cx, cy, r, C_SUN);
}

static void moon(float cx, float cy, float r)
{
    add_circle(cx, cy, r, C_MOON);
    add_circle(cx + r * 0.5f, cy - r * 0.35f, r * 0.85f, C_BG);
}

// An icon about 2r across, centred on (cx, cy)
static void weather_icon(float cx, float cy, float r, uint8_t cond, bool night)
{
    switch (cond) {
    case WX_CLEAR:
        if (night) moon(cx, cy, r * 0.8f);
        else sun(cx, cy, r * 0.62f);
        break;
    case WX_PARTLY:
        if (night) moon(cx - r * 0.3f, cy - r * 0.3f, r * 0.55f);
        else sun(cx - r * 0.3f, cy - r * 0.3f, r * 0.42f);
        cloud(cx + r * 0.1f, cy + r * 0.25f, r * 0.75f, C_CLOUD);
        break;
    case WX_CLOUDY:
        cloud(cx - r * 0.3f, cy - r * 0.2f, r * 0.6f, C_DCLOUD);
        cloud(cx + r * 0.1f, cy + r * 0.15f, r * 0.8f, C_CLOUD);
        break;
    case WX_FOG:
        cloud(cx, cy - r * 0.25f, r * 0.75f, C_DCLOUD);
        for (int i = 0; i < 2; i++) {
            add_rect((int)(cx - r * 0.8f), (int)(cy + r * (0.35f + 0.3f * i)), (int)(r * 1.6f), 3, C_CLOUD);
        }
        break;
    case WX_RAIN:
    case WX_SNOW:
    case WX_THUNDER:
        cloud(cx, cy - r * 0.3f, r * 0.8f, cond == WX_THUNDER ? C_DCLOUD : C_CLOUD);
        if (cond == WX_RAIN) {
            for (int i = -1; i <= 1; i++) {
                int x = (int)(cx + i * r * 0.45f), y0 = (int)(cy + r * 0.35f);
                add_tri(x + 2, y0, x + 4, y0, x - 1, y0 + (int)(r * 0.5f) + 2, C_RAIN);
            }
        } else if (cond == WX_SNOW) {
            for (int i = -1; i <= 1; i++) {
                add_circle(cx + i * r * 0.45f, cy + r * (0.5f + 0.15f * (i & 1)), fmaxf(1.5f, r * 0.11f), C_FG);
            }
        } else {
            int x = (int)cx, y0 = (int)(cy + r * 0.15f), s = (int)(r * 0.3f) + 2;
            add_tri(x + s / 2, y0, x - s / 2, y0 + s, x + 1, y0 + s, C_BOLT);
            add_tri(x - 1, y0 + s - 1, x + s / 2 + 1, y0 + s - 1, x - s / 3, y0 + 2 * s + 2, C_BOLT);
        }
        break;
    }
}

// Tenths of a degree -> whole degrees, rounded
static int deg(int16_t t10) { return (t10 >= 0 ? t10 + 5 : t10 - 5) / 10; }

// "23" in a digit font, then a small ring for the degree sign. Returns the width.
static int big_temp(int font, int x, int ink_y, int16_t t10, uint16_t c)
{
    snprintf(s_temp, sizeof s_temp, "%d", deg(t10));
    int w = text_width(font, s_temp);
    text_at(font, x, ink_y, w + 2, s_temp, c, 0);
    float rr = font == FONT_TIME ? 5.5f : font == FONT_MID ? 4.0f : 3.0f;
    float th = font == FONT_TIME ? 2.6f : font == FONT_MID ? 2.0f : 1.5f;
    float dx = x + w + rr + 3, dy = ink_y + rr;
    add_circle(dx, dy, rr, c);
    add_circle(dx, dy, rr - th, C_BG);
    return w + (int)(2 * rr) + 5;
}

static void widget_weather(int y, int h)
{
    bool fresh = s_wx.valid && s_now_us - s_wx.at_us < WEATHER_OLD_US;
    if (!fresh) {
        centered(FONT_SMALL, y + (h - INK_H[FONT_SMALL]) / 2, s_bw >= 200 ? tx("Weather · needs the app", "날씨 · 앱이 연결되면 표시돼요") : tx("No weather", "날씨 없음"), C_DIM);
        return;
    }
    int wc = s_wx.cond < WX_COUNT ? s_wx.cond : 0;
    const char *cond = s_cfg.korean ? WX_NAME[wc] : WX_NAME_EN[wc];
    snprintf(s_wx_line2, sizeof s_wx_line2, tx("H %d° · L %d°", "최고 %d° · 최저 %d°"), deg(s_wx.hi10), deg(s_wx.lo10));

    if (h >= 96 && s_bw >= 200) {   // big icon on the left; place, temperature, high / low
        float r = fminf(32, h * 0.3f);
        weather_icon(BX + 60, y + h / 2.0f, r, s_wx.cond, s_wx.night);
        int x = BX + 112, box = BR - 8 - x;
        int content = INK_H[FONT_SMALL] + 8 + INK_H[FONT_TIME] + 10 + INK_H[FONT_SMALL];
        int iy = y + (h - content) / 2;
        strlcpy(s_wx_line, s_wx.place, sizeof s_wx_line);
        if (s_wx.place[0]) strlcat(s_wx_line, " · ", sizeof s_wx_line);
        strlcat(s_wx_line, cond, sizeof s_wx_line);
        text_at(FONT_SMALL, x, iy, box, s_wx_line, C_DIM, marquee(text_width(FONT_SMALL, s_wx_line), box, s_t));
        iy += INK_H[FONT_SMALL] + 8;
        big_temp(FONT_TIME, x, iy, s_wx.temp10, C_FG);
        iy += INK_H[FONT_TIME] + 10;
        text_at(FONT_SMALL, x, iy, box, s_wx_line2, C_DIM, 0);
        return;
    }
    if (h >= 96) {   // narrow and tall: icon, temperature, condition, stacked
        float r = fminf(22, h * 0.16f);
        int content = (int)(2 * r) + 8 + INK_H[FONT_MID] + 10 + INK_H[FONT_SMALL];
        int iy = y + (h - content) / 2;
        weather_icon(BX + s_bw / 2.0f, iy + r, r, s_wx.cond, s_wx.night);
        iy += (int)(2 * r) + 8;
        snprintf(s_temp, sizeof s_temp, "%d", deg(s_wx.temp10));
        int wt = text_width(FONT_MID, s_temp) + 13;   // with the degree ring
        big_temp(FONT_MID, BX + (s_bw - wt) / 2, iy, s_wx.temp10, C_FG);
        iy += INK_H[FONT_MID] + 10;
        snprintf(s_wx_line, sizeof s_wx_line, "%s %d°/%d°", cond, deg(s_wx.hi10), deg(s_wx.lo10));
        if (!s_cfg.korean && text_width(FONT_SMALL, s_wx_line) > s_bw - 8) {   // English, too wide: the icon says it
            snprintf(s_wx_line, sizeof s_wx_line, "%d°/%d°", deg(s_wx.hi10), deg(s_wx.lo10));
        }
        centered(FONT_SMALL, iy, s_wx_line, C_DIM);
        return;
    }
    if (h >= 56) {   // icon, temperature + condition, high / low and place
        float r = fminf(22, h * 0.32f);
        weather_icon(BX + 12 + r, y + h / 2.0f, r, s_wx.cond, s_wx.night);
        int x = BX + 24 + (int)(2 * r), box = BR - 8 - x;
        int content = INK_H[FONT_SEC] + 9 + INK_H[FONT_SMALL];
        int iy = y + (h - content) / 2;
        int w = big_temp(FONT_SEC, x, iy, s_wx.temp10, C_FG);
        text_at(FONT_SMALL, x + w + 8, iy + INK_H[FONT_SEC] - INK_H[FONT_SMALL], box - w - 8, cond, C_FG, 0);
        iy += INK_H[FONT_SEC] + 9;
        strlcpy(s_wx_line, s_wx_line2, sizeof s_wx_line);
        if (s_wx.place[0]) {
            strlcat(s_wx_line, " · ", sizeof s_wx_line);
            strlcat(s_wx_line, s_wx.place, sizeof s_wx_line);
        }
        text_at(FONT_SMALL, x, iy, box, s_wx_line, C_DIM, marquee(text_width(FONT_SMALL, s_wx_line), box, s_t));
        return;
    }
    // one line: icon 23° 맑음 · 25°/17° (the condition only when there is room)
    float r = fminf(13, h * 0.32f);
    int iy = y + (h - INK_H[FONT_SEC]) / 2;
    snprintf(s_wx_line, sizeof s_wx_line, "%s · %d°/%d°", cond, deg(s_wx.hi10), deg(s_wx.lo10));
    snprintf(s_temp, sizeof s_temp, "%d", deg(s_wx.temp10));
    int total = (int)(2 * r) + 10 + text_width(FONT_SEC, s_temp) + 12;
    int wl = text_width(FONT_SMALL, s_wx_line);
    bool line = total + 8 + wl <= s_bw - 16;
    if (line) total += 8 + wl;
    int x = BX + (s_bw - total) / 2;
    weather_icon(x + r, y + h / 2.0f, r, s_wx.cond, s_wx.night);
    x += (int)(2 * r) + 10;
    x += big_temp(FONT_SEC, x, iy, s_wx.temp10, C_FG) + 8;
    if (line) text_at(FONT_SMALL, x, iy + INK_H[FONT_SEC] - INK_H[FONT_SMALL], wl + 2, s_wx_line, C_DIM, 0);
}

// ---- lyrics: the line being sung (wrapped, big) and the next one

static void widget_lyrics(int y, int h)
{
    const int box = s_bw - 24;
    if (!s_m.has_track) {
        centered(FONT_SMALL, y + (h - INK_H[FONT_SMALL]) / 2, tx("Nothing playing", "재생 중인 음악 없음"), C_DIM);
        return;
    }
    if (!s_have_lyrics) {   // no lyrics: the title, and why
        if (h >= 56) {
            int iy = y + (h - (INK_H[FONT_TITLE] + 10 + INK_H[FONT_SMALL])) / 2;
            line_fit(FONT_TITLE, BX + 12, iy, box, s_m.title, C_FG);
            centered(FONT_SMALL, iy + INK_H[FONT_TITLE] + 10, s_cfg.lyrics_on ? tx("No lyrics", "가사 없음") : tx("Lyrics off", "가사 표시 꺼짐"), C_DIM);
        } else {
            line_fit(FONT_SMALL, BX + 12, y + (h - INK_H[FONT_SMALL]) / 2, box, s_m.title, C_DIM);
        }
        return;
    }
    const char *cur = s_lyric[0] ? s_lyric : "♪";
    if (h >= 64) {
        int max_lines = (h - 8 - (h >= 96 ? LINE_SMALL + 6 : 0)) / LINE_TITLE;
        if (max_lines < 1) max_lines = 1;
        if (max_lines > 3) max_lines = 3;
        int n = wrap(FONT_TITLE, cur, box, WRAP_LYRICS, max_lines);
        bool next = h >= 96 && s_lyric_next[0];
        int content = n * LINE_TITLE - (LINE_TITLE - INK_H[FONT_TITLE]) + (next ? 10 + INK_H[FONT_SMALL] : 0);
        int iy = y + (h - content) / 2;
        for (int i = 0; i < n; i++) centered(FONT_TITLE, iy + i * LINE_TITLE, s_wrap[WRAP_LYRICS + i], C_LYRIC);
        if (next) line_fit(FONT_SMALL, BX + 12, iy + n * LINE_TITLE - (LINE_TITLE - INK_H[FONT_TITLE]) + 10, box,
                           s_lyric_next, C_DIM);
        return;
    }
    line_fit(h >= 40 ? FONT_TITLE : FONT_SMALL, BX + 12, y + (h - INK_H[h >= 40 ? FONT_TITLE : FONT_SMALL]) / 2, box,
             cur, C_LYRIC);
}

// ---- notifications: the latest one (also the pop-up)

static void notify_age(void)
{
    int64_t s = (s_now_us - s_nt.at_us) / 1000000;
    if (s < 60) strlcpy(s_nt_age, tx("now", "방금"), sizeof s_nt_age);
    else if (s < 3600) snprintf(s_nt_age, sizeof s_nt_age, tx("%dm ago", "%d분 전"), (int)(s / 60));
    else if (s < 86400) snprintf(s_nt_age, sizeof s_nt_age, tx("%dh ago", "%d시간 전"), (int)(s / 3600));
    else snprintf(s_nt_age, sizeof s_nt_age, tx("%dd ago", "%d일 전"), (int)(s / 86400));
}

static void widget_notify(int y, int h, bool popup)
{
    const int x0 = BX + (popup ? 16 : 12), box = BR - x0 - 12;
    if (!s_nt.valid) {
        centered(FONT_SMALL, y + (h - INK_H[FONT_SMALL]) / 2, s_cfg.notify_on ? tx("No new alerts", "새 알림 없음") : tx("Alerts off", "알림 표시 꺼짐"), C_DIM);
        return;
    }
    uint16_t ac = notify_app_color(s_nt.app);
    const char *app = s_nt.app_name[0] ? s_nt.app_name : notify_app_name(s_nt.app, s_cfg.korean);
    uint16_t fg = s_nt.dismissed && !popup ? C_DIM : C_FG;
    notify_age();
    const int first = WRAP_NOTIFY + (popup ? 3 : 0);
    char *line = s_nt_line[popup];
    if (h >= 92) {   // app + age / sender / message on up to three lines
        int lines = (h - 8 - INK_H[FONT_SMALL] - 10 - LINE_TITLE) / LINE_SMALL;
        if (lines > 3) lines = 3;
        if (lines < 1) lines = 1;
        int n = s_nt.body[0] ? wrap(FONT_SMALL, s_nt.body, box, first, lines) : 0;
        int content = INK_H[FONT_SMALL] + 10 + INK_H[FONT_TITLE] + (n ? 9 + (n - 1) * LINE_SMALL + INK_H[FONT_SMALL] : 0);
        int iy = y + (h - content) / 2;
        add_circle(x0 + 4, iy + INK_H[FONT_SMALL] / 2.0f, 4, ac);
        int wa = text_width(FONT_SMALL, s_nt_age);
        text_at(FONT_SMALL, x0 + 14, iy, box - 14 - wa - 8, app, ac, 0);
        text_at(FONT_SMALL, BR - 12 - wa, iy, wa + 2, s_nt_age, C_DIM, 0);
        iy += INK_H[FONT_SMALL] + 10;
        const char *title = s_nt.title[0] ? s_nt.title : app;
        text_at(FONT_TITLE, x0, iy, box, title, fg, marquee(text_width(FONT_TITLE, title), box, s_t));
        iy += INK_H[FONT_TITLE] + 9;
        for (int i = 0; i < n; i++) text_at(FONT_SMALL, x0, iy + i * LINE_SMALL, box, s_wrap[first + i], C_DIM, 0);
        return;
    }
    if (h >= 52) {   // app · sender / message
        int iy = y + (h - (INK_H[FONT_TITLE] + 9 + INK_H[FONT_SMALL])) / 2;
        add_circle(x0 + 4, iy + INK_H[FONT_TITLE] / 2.0f, 4, ac);
        const char *title = s_nt.title[0] ? s_nt.title : app;
        text_at(FONT_TITLE, x0 + 14, iy, box - 14, title, fg, marquee(text_width(FONT_TITLE, title), box - 14, s_t));
        iy += INK_H[FONT_TITLE] + 9;
        snprintf(line, sizeof s_nt_line[0], "%s · %s", app, s_nt.body[0] ? s_nt.body : s_nt_age);
        text_at(FONT_SMALL, x0, iy, box, line, C_DIM, marquee(text_width(FONT_SMALL, line), box, s_t));
        return;
    }
    // one line: ● sender: message
    int iy = y + (h - INK_H[FONT_SMALL]) / 2;
    add_circle(x0 + 4, iy + INK_H[FONT_SMALL] / 2.0f, 4, ac);
    snprintf(line, sizeof s_nt_line[0], "%s%s%s", s_nt.title[0] ? s_nt.title : app, s_nt.body[0] ? ": " : "", s_nt.body);
    text_at(FONT_SMALL, x0 + 14, iy, box - 14, line, fg, marquee(text_width(FONT_SMALL, line), box - 14, s_t));
}

// ---- analog clock: a dial with hands; beside it the date when there is room

static void dial(float cx, float cy, float r)
{
    add_circle(cx, cy, r, C_TRACK);
    add_circle(cx, cy, r - 2, C_BG);
    for (int i = 0; i < 12; i++) {
        float a = i * (float)M_PI / 6;
        float rr = i % 3 == 0 ? fmaxf(1.6f, r * 0.05f) : fmaxf(1.0f, r * 0.03f);
        add_circle(cx + sinf(a) * r * 0.84f, cy - cosf(a) * r * 0.84f, rr, i % 3 == 0 ? C_FG : C_DIM);
    }
    if (!s_synced) {
        add_circle(cx, cy, fmaxf(2, r * 0.07f), C_DIM);
        return;
    }
    float sec = (float)s_tm.tm_sec, min = s_tm.tm_min + sec / 60, hr = (s_tm.tm_hour % 12) + min / 60;
    float ah = hr * (float)M_PI / 6, am = min * (float)M_PI / 30, as = sec * (float)M_PI / 30;
    add_line(cx, cy, cx + sinf(ah) * r * 0.5f, cy - cosf(ah) * r * 0.5f, fmaxf(3, r * 0.09f), C_FG);
    add_line(cx, cy, cx + sinf(am) * r * 0.74f, cy - cosf(am) * r * 0.74f, fmaxf(2.2f, r * 0.06f), C_FG);
    if (s_cfg.seconds) {
        add_line(cx - sinf(as) * r * 0.15f, cy + cosf(as) * r * 0.15f, cx + sinf(as) * r * 0.8f,
                 cy - cosf(as) * r * 0.8f, 1.4f, C_ACCENT);
    }
    add_circle(cx, cy, fmaxf(2.5f, r * 0.07f), C_ACCENT);
}

static void widget_analog(int y, int h)
{
    float r = fminf(fminf(h - 8, s_bw - 8) / 2.0f, 100);
    format_hm(s_hm, sizeof s_hm);
    int f = h >= 70 ? FONT_SEC : FONT_TITLE;
    int text_w = text_width(f, s_hm) + 40;   // the time (and AM / PM) beside a small dial
    if (r >= 70 || !s_synced || s_bw - (int)(2 * r) - 36 < text_w) {   // the dial on its own
        dial(BX + s_bw / 2.0f, y + h / 2.0f, r);
        return;
    }
    // a small dial on the left, digital time and date on the right
    float cx = BX + 14 + r;
    dial(cx, y + h / 2.0f, r);
    int x = (int)(cx + r) + 14, box = BR - 8 - x;
    int iy = y + (h - (INK_H[f] + (h >= 60 ? 9 + INK_H[FONT_SMALL] : 0))) / 2;
    int w = text_width(f, s_hm);
    text_at(f, x, iy, w + 2, s_hm, C_FG, 0);
    if (s_ampm[0]) {   // "AM" in the digit font next to big digits, else (and "오전") in the small text font
        int af = ampm_font() == FONT_SEC && f == FONT_SEC ? FONT_SEC : FONT_SMALL;
        text_at(af, x + w + 5, iy + INK_H[f] - INK_H[af], box - w - 5, s_ampm, C_ACCENT, 0);
    }
    if (h >= 60) {
        format_date(s_date2, sizeof s_date2, box);   // its own buffer: a clock widget may show a longer date
        text_at(FONT_SMALL, x, iy + INK_H[f] + 9, box, s_date2, C_DIM, marquee(text_width(FONT_SMALL, s_date2), box, s_t));
    }
}

// ---- D-day

// Days since 1970-01-01 of a calendar date (Howard Hinnant's days_from_civil)
static int32_t days_civil(int y, int m, int d)
{
    y -= m <= 2;
    int32_t era = (y >= 0 ? y : y - 399) / 400;
    int32_t yoe = y - era * 400;
    int32_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    int32_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static void widget_dday(int y, int h)
{
    if (!s_cfg.dday_year) {
        centered(FONT_SMALL, y + (h - INK_H[FONT_SMALL]) / 2, tx("Set the D-day date in the app", "앱에서 D-day 날짜를 정해 주세요"), C_DIM);
        return;
    }
    const char *label = s_cfg.dday_label[0] ? s_cfg.dday_label : "D-day";
    if (!s_synced) {
        strlcpy(s_dday_big, "D-", sizeof s_dday_big);
    } else {
        int32_t diff = days_civil(s_cfg.dday_year, s_cfg.dday_month, s_cfg.dday_day) -
                       days_civil(s_tm.tm_year + 1900, s_tm.tm_mon + 1, s_tm.tm_mday);
        if (diff == 0) strlcpy(s_dday_big, "D-DAY", sizeof s_dday_big);
        else if (diff > 0) snprintf(s_dday_big, sizeof s_dday_big, "D-%ld", (long)diff);
        else snprintf(s_dday_big, sizeof s_dday_big, "D+%ld", (long)-diff);
    }
    if (s_cfg.korean) snprintf(s_dday_date, sizeof s_dday_date, "%d. %d. %d.", s_cfg.dday_year, s_cfg.dday_month, s_cfg.dday_day);
    else snprintf(s_dday_date, sizeof s_dday_date, "%.3s %d, %d", MONTH_EN[(s_cfg.dday_month - 1) % 12], s_cfg.dday_day, s_cfg.dday_year);
    int wb = text_width(FONT_SEC, s_dday_big);
    if (h >= 96 || (h >= 52 && s_bw < 200)) {   // label / big D-23 / date, stacked
        int bf = text_width(FONT_TIME, s_dday_big) <= s_bw - 12 ? FONT_TIME
               : text_width(FONT_MID, s_dday_big) <= s_bw - 12 ? FONT_MID : FONT_SEC;
        if (h < 96 && bf == FONT_TIME) bf = FONT_MID;
        bool date = h >= INK_H[FONT_TITLE] + 10 + INK_H[bf] + 10 + INK_H[FONT_SMALL] + 6;
        int content = INK_H[FONT_TITLE] + 10 + INK_H[bf] + (date ? 10 + INK_H[FONT_SMALL] : 0);
        int iy = y + (h - content) / 2;
        line_fit(FONT_TITLE, BX + 12, iy, s_bw - 24, label, C_ACCENT);
        iy += INK_H[FONT_TITLE] + 10;
        centered(bf, iy, s_dday_big, C_FG);
        iy += INK_H[bf] + 10;
        if (date) centered(FONT_SMALL, iy, s_dday_date, C_DIM);
        return;
    }
    if (h >= 52) {   // label and date on the left, D-23 on the right
        int iy = y + (h - (INK_H[FONT_TITLE] + 9 + INK_H[FONT_SMALL])) / 2;
        int box = s_bw - 24 - wb - 12;
        text_at(FONT_TITLE, BX + 12, iy, box, label, C_ACCENT, marquee(text_width(FONT_TITLE, label), box, s_t));
        text_at(FONT_SMALL, BX + 12, iy + INK_H[FONT_TITLE] + 9, box, s_dday_date, C_DIM, 0);
        text_at(FONT_SEC, BR - 12 - wb, y + (h - INK_H[FONT_SEC]) / 2, wb + 2, s_dday_big, C_FG, 0);
        return;
    }
    // one line: label D-23
    int wl = text_width(FONT_TITLE, label);
    int box = s_bw - 24 - wb - 10;
    if (wl > box) wl = box;
    int x = BX + (s_bw - (wl + 10 + wb)) / 2;
    text_at(FONT_TITLE, x, y + (h - INK_H[FONT_TITLE]) / 2, wl, label, C_ACCENT, 0);
    text_at(FONT_SEC, x + wl + 10, y + (h - INK_H[FONT_SEC]) / 2, wb + 2, s_dday_big, C_FG, 0);
}

// ---- memo

static void widget_memo(int y, int h)
{
    if (!s_cfg.memo[0]) {
        centered(FONT_SMALL, y + (h - INK_H[FONT_SMALL]) / 2, tx("Write a memo in the app", "앱에서 메모를 적어 주세요"), C_DIM);
        return;
    }
    int font = h >= 40 ? FONT_TITLE : FONT_SMALL, lh = font == FONT_TITLE ? LINE_TITLE : LINE_SMALL;
    int max = (h - 8 - INK_H[font]) / lh + 1;
    if (max < 1) max = 1;
    int n = wrap(font, s_cfg.memo, s_bw - 24, WRAP_MEMO, max);
    int content = (n - 1) * lh + INK_H[font];
    int iy = y + (h - content) / 2;
    for (int i = 0; i < n; i++) centered(font, iy + i * lh, s_wrap[WRAP_MEMO + i], C_FG);
}

// ---- calendar: the month (tall rows) or this week (short rows)

static const char *const NUM[32] = {
    "", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15", "16",
    "17", "18", "19", "20", "21", "22", "23", "24", "25", "26", "27", "28", "29", "30", "31",
};

static int days_in_month(int y, int m)
{
    static const uint8_t D[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    return m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0) ? 29 : D[(m - 1) % 12];
}

static uint16_t day_color(int wday) { return wday == 0 ? C_SUNDAY : wday == 6 ? C_SATDAY : C_FG; }

static void day_cell(int cx, int ink_y, int day, int wday, bool today, float r)
{
    const char *s = NUM[day];
    int w = text_width(FONT_SMALL, s);
    if (today) add_circle(cx, ink_y + INK_H[FONT_SMALL] / 2.0f, r, C_ACCENT);
    text_at(FONT_SMALL, cx - w / 2, ink_y, w + 2, s, today ? C_BG : day_color(wday), 0);
}

static void widget_calendar(int y, int h)
{
    if (!s_synced) {
        centered(FONT_SMALL, y + (h - INK_H[FONT_SMALL]) / 2, tx("Shows once the time is set", "시간을 받으면 달력이 보여요"), C_DIM);
        return;
    }
    int year = s_tm.tm_year + 1900, mon = s_tm.tm_mon + 1, today = s_tm.tm_mday;
    const int x0 = BX + 12, cw = (s_bw - 24) / 7;
    int first_wday = (s_tm.tm_wday - (today - 1) % 7 + 7) % 7;   // weekday of the 1st
    int ndays = days_in_month(year, mon);
    int weeks = (first_wday + ndays + 6) / 7;
    if (h >= 120) {   // header, weekdays, weeks
        if (s_cfg.korean) snprintf(s_cal_head, sizeof s_cal_head, "%d년 %d월", year, mon);
        else snprintf(s_cal_head, sizeof s_cal_head, "%s %d", MONTH_EN[(mon - 1) % 12], year);
        int head = INK_H[FONT_SMALL] + 8, wk = INK_H[FONT_SMALL] + 7;
        int rh = (h - 8 - head - wk) / weeks;
        if (rh > 26) rh = 26;
        int content = head + wk + rh * weeks;
        int iy = y + (h - content) / 2 + 2;
        centered(FONT_SMALL, iy, s_cal_head, C_ACCENT);
        iy += head;
        for (int d = 0; d < 7; d++) {
            int w = text_width(FONT_SMALL, weekday_letter(d));
            text_at(FONT_SMALL, x0 + d * cw + (cw - w) / 2, iy, w + 2, weekday_letter(d), d == 0 ? C_SUNDAY : d == 6 ? C_SATDAY : C_DIM, 0);
        }
        iy += wk;
        float r = fminf(rh, cw) / 2.0f;
        for (int day = 1; day <= ndays; day++) {
            int cell = first_wday + day - 1;
            day_cell(x0 + (cell % 7) * cw + cw / 2, iy + (cell / 7) * rh + (rh - INK_H[FONT_SMALL]) / 2, day,
                     cell % 7, day == today, r);
        }
        return;
    }
    // this week, Sunday to Saturday
    int sunday = today - s_tm.tm_wday;
    bool names = h >= 56;
    int content = INK_H[FONT_SMALL] + (names ? 11 + INK_H[FONT_SMALL] : 0);
    int iy = y + (h - content) / 2;
    for (int d = 0; d < 7; d++) {
        int day = sunday + d, cx = x0 + d * cw + cw / 2;
        int m = mon, yy = year;
        if (day < 1) {   // last month
            m = mon == 1 ? 12 : mon - 1;
            yy = mon == 1 ? year - 1 : year;
            day += days_in_month(yy, m);
        } else if (day > ndays) {
            day -= ndays;
        }
        if (names) {
            int w = text_width(FONT_SMALL, weekday_letter(d));
            text_at(FONT_SMALL, cx - w / 2, iy, w + 2, weekday_letter(d), d == s_tm.tm_wday ? C_ACCENT : C_DIM, 0);
        }
        day_cell(cx, iy + (names ? INK_H[FONT_SMALL] + 11 : 0), day, d, d == s_tm.tm_wday, fminf(11, cw / 2.0f));
    }
}

// ---- bars that bounce to the beat

static float rnd(uint32_t i)
{
    i = i * 2654435761u;
    i ^= i >> 15;
    i *= 2246822519u;
    i ^= i >> 13;
    return (i & 0xFFFF) / 65536.0f;
}

static float beat_hit(float p, float k) { return p < 0.06f ? p / 0.06f : expf(-k * (p - 0.06f)); }

static uint16_t mix(uint8_t r0, uint8_t g0, uint8_t b0, uint8_t r1, uint8_t g1, uint8_t b1, float u)
{
    return RGB565((int)(r0 + (r1 - r0) * u), (int)(g0 + (g1 - g0) * u), (int)(b0 + (b1 - b0) * u));
}

static void widget_eq(int y, int h)
{
    const int bw = 10, gap = 4;
    int n = (s_bw - 24 + gap) / (bw + gap);
    if (n > 15) n = 15;
    int x0 = BX + (s_bw - (n * bw + (n - 1) * gap)) / 2;
    float cy = y + h / 2.0f, max = h / 2.0f - 4;
    int bi = (int)floorf(s_beat);
    float p = s_beat - bi;
    for (int i = 0; i < n; i++) {
        float lv;
        if (s_beating) {   // each bar jumps to a new height on the beat, then falls back
            float hi = 0.35f + 0.65f * rnd((uint32_t)bi * 31u + i);
            float centre = 1 - fabsf(i - (n - 1) / 2.0f) / n;   // the middle bars a little taller
            lv = 0.12f + (hi * (0.55f + 0.45f * centre)) * beat_hit(p, 3.5f + 2 * rnd(i));
        } else {           // nothing plays: a slow, low wave
            lv = 0.08f + 0.08f * (1 + sinf((float)s_t * 1.6f + i * 0.55f));
        }
        float half = fmaxf(bw / 2.0f, lv * max);
        uint16_t c = mix(0, 230, 200, 255, 110, 210, n > 1 ? i / (float)(n - 1) : 0);
        float x = x0 + i * (bw + gap);
        add_rect((int)x, (int)(cy - half + bw / 2.0f), bw, (int)(2 * half - bw + 1), c);
        add_circle(x + bw / 2.0f, cy - half + bw / 2.0f, bw / 2.0f, c);
        add_circle(x + bw / 2.0f, cy + half - bw / 2.0f, bw / 2.0f, c);
    }
}

// ---- beat effects: upbeat music sets off a show behind the face (beatfx.h). Every section of
// 4 bars picks two effects from the style's pool, so the screen keeps changing; around the
// face's special moves come their own accents (speed lines, a landing puff, a burst).

static const uint8_t FX_PAL[STYLE_COUNT][4][3] = {
    [STYLE_POP] = {{255, 120, 200}, {255, 220, 90}, {120, 240, 200}, {130, 190, 255}},
    [STYLE_ROCK] = {{190, 120, 255}, {255, 170, 40}, {255, 240, 150}, {120, 160, 255}},
    [STYLE_HIPHOP] = {{150, 255, 90}, {90, 220, 255}, {230, 255, 120}, {120, 255, 200}},
    [STYLE_GROOVE] = {{0, 215, 255}, {120, 200, 255}, {150, 255, 220}, {200, 230, 255}},
};
static const uint8_t EDM_FX[4][3] = {{0, 230, 255}, {255, 80, 220}, {255, 230, 0}, {80, 255, 120}};

static const uint8_t *fx_col(int st, int i)
{
    return st == STYLE_EDM ? EDM_FX[i & 3] : FX_PAL[st][i & 3];
}

static float s_fx_gain = 1;   // how strong the beat effects are drawn (genre unknown: fainter)

static uint16_t fade_to(const uint8_t c[3], float a)   // c over the background, a = 0..1
{
    a *= s_fx_gain;
    if (a < 0) a = 0;
    if (a > 1) a = 1;
    return mix(8, 10, 14, c[0], c[1], c[2], a);
}

static void heart(float x, float y, float s, uint16_t c)
{
    add_circle(x - s * 0.5f, y, s * 0.55f, c);
    add_circle(x + s * 0.5f, y, s * 0.55f, c);
    add_tri((int)(x - s * 1.05f), (int)(y + s * 0.15f), (int)(x + s * 1.05f), (int)(y + s * 0.15f), (int)x,
            (int)(y + s * 1.3f), c);
}

static void bg_effect(int kind, int st, float cx, float cy, float reach, int top, int bottom)
{
    int n = (int)floorf(s_beat);
    float p = s_beat - n, pulse = beat_hit(p, 5);
    const uint8_t *c0 = fx_col(st, n), *c1 = fx_col(st, n + 1);
    switch (kind) {
    case BG_RINGS:
        if (st == STYLE_HIPHOP && !(n & 1)) break;   // hip-hop: the back beat
        add_circle(cx, cy, 30 + reach * (1 - (1 - p) * (1 - p)), fade_to(c0, (1 - p) * (1 - p) * 0.65f));
        add_circle(cx, cy, 27 + reach * (1 - (1 - p) * (1 - p)), C_BG);
        break;
    case BG_SPARKS: {
        int every = st == STYLE_ROCK ? 2 : 4;
        float q = fmodf(s_beat, (float)every);
        if (q >= 1.5f) break;
        float u = q / 1.5f, out = 1 - (1 - u) * (1 - u);
        int burst = n / every;
        for (int i = 0; i < 10; i++) {
            float ang = (i + rnd(burst * 13 + i) * 0.6f) * 6.2832f / 10;
            float d = 34 + (reach + 10) * out * (0.7f + 0.3f * rnd(burst * 7 + i));
            add_circle(cx + cosf(ang) * d, cy + sinf(ang) * d * 0.8f, 3.2f - 2.4f * u,
                       fade_to(fx_col(st, i), 1 - u));
        }
        break;
    }
    case BG_CONFETTI: {
        float span = bottom - top + 20;
        for (int i = 0; i < 14; i++) {
            float sp = 9 + 7 * rnd(i * 3 + 1);
            float y = top - 10 + fmodf((s_beat + 0.3f * pulse) * sp + rnd(i * 3 + 2) * span, span);
            float x = rnd(i * 3 + 3) * LCD_W + 6 * sinf(s_beat * 1.3f + i);
            bool flip = ((n + i) & 1) != 0;   // turns over on every beat
            add_rect((int)x, (int)y, flip ? 5 : 3, flip ? 3 : 5, fade_to(fx_col(st, i), 0.75f));
        }
        break;
    }
    case BG_RAYS:
        for (int i = 0; i < 10; i++) {
            float a = i * 6.2832f / 10 + s_beat * 0.25f;
            float r0 = 44, r1 = 44 + reach * (0.35f + 0.35f * pulse);
            add_line(cx + cosf(a) * r0, cy + sinf(a) * r0 * 0.85f, cx + cosf(a) * r1, cy + sinf(a) * r1 * 0.85f, 2.2f,
                     fade_to(i & 1 ? c0 : c1, 0.25f + 0.35f * pulse));
        }
        break;
    case BG_SQUARES: {
        float r = 30 + reach * (1 - (1 - p) * (1 - p));
        uint16_t c = fade_to(c0, (1 - p) * (1 - p) * 0.7f);
        float rot = (n & 1) ? 0.785f : 0;   // turned 45 degrees on every other beat
        float px[4], py[4];
        for (int k = 0; k < 4; k++) {
            float a = rot + 0.785f + k * 1.5708f;
            px[k] = cx + cosf(a) * r;
            py[k] = cy + sinf(a) * r;
        }
        for (int k = 0; k < 4; k++) add_line(px[k], py[k], px[(k + 1) & 3], py[(k + 1) & 3], 2.5f, c);
        break;
    }
    case BG_STARS:
        for (int i = 0; i < 3; i++) {
            float x = 16 + rnd(n * 11 + i) * (LCD_W - 32);
            float y = top + 10 + rnd(n * 17 + i) * (bottom - top - 20);
            float s = 2 + 6 * (1 - (1 - p) * (1 - p));
            uint16_t c = fade_to(fx_col(st, i + n), 1 - p);
            add_line(x - s, y, x + s, y, 2, c);
            add_line(x, y - s, x, y + s, 2, c);
        }
        break;
    case BG_BEAMS: {
        float side = (n & 1) ? 1.0f : -1.0f, u = fminf(1, p / 0.3f), e = u * u * (3 - 2 * u);
        float sw = side * (2 * e - 1);   // swings to the other side at the start of each beat
        for (int k = 0; k < 2; k++) {
            float bx = k ? LCD_W - 4 : 4, tip = cx + (k ? 1 : -1) * 30 + sw * 55;
            add_tri((int)bx, bottom, (int)(tip - 22), top, (int)(tip + 22), top,
                    fade_to(k ? c0 : c1, 0.16f + 0.1f * pulse));
        }
        break;
    }
    case BG_EQ:
        for (int i = 0; i < 12; i++) {
            float h = 4 + 20 * (0.3f + 0.7f * rnd(n * 31 + i)) * pulse;
            add_rect(8 + i * 19, (int)(bottom - h), 12, (int)h + 1, fade_to(fx_col(st, i / 3), 0.55f));
        }
        break;
    case BG_NOTES:
        for (int i = 0; i < 4; i++) {
            float u = fmodf(s_beat / 4 + i * 0.25f, 1.0f);
            float x = (i & 1 ? LCD_W - 30 : 12) + 6 * sinf(u * 6.2832f + i);
            float y = cy + reach * 0.45f - u * reach * 0.9f;
            text_at(FONT_TITLE, (int)x, (int)y, 24, i & 2 ? "♫" : "♪", fade_to(fx_col(st, i), sinf(3.1416f * u) * 0.8f), 0);
        }
        break;
    case BG_HEARTS:
        for (int i = 0; i < 4; i++) {
            float u = fmodf(s_beat / 6 + i * 0.25f, 1.0f);
            float x = (i & 1 ? LCD_W - 24 : 22) + 8 * sinf(u * 9 + i);
            float y = bottom - 8 - u * (bottom - top - 10);
            heart(x, y, 4 * (1 + 0.35f * pulse), fade_to(fx_col(st, 0), sinf(3.1416f * u) * 0.75f));
        }
        break;
    case BG_FRAME: {
        uint16_t f = fade_to(c0, beat_hit(p, 5));
        add_rect(0, 0, LCD_W, 3, f);
        add_rect(0, LCD_H - 3, LCD_W, 3, f);
        add_rect(0, 3, 3, LCD_H - 6, f);
        add_rect(LCD_W - 3, 3, 3, LCD_H - 6, f);
        break;
    }
    }
}

static void beat_effects(bool face, float cx, float cy, float reach, int top, int bottom)
{
    int st = s_m.style;
    if (!s_cfg.beat_fx || !s_beating || st >= STYLE_COUNT || fx_level(st) == 0) return;
    s_fx_gain = st == STYLE_GROOVE ? 0.65f : 1;   // the genre may be calm after all: keep it light
    int kinds[2], nk = fx_backgrounds(s_beat, s_m.seq, st, kinds);
    for (int i = 0; i < nk; i++) bg_effect(kinds[i], st, cx, cy, reach, top, bottom);

    // accents of the face's special move
    float u = 0;
    int sp = face && s_cfg.dance ? fx_special(s_beat, s_m.seq, st, &u) : SP_NONE;
    float v = u - FX_LEAD;
    const uint8_t *c = fx_col(st, 0);
    if (sp == SP_LAUNCH && u > 0.6f && v < -0.2f) {           // speed lines while it flies
        for (int i = 0; i < 6; i++) {
            float x = 30 + i * 36 + 8 * rnd(i);
            float y = bottom - fmodf(u * 260 + i * 47, (float)(bottom - top + 30));
            add_line(x, y, x, y + 18, 2, fade_to(fx_col(st, i), 0.45f));
        }
    }
    if (sp == SP_PEEK && u > 0.5f && v < 0) {                // whoosh lines
        for (int i = 0; i < 5; i++) {
            float y = top + 14 + i * (bottom - top - 28) / 4.0f;
            float x = fmodf(u * 400 + i * 61, LCD_W + 60) - 30;
            add_line(LCD_W - x, y, LCD_W - x + 26, y, 2, fade_to(fx_col(st, i), 0.4f));
        }
    }
    if (sp != SP_NONE && v >= 0 && v < 1) {                  // the drop: a burst
        float e = 1 - (1 - v) * (1 - v);
        add_circle(cx, cy, 40 + reach * 1.2f * e, fade_to(c, (1 - v) * 0.8f));
        add_circle(cx, cy, 35 + reach * 1.2f * e, C_BG);
        if (sp == SP_LAUNCH) {                                // dust puffs where it lands
            for (int i = 0; i < 6; i++) {
                float side = i & 1 ? 1.0f : -1.0f, k = (i >> 1) + 1;
                add_circle(cx + side * (30 + 26 * k * e), cy + 44 - 6 * e * k, 3 + 3 * (1 - v),
                           fade_to(fx_col(st, 2), (1 - v) * 0.7f));
            }
        }
    }
}

// ---- background decorations, under everything (faint, so text stays easy to read)

static void decorations(void)
{
    int kind = s_cfg.deco;
    bool fresh = s_wx.valid && s_now_us - s_wx.at_us < WEATHER_OLD_US;
    if (kind == DECO_WEATHER) {
        kind = !fresh ? DECO_NONE
             : s_wx.cond == WX_SNOW ? DECO_SNOW
             : (s_wx.cond == WX_RAIN || s_wx.cond == WX_THUNDER) ? -1   // rain
             : (s_wx.cond == WX_CLEAR && s_wx.night) ? DECO_STARS : DECO_NONE;
    }
    if (kind == DECO_NONE) return;
    float pulse = 0;
    if (s_cfg.deco_beat && s_beating) pulse = beat_hit(s_beat - floorf(s_beat), 5);
    float t = (float)s_t;
    const int N = 18;
    for (int i = 0; i < N; i++) {
        float a = rnd(i * 7 + 1), b = rnd(i * 7 + 2), c = rnd(i * 7 + 3), d = rnd(i * 7 + 4);
        switch (kind) {
        case DECO_STARS: {
            float tw = 0.5f + 0.5f * sinf(t * (0.8f + 1.6f * c) + d * 6.283f);
            float r = (0.9f + 0.9f * a) * (1 + 0.6f * pulse);
            add_circle(a * LCD_W, b * LCD_H, r, mix(8, 10, 14, 255, 240, 190, 0.25f + 0.55f * tw));
            break;
        }
        case DECO_SNOW: {
            float y = fmodf(t * (9 + 12 * c) + d * 260, 260) - 10;
            float x = a * LCD_W + 6 * sinf(t * 0.7f + b * 6.283f);
            add_circle(x, y, (1.2f + 1.3f * b) * (1 + 0.4f * pulse), mix(8, 10, 14, 235, 240, 255, 0.55f));
            break;
        }
        case DECO_BUBBLES: {
            float y = 250 - fmodf(t * (10 + 10 * c) + d * 260, 260);
            float x = a * LCD_W + 4 * sinf(t * 1.1f + b * 6.283f);
            float r = (2.5f + 3 * b) * (1 + 0.3f * pulse);
            add_circle(x, y, r, mix(8, 10, 14, 140, 200, 255, 0.5f));
            add_circle(x, y, r - 1.2f, C_BG);
            add_circle(x - r * 0.35f, y - r * 0.35f, fmaxf(0.8f, r * 0.22f), mix(8, 10, 14, 230, 245, 255, 0.6f));
            break;
        }
        case DECO_PETALS: {
            float y = fmodf(t * (12 + 9 * c) + d * 260, 260) - 10;
            float x = fmodf(a * LCD_W + t * (6 + 6 * b), LCD_W + 10) - 5;
            float r = (1.6f + 1.4f * b) * (1 + 0.35f * pulse);
            uint16_t col = mix(8, 10, 14, 255, 150, 190, 0.55f);
            add_circle(x, y, r, col);
            add_circle(x + r * 0.9f, y + r * 0.5f, r * 0.75f, col);
            break;
        }
        default: {   // rain
            float y = fmodf(t * (110 + 60 * c) + d * 260, 260) - 14;
            add_rect((int)(a * LCD_W), (int)y, 1, 7, mix(8, 10, 14, 120, 170, 255, 0.5f));
            break;
        }
        }
    }
}

// ---- the frame

static void build_frame(void)
{
    s_nops = s_nbg = 0;
    s_now_us = esp_timer_get_time();
    s_t = s_now_us / 1e6;

    static uint32_t cfg_ver = UINT32_MAX;
    if (settings_version() != cfg_ver) {
        cfg_ver = settings_version();
        settings_get(&s_cfg);
        face_prefs_t fp;
        memset(&fp, 0, sizeof fp);   // face_set_prefs() compares with memcmp: padding must be zero too
        fp.fixed = s_cfg.face_fixed;
        fp.enabled = s_cfg.face_enabled;
        fp.dance = s_cfg.dance;
        fp.cheer = s_cfg.cheer;
        fp.react = s_cfg.notify_react;
        memcpy(fp.dance_map, s_cfg.dance_map, sizeof fp.dance_map);
        face_set_prefs(&fp);
        lcd_set_brightness(s_cfg.brightness);
    }
    media_get(&s_m);
    weather_get(&s_wx);
    notify_get(&s_nt);
    s_synced = ble_time_synced();
    time_t now = time(NULL);
    localtime_r(&now, &s_tm);

    s_pos = s_m.elapsed;
    if (s_m.playing) s_pos += s_m.rate * (float)(s_now_us - s_m.elapsed_us) / 1e6f;
    if (s_m.duration > 0 && s_pos > s_m.duration) s_pos = s_m.duration;
    if (s_pos < 0) s_pos = 0;
    s_beating = s_m.has_track && s_m.playing;
    s_beat = s_m.live ? s_m.live_beat + BEAT_LEAD_S * s_m.bpm / 60.0f
                      : (s_pos + BEAT_LEAD_S * s_m.rate - s_m.first_beat) * s_m.bpm / 60.0f;
    s_have_lyrics = s_cfg.lyrics_on && s_m.has_track &&
                    lyrics_at(s_m.title, s_pos + 0.15f, s_lyric, sizeof s_lyric, s_lyric_next, sizeof s_lyric_next);

    // The music screen while a track plays (and for a while after it pauses), else the normal one
    bool music = s_m.has_track && (s_m.playing || s_now_us - s_m.last_play_us < PAUSE_HOLD_US);
    const layout_t *L = &s_cfg.layout[music ? LAYOUT_MUSIC : LAYOUT_NORMAL];

    // Each widget's content box: below a thin separator line where another widget is above it,
    // right of one where another is to its left.
    bool clock_shown = false;   // else the music widget shows a small clock
    s_lyrics_row = false;
    int face_i = -1, n = L->n;
    int bx[MAX_BOXES], by[MAX_BOXES], bw[MAX_BOXES], bh[MAX_BOXES];
    for (int i = 0; i < n; i++) {
        uint8_t w = L->box[i].widget;
        clock_shown |= w == W_CLOCK || w == W_ANALOG;
        s_lyrics_row |= w == W_LYRICS;
        if (w == W_FACE) face_i = i;
        bx[i] = L->box[i].x + (L->box[i].x > 0);
        by[i] = L->box[i].y + (L->box[i].y > 0);
        bw[i] = L->box[i].w - (L->box[i].x > 0);
        bh[i] = L->box[i].h - (L->box[i].y > 0);
    }
    // Background: beat effects (around the face, if there is one), then decorations
    if (face_i >= 0) {
        int f = face_i;
        beat_effects(true, bx[f] + bw[f] / 2.0f, by[f] + bh[f] / 2.0f, fmaxf(90, bh[f] * 0.9f), by[f], by[f] + bh[f]);
    } else {
        beat_effects(false, LCD_W / 2.0f, LCD_H / 2.0f, 120, 0, LCD_H);
    }
    decorations();
    s_nbg = s_nops;

    // A new notification pops up beside the face: in the biggest free strip above, below, left
    // or right of it (the whole screen without a face), else over the bottom of the screen.
    bool popup = s_cfg.notify_on && s_nt.valid && !s_nt.dismissed &&
                 s_now_us - s_nt.at_us < s_cfg.notify_secs * 1000000LL;
    int px = 0, py = 0, pw = LCD_W, ph = LCD_H;
    if (popup && face_i >= 0) {
        int fx = L->box[face_i].x, fy = L->box[face_i].y;
        int fx1 = fx + L->box[face_i].w, fy1 = fy + L->box[face_i].h;
        const int cand[4][4] = {
            {0, 0, LCD_W, fy}, {0, fy1, LCD_W, LCD_H - fy1}, {0, 0, fx, LCD_H}, {fx1, 0, LCD_W - fx1, LCD_H},
        };
        int best = -1;
        for (int k = 0; k < 4; k++) {
            if (cand[k][2] < 140 || cand[k][3] < 44) continue;
            if (best < 0 || cand[k][2] * cand[k][3] > cand[best][2] * cand[best][3]) best = k;
        }
        if (best >= 0) {
            px = cand[best][0]; py = cand[best][1]; pw = cand[best][2]; ph = cand[best][3];
        } else {
            px = 0; py = LCD_H - 72; pw = LCD_W; ph = 72;
        }
    }

    for (int i = 0; i < n; i++) {
        uint8_t w = L->box[i].widget;
        if (L->box[i].y > 0) add_rect(L->box[i].x + 12, L->box[i].y, L->box[i].w - 24, 1, C_TRACK);
        if (L->box[i].x > 0) add_rect(L->box[i].x, L->box[i].y + 10, 1, L->box[i].h - 20, C_TRACK);
        if (w == W_FACE) {
            face_place(bx[i], by[i], bw[i], bh[i]);
            continue;
        }
        if (popup && bx[i] >= px && by[i] >= py && bx[i] + bw[i] <= px + pw && by[i] + bh[i] <= py + ph) continue;
        s_bx = bx[i];
        s_bw = bw[i];
        int y = by[i], h = bh[i];
        switch (w) {
        case W_CLOCK: widget_clock(y, h); break;
        case W_MEDIA: widget_media(y, h, !clock_shown); break;
        case W_WEATHER: widget_weather(y, h); break;
        case W_LYRICS: widget_lyrics(y, h); break;
        case W_NOTIFY: widget_notify(y, h, false); break;
        case W_ANALOG: widget_analog(y, h); break;
        case W_DDAY: widget_dday(y, h); break;
        case W_MEMO: widget_memo(y, h); break;
        case W_CALENDAR: widget_calendar(y, h); break;
        case W_EQ: widget_eq(y, h); break;
        }
    }
    if (popup) {
        add_rect(px + 4, py + 3, pw - 8, ph - 6, C_CARD);
        add_rect(px + 4, py + 3, 4, ph - 6, notify_app_color(s_nt.app));
        s_bx = px;
        s_bw = pw;
        widget_notify(py + 3, ph - 6, true);
    }
    if (face_i < 0) {
        face_place(0, 0, 0, 0);
        return;
    }

    face_music_t fm = {
        .playing = s_beating,
        .style = s_m.style,
        .beat = s_beat,
        .seq = s_m.seq,
        .bpm = s_m.bpm,
    };
    face_step(s_t, s_synced ? s_tm.tm_hour : -1, &fm, s_cfg.notify_on ? s_nt.seq : 0);
}

// Logs the frame time once a minute (the face must keep up with FRAME_MS).
static void frame_stats(int ms)
{
    static int n, sum, worst;
    static int64_t next_us;
    n++;
    sum += ms;
    if (ms > worst) worst = ms;
    int64_t now = esp_timer_get_time();
    if (now >= next_us) {
        if (next_us) ESP_LOGI("ui", "frame %d ms avg, %d ms worst", sum / n, worst);
        n = sum = worst = 0;
        next_us = now + 60 * 1000000LL;
    }
}

void ui_run(bool font_ok)
{
    if (!font_ok) {
        lcd_lock();
        lcd_fill(0, 0, LCD_W, LCD_H, RGB565(150, 0, 0));
        lcd_unlock();
        for (;;) vTaskDelay(portMAX_DELAY);
    }

    // One buffer: render in native byte order, hash, swap to the panel's byte order, send.
    uint16_t *band = heap_caps_malloc(LCD_W * BAND_H * sizeof(uint16_t), MALLOC_CAP_DMA);
    assert(band);
    uint32_t sent[NBANDS];
    bool first = true;

    for (;;) {
        int64_t t0 = esp_timer_get_time();
        build_frame();
        lcd_lock();
        for (int b = 0; b < NBANDS; b++) {
            render_band(band, b * BAND_H);
            uint32_t hsh = 2166136261u;
            for (int i = 0; i < LCD_W * BAND_H; i++) hsh = (hsh ^ band[i]) * 16777619u;
            if (first || hsh != sent[b]) {
                for (int i = 0; i < LCD_W * BAND_H; i++) band[i] = (uint16_t)((band[i] >> 8) | (band[i] << 8));
                lcd_blit(0, b * BAND_H, LCD_W, BAND_H, band);
                sent[b] = hsh;
            }
        }
        lcd_unlock();
        first = false;
        int ms = (int)((esp_timer_get_time() - t0) / 1000);
        frame_stats(ms);
        vTaskDelay(pdMS_TO_TICKS(ms < FRAME_MS - 10 ? FRAME_MS - ms : 10));
    }
}
