// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

// Time-synced lyrics (see lyrics.h): lines kept back to back in one text pool.

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"

#include "lyrics.h"

#define MAX_LINES 160
#define POOL      5120
#define TITLE_MAX 96

static SemaphoreHandle_t s_lock;
static char s_title[TITLE_MAX];
static bool s_none;                  // the app found no lyrics for s_title
static uint16_t s_n, s_used;
static uint32_t s_ms[MAX_LINES];
static uint16_t s_off[MAX_LINES];
static char s_pool[POOL];

void lyrics_init(void) { s_lock = xSemaphoreCreateMutex(); }

static void copy_text(char *dst, size_t cap, const uint8_t *src, size_t len)
{
    size_t n = len < cap - 1 ? len : cap - 1;
    while (n > 0 && n < len && (src[n] & 0xC0) == 0x80) n--;   // do not cut a character
    memcpy(dst, src, n);
    dst[n] = 0;
}

bool lyrics_write(const uint8_t *b, size_t len)
{
    if (len < 1) return false;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool ok = true;
    switch (b[0]) {
    case 0:   // begin
    case 3:   // none
        copy_text(s_title, sizeof s_title, b + 1, len - 1);
        s_none = b[0] == 3;
        s_n = s_used = 0;
        break;
    case 1: {
        if (len < 5) { ok = false; break; }
        uint32_t ms = b[1] | b[2] << 8 | b[3] << 16 | (uint32_t)b[4] << 24;
        size_t tl = len - 5;
        if (s_n >= MAX_LINES || s_used + tl + 1 > POOL) break;   // full: the rest is left out
        s_ms[s_n] = ms;
        s_off[s_n] = s_used;
        copy_text(s_pool + s_used, tl + 1, b + 5, tl);
        s_used += (uint16_t)strlen(s_pool + s_used) + 1;
        s_n++;
        break;
    }
    case 2:
        ESP_LOGI("lyrics", "%u lines", s_n);
        break;
    default:
        ok = false;
    }
    xSemaphoreGive(s_lock);
    return ok;
}

// The app gets the title from the clock (TRACK), which may have cut it: compare that much.
static bool same_title(const char *title)
{
    size_t n = strlen(s_title);
    return n > 0 && strncmp(title, s_title, n) == 0 && (title[n] == 0 || n >= TITLE_MAX - 4);
}

bool lyrics_at(const char *title, float pos, char *cur, size_t cur_cap, char *next, size_t next_cap)
{
    cur[0] = next[0] = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool have = !s_none && s_n > 0 && same_title(title);
    if (have) {
        uint32_t ms = pos > 0 ? (uint32_t)(pos * 1000) : 0;
        int i = -1;
        while (i + 1 < s_n && s_ms[i + 1] <= ms) i++;
        if (i >= 0) strlcpy(cur, s_pool + s_off[i], cur_cap);
        if (i + 1 < s_n) strlcpy(next, s_pool + s_off[i + 1], next_cap);
    }
    xSemaphoreGive(s_lock);
    return have;
}
