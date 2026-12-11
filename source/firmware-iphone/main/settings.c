// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

// App-controlled settings and weather (see settings.h).

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"

#include "face.h"
#include "settings.h"

static const char *TAG = "settings";
#define NVS_NS  "deskclock"
#define NVS_KEY "cfg"
#define SCREEN 240   // the panel is SCREEN x SCREEN pixels

static SemaphoreHandle_t s_lock;
static settings_t s_cfg;
static weather_t s_wx;
static volatile uint32_t s_ver;

// Smallest box each widget can draw itself in (the app uses the same table)
static const uint8_t MIN_W[W_COUNT] = {0, 100, 100, 140, 100, 120, 140, 64, 100, 80, 150, 60};
static const uint8_t MIN_H[W_COUNT] = {0, 56, 40, 40, 40, 40, 40, 60, 40, 32, 40, 24};

static void set_box(layout_t *l, uint8_t widget, int x, int y, int w, int h)
{
    l->box[l->n].widget = widget;
    l->box[l->n].x = x;
    l->box[l->n].y = y;
    l->box[l->n].w = w;
    l->box[l->n].h = h;
    l->n++;
}

// Default screens (what an iPhone user without the app sees): the face on top, under it the clock,
// or what is playing (with a small clock) while music plays.
static void defaults(settings_t *c)
{
    memset(c, 0, sizeof *c);
    c->face_fixed = FACE_RANDOM;
    c->face_enabled = (1u << FACE_IDLE_COUNT) - 1;
    c->dance = c->cheer = true;
    c->clock_24h = false;      // 12 h with AM / PM
    c->ampm_en = true;
    c->korean = false;         // English texts until the app picks Korean
    c->seconds = true;
    c->notify_on = true;
    c->notify_body = true;
    c->notify_react = true;
    c->notify_secs = 8;
    c->notify_apps = (1u << APP_MAIL) - 1;   // messengers and calls
    c->lyrics_on = true;
    c->deco_beat = true;
    c->beat_fx = true;
    c->brightness = 80;
    set_box(&c->layout[LAYOUT_NORMAL], W_FACE, 0, 0, SCREEN, 132);
    set_box(&c->layout[LAYOUT_NORMAL], W_CLOCK, 0, 132, SCREEN, SCREEN - 132);
    set_box(&c->layout[LAYOUT_MUSIC], W_FACE, 0, 0, SCREEN, 132);
    set_box(&c->layout[LAYOUT_MUSIC], W_MEDIA, 0, 132, SCREEN, SCREEN - 132);
}

// Checks a decoded layout: known widgets, at most one face, every box on screen and at least its
// widget's minimum size, no two boxes overlapping.
static bool layout_ok(const layout_t *c)
{
    if (c->n < 1 || c->n > MAX_BOXES) return false;
    int faces = 0;
    for (int i = 0; i < c->n; i++) {
        uint8_t w = c->box[i].widget;
        int x = c->box[i].x, y = c->box[i].y, bw = c->box[i].w, bh = c->box[i].h;
        if (w == W_NONE || w >= W_COUNT) return false;
        if (bw < MIN_W[w] || bh < MIN_H[w] || x + bw > SCREEN || y + bh > SCREEN) return false;
        faces += w == W_FACE;
        for (int j = 0; j < i; j++) {
            int ox = c->box[j].x, oy = c->box[j].y, ow = c->box[j].w, oh = c->box[j].h;
            if (x < ox + ow && ox < x + bw && y < oy + oh && oy < y + bh) return false;
        }
    }
    return faces <= 1;
}

// Copies a zero-terminated UTF-8 text out of b[*pos .. len), at most cap - 1 bytes (cut on a
// character boundary), and moves *pos past its terminating zero.
static void take_text(const uint8_t *b, size_t len, size_t *pos, char *out, size_t cap)
{
    size_t i = *pos;
    while (i < len && b[i]) i++;
    size_t avail = i - *pos;
    size_t n = avail < cap - 1 ? avail : cap - 1;
    while (n > 0 && n < avail && (b[*pos + n] & 0xC0) == 0x80) n--;   // do not cut a character
    memcpy(out, b + *pos, n);
    out[n] = 0;
    *pos = i < len ? i + 1 : len;
}

static void get_layout(const uint8_t *q, layout_t *l)
{
    memset(l, 0, sizeof *l);
    l->n = q[0];
    for (int i = 0; i < MAX_BOXES && i < l->n; i++) {
        const uint8_t *p = q + 1 + 5 * i;
        l->box[i].widget = p[0];
        l->box[i].x = p[1];
        l->box[i].y = p[2];
        l->box[i].w = p[3];
        l->box[i].h = p[4];
    }
}

static void put_layout(const layout_t *l, uint8_t *q)
{
    q[0] = l->n;
    for (int i = 0; i < l->n; i++) {
        uint8_t *p = q + 1 + 5 * i;
        p[0] = l->box[i].widget;
        p[1] = l->box[i].x;
        p[2] = l->box[i].y;
        p[3] = l->box[i].w;
        p[4] = l->box[i].h;
    }
}

static uint8_t clamp8(int v, int lo, int hi) { return (uint8_t)(v < lo ? lo : v > hi ? hi : v); }

static bool decode(const uint8_t *b, size_t len, settings_t *c)
{
    if (len < SETTINGS_BLOB_LEN || b[0] != 4) return false;
    defaults(c);
    c->dance = b[1] & 1;
    c->cheer = (b[1] >> 1) & 1;
    c->clock_24h = (b[1] >> 2) & 1;
    c->seconds = (b[1] >> 3) & 1;
    c->korean = (b[1] >> 4) & 1;
    c->ampm_en = (b[1] >> 5) & 1;
    c->notify_on = (b[1] >> 6) & 1;
    c->lyrics_on = (b[1] >> 7) & 1;
    c->face_fixed = b[2] < FACE_IDLE_COUNT ? b[2] : FACE_RANDOM;
    c->brightness = clamp8(b[3], 5, 100);
    c->face_enabled = (b[4] | b[5] << 8 | b[6] << 16 | (uint32_t)b[7] << 24) & ((1u << FACE_IDLE_COUNT) - 1);
    c->notify_body = b[8] & 1;
    c->notify_react = (b[8] >> 1) & 1;
    c->deco_beat = (b[8] >> 2) & 1;
    c->beat_fx = !((b[8] >> 3) & 1);
    c->notify_secs = clamp8(b[9], 3, 60);
    c->deco = b[10] < DECO_COUNT ? b[10] : DECO_NONE;
    c->notify_apps = (uint16_t)((b[11] | b[12] << 8) & ((1u << APP_COUNT) - 1));
    for (int i = 0; i < STYLES; i++) c->dance_map[i] = b[13 + i] < DANCE_COUNT ? b[13 + i] : DANCE_AUTO;
    c->dday_year = (uint16_t)(b[22] | b[23] << 8);
    c->dday_month = b[24];
    c->dday_day = b[25];
    if (c->dday_year < 1970 || c->dday_month < 1 || c->dday_month > 12 || c->dday_day < 1 || c->dday_day > 31) {
        c->dday_year = 0;
    }
    get_layout(b + 26, &c->layout[LAYOUT_NORMAL]);
    get_layout(b + 57, &c->layout[LAYOUT_MUSIC]);
    size_t pos = SETTINGS_BLOB_LEN;
    take_text(b, len, &pos, c->dday_label, sizeof c->dday_label);
    take_text(b, len, &pos, c->memo, sizeof c->memo);
    return layout_ok(&c->layout[LAYOUT_NORMAL]) && layout_ok(&c->layout[LAYOUT_MUSIC]);
}

static size_t encode(const settings_t *c, uint8_t *b)
{
    memset(b, 0, SETTINGS_BLOB_LEN);
    b[0] = 4;
    b[1] = c->dance | c->cheer << 1 | c->clock_24h << 2 | c->seconds << 3 | c->korean << 4 | c->ampm_en << 5 | c->notify_on << 6 | c->lyrics_on << 7;
    b[2] = c->face_fixed;
    b[3] = c->brightness;
    for (int i = 0; i < 4; i++) b[4 + i] = (uint8_t)(c->face_enabled >> (8 * i));
    b[8] = c->notify_body | c->notify_react << 1 | c->deco_beat << 2 | !c->beat_fx << 3;
    b[9] = c->notify_secs;
    b[10] = c->deco;
    b[11] = (uint8_t)c->notify_apps;
    b[12] = (uint8_t)(c->notify_apps >> 8);
    memcpy(b + 13, c->dance_map, STYLES);
    b[22] = (uint8_t)c->dday_year;
    b[23] = (uint8_t)(c->dday_year >> 8);
    b[24] = c->dday_month;
    b[25] = c->dday_day;
    put_layout(&c->layout[LAYOUT_NORMAL], b + 26);
    put_layout(&c->layout[LAYOUT_MUSIC], b + 57);
    size_t n = SETTINGS_BLOB_LEN;
    size_t l1 = strlen(c->dday_label), l2 = strlen(c->memo);
    memcpy(b + n, c->dday_label, l1 + 1);
    n += l1 + 1;
    memcpy(b + n, c->memo, l2 + 1);
    n += l2 + 1;
    return n;
}

void settings_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    defaults(&s_cfg);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        uint8_t b[SETTINGS_BLOB_MAX];
        size_t len = sizeof b;
        settings_t c;
        if (nvs_get_blob(h, NVS_KEY, b, &len) == ESP_OK && decode(b, len, &c)) {
            s_cfg = c;
            ESP_LOGI(TAG, "loaded (%d + %d widgets)", c.layout[0].n, c.layout[1].n);
        }
        nvs_close(h);
    }
}

void settings_get(settings_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_cfg;
    xSemaphoreGive(s_lock);
}

uint32_t settings_version(void) { return s_ver; }

bool settings_notify_wanted(uint8_t app, bool *body)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = s_cfg.notify_on && app < APP_COUNT && ((s_cfg.notify_apps >> app) & 1);
    if (body) *body = s_cfg.notify_body;
    xSemaphoreGive(s_lock);
    return ok;
}

size_t settings_to_blob(uint8_t *buf)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    size_t n = encode(&s_cfg, buf);
    xSemaphoreGive(s_lock);
    return n;
}

bool settings_set_blob(const uint8_t *buf, size_t len)
{
    settings_t c;
    if (!decode(buf, len, &c)) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_cfg = c;
    s_ver++;
    xSemaphoreGive(s_lock);

    uint8_t b[SETTINGS_BLOB_MAX];
    size_t n = encode(&c, b);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_set_blob(h, NVS_KEY, b, n) != ESP_OK || nvs_commit(h) != ESP_OK) ESP_LOGW(TAG, "save failed");
        nvs_close(h);
    }
    ESP_LOGI(TAG, "new settings: %d + %d widgets, face %d", c.layout[0].n, c.layout[1].n, c.face_fixed);
    return true;
}

bool weather_set_blob(const uint8_t *b, size_t len)
{
    if (len < 9 || b[6] >= WX_COUNT) return false;
    weather_t w = {0};
    w.valid = true;
    w.temp10 = (int16_t)(b[0] | b[1] << 8);
    w.hi10 = (int16_t)(b[2] | b[3] << 8);
    w.lo10 = (int16_t)(b[4] | b[5] << 8);
    w.cond = b[6];
    w.humidity = b[7];
    w.fahrenheit = b[8] & 1;
    w.night = (b[8] >> 1) & 1;
    size_t n = len - 9 < sizeof w.place - 1 ? len - 9 : sizeof w.place - 1;
    while (n > 0 && (b[9 + n] & 0xC0) == 0x80 && n < len - 9) n--;   // do not cut a character
    memcpy(w.place, b + 9, n);
    w.at_us = esp_timer_get_time();
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_wx = w;
    xSemaphoreGive(s_lock);
    return true;
}

void weather_get(weather_t *out)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    *out = s_wx;
    xSemaphoreGive(s_lock);
}
