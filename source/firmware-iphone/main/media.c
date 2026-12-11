// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

// Now-playing state of every connected device, and which one the screen shows (see media.h).

#include <ctype.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"

#include "media.h"

typedef struct {
    bool open;
    uint8_t dev;
    char text[MF_COUNT][192];
    bool playing, video;
    float rate, elapsed, duration;
    int64_t elapsed_us;
    float bpm, first_beat;      // from an app; 0 = unknown
    uint8_t style;
    uint32_t seq;
    int64_t play_start_us, last_play_us;
} src_t;

static SemaphoreHandle_t s_lock;
static src_t s_src[MEDIA_SOURCES];
static uint32_t s_seq;
static uint32_t s_track_ver;   // bumps when what the app should know about the track changes

// Live beats from an app that listens to the music (media_beat): a running beat count
static struct { float bpm; double count; int64_t anchor_us, last_us; } s_live;
#define LIVE_TIMEOUT_US (3 * 1000000LL)

// Tempo for each style when nothing better is known
static const float DEFAULT_BPM[STYLE_COUNT] = {118, 140, 92, 126, 72, 112, 66, 100, 60};

void media_init(void) { s_lock = xSemaphoreCreateMutex(); }

// ---------------------------------------------------------------- style guess
// The genre comes from the source (PC / Android app) or from the phone app looking the track up
// (media_hint; an iPhone itself does not tell it). Failing that, the title and album are searched
// for a few telling words; with no clue at all the face does a neutral "groove".

static const struct { const char *word; uint8_t style; bool in_title; } KEYWORDS[] = {
    {"edm", STYLE_EDM, true}, {"electro", STYLE_EDM, false}, {"house", STYLE_EDM, false},
    {"techno", STYLE_EDM, false}, {"trance", STYLE_EDM, false}, {"dubstep", STYLE_EDM, false},
    {"drum & bass", STYLE_EDM, false}, {"remix", STYLE_EDM, true}, {"club", STYLE_EDM, false},
    {"hip", STYLE_HIPHOP, false}, {"rap", STYLE_HIPHOP, false}, {"trap", STYLE_HIPHOP, false},
    {"drill", STYLE_HIPHOP, false}, {"힙합", STYLE_HIPHOP, true}, {"랩", STYLE_HIPHOP, false},
    {"rock", STYLE_ROCK, false}, {"metal", STYLE_ROCK, false}, {"punk", STYLE_ROCK, false},
    {"grunge", STYLE_ROCK, false}, {"alternative", STYLE_ROCK, false}, {"록", STYLE_ROCK, false}, {"락", STYLE_ROCK, false},
    {"메탈", STYLE_ROCK, false}, {"밴드", STYLE_ROCK, false},
    {"jazz", STYLE_JAZZ, true}, {"blues", STYLE_JAZZ, false}, {"swing", STYLE_JAZZ, false},
    {"bossa", STYLE_JAZZ, true}, {"soul", STYLE_JAZZ, false}, {"funk", STYLE_JAZZ, false},
    {"r&b", STYLE_JAZZ, false}, {"rnb", STYLE_JAZZ, false}, {"재즈", STYLE_JAZZ, true},
    {"블루스", STYLE_JAZZ, false}, {"소울", STYLE_JAZZ, false}, {"알앤비", STYLE_JAZZ, false},
    {"classic", STYLE_CLASSICAL, false},   // also matches "classical"
    {"orchestra", STYLE_CLASSICAL, true}, {"symphony", STYLE_CLASSICAL, true},
    {"piano", STYLE_CLASSICAL, true}, {"instrumental", STYLE_CLASSICAL, false},
    {"soundtrack", STYLE_CLASSICAL, false}, {"ost", STYLE_CLASSICAL, false},
    {"new age", STYLE_CLASSICAL, false}, {"클래식", STYLE_CLASSICAL, true},
    {"피아노", STYLE_CLASSICAL, true}, {"뉴에이지", STYLE_CLASSICAL, false},
    {"ballad", STYLE_BALLAD, false}, {"acoustic", STYLE_BALLAD, true}, {"folk", STYLE_BALLAD, false},
    {"lo-fi", STYLE_BALLAD, true}, {"lofi", STYLE_BALLAD, true}, {"chill", STYLE_BALLAD, false},
    {"ambient", STYLE_BALLAD, false}, {"songwriter", STYLE_BALLAD, false}, {"indie", STYLE_BALLAD, false}, {"발라드", STYLE_BALLAD, true},
    {"어쿠스틱", STYLE_BALLAD, true}, {"포크", STYLE_BALLAD, false}, {"인디", STYLE_BALLAD, false},
    {"pop", STYLE_POP, false}, {"dance", STYLE_POP, false}, {"댄스", STYLE_POP, false},
    {"아이돌", STYLE_POP, false}, {"가요", STYLE_POP, false}, {"trot", STYLE_POP, false},
    {"트로트", STYLE_POP, false},
};

// Video apps, as the iPhone names them (lower case). "...music" apps are never video.
static const char *VIDEO_APPS[] = {
    "youtube", "netflix", "tving", "티빙", "coupang", "쿠팡", "disney", "디즈니", "wavve", "웨이브",
    "watcha", "왓챠", "twitch", "chzzk", "치지직", "afreeca", "아프리카", "soop", "prime video",
    "vimeo", "laftel", "라프텔", "tiktok", "틱톡",
};

static void lower(char *dst, size_t cap, const char *src)
{
    size_t i = 0;
    for (; src[i] && i < cap - 1; i++) dst[i] = (char)tolower((unsigned char)src[i]);
    dst[i] = 0;
}

static int find_keyword(const char *text, bool title_only)
{
    char low[192];
    lower(low, sizeof low, text);
    if (!low[0]) return -1;
    for (size_t i = 0; i < sizeof KEYWORDS / sizeof KEYWORDS[0]; i++) {
        if (title_only && !KEYWORDS[i].in_title) continue;
        if (strstr(low, KEYWORDS[i].word)) return KEYWORDS[i].style;
    }
    return -1;
}

static bool is_video_app(const char *app)
{
    char low[48];
    lower(low, sizeof low, app);
    if (!low[0] || strstr(low, "music") || strstr(low, "뮤직")) return false;
    if (strcmp(low, "tv") == 0) return true;   // Apple TV
    for (size_t i = 0; i < sizeof VIDEO_APPS / sizeof VIDEO_APPS[0]; i++) {
        if (strstr(low, VIDEO_APPS[i])) return true;
    }
    return false;
}

static void classify(src_t *s)
{
    int st = -1;
    if (s->video || is_video_app(s->text[MF_APP])) st = STYLE_VIDEO;
    if (st < 0) st = find_keyword(s->text[MF_GENRE], false);
    if (st < 0) st = find_keyword(s->text[MF_TITLE], true);
    if (st < 0) st = find_keyword(s->text[MF_ALBUM], true);
    if (st < 0) st = STYLE_GROOVE;
    s->style = (uint8_t)st;
}

// ---------------------------------------------------------------- updates from ble.c

static void started(src_t *s)
{
    s->seq = ++s_seq;
    s->play_start_us = esp_timer_get_time();
}

void media_open(int i, uint8_t dev)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memset(&s_src[i], 0, sizeof s_src[i]);
    s_src[i].open = true;
    s_src[i].dev = dev;
    s_src[i].rate = 1;
    xSemaphoreGive(s_lock);
}

void media_close(int i)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memset(&s_src[i], 0, sizeof s_src[i]);
    xSemaphoreGive(s_lock);
}

// Cut at a UTF-8 character boundary so a truncated value never ends mid-character.
static void utf8_copy(char *dst, size_t cap, const uint8_t *src, size_t len)
{
    size_t end = len > cap - 1 ? cap - 1 : len;
    size_t i = end;
    while (i > 0 && (src[i - 1] & 0xC0) == 0x80) i--;
    if (i > 0) {
        uint8_t lead = src[i - 1];
        size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : lead >= 0xC0 ? 2 : 1;
        if (end - (i - 1) < need) end = i - 1;
    }
    memcpy(dst, src, end);
    dst[end] = 0;
}

void media_set_text(int i, int field, const uint8_t *utf8, size_t len)
{
    if (field < 0 || field >= MF_COUNT) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    src_t *s = &s_src[i];
    char old[sizeof s->text[0]];
    strcpy(old, s->text[field]);
    utf8_copy(s->text[field], sizeof s->text[field], utf8, len);
    if (strcmp(old, s->text[field]) != 0) {
        if (field == MF_TITLE) {   // a new track: what was known about the old one is stale
            s->text[MF_GENRE][0] = 0;
            s->bpm = 0;
            s->first_beat = 0;
            if (s->playing && s->text[field][0]) started(s);
        }
        classify(s);
        if (field != MF_GENRE) s_track_ver++;
    }
    xSemaphoreGive(s_lock);
}

void media_set_playback(int i, bool playing, float rate, float elapsed, float duration)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    src_t *s = &s_src[i];
    if (playing && !s->playing) started(s);
    if (playing != s->playing) s_track_ver++;
    s->playing = playing;
    s->rate = rate > 0 ? rate : 1;
    s->elapsed = elapsed;
    s->elapsed_us = esp_timer_get_time();
    if (duration >= 0) s->duration = duration;
    if (playing) s->last_play_us = s->elapsed_us;
    xSemaphoreGive(s_lock);
}

void media_set_duration(int i, float duration)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_src[i].duration = duration;
    xSemaphoreGive(s_lock);
}

void media_set_extras(int i, bool video, float bpm, float first_beat)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    src_t *s = &s_src[i];
    s->bpm = bpm;
    s->first_beat = first_beat;
    if (s->video != video) {
        s->video = video;
        classify(s);
    }
    xSemaphoreGive(s_lock);
}

void media_hint(uint32_t seq, const char *genre, float bpm)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int i = 0; i < MEDIA_SOURCES; i++) {
        src_t *s = &s_src[i];
        if (!s->open || s->seq != seq || !seq) continue;
        if (genre[0]) utf8_copy(s->text[MF_GENRE], sizeof s->text[MF_GENRE], (const uint8_t *)genre, strlen(genre));
        if (bpm > 0) s->bpm = bpm;
        classify(s);
    }
    xSemaphoreGive(s_lock);
}

void media_beat(float bpm)
{
    if (bpm < 40 || bpm > 250) return;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int64_t now = esp_timer_get_time();
    if (s_live.last_us && now - s_live.last_us < LIVE_TIMEOUT_US) {
        // keep counting: this beat is the whole beat nearest to where the count has got to
        double at = s_live.count + (now - s_live.anchor_us) / 1e6 * s_live.bpm / 60.0;
        s_live.count = (double)(int64_t)(at + 0.5);
    } else {
        s_live.count = 0;
    }
    s_live.anchor_us = now;
    s_live.last_us = now;
    s_live.bpm = bpm;
    xSemaphoreGive(s_lock);
}

// ---------------------------------------------------------------- for the screen and the app

// The source to show (lock held): playing beats paused; among the playing, the most recent
// start wins; among the paused, the one that played last.
static src_t *best_source(uint8_t *devices)
{
    int64_t now = esp_timer_get_time();
    src_t *best = NULL;
    for (int i = 0; i < MEDIA_SOURCES; i++) {
        src_t *s = &s_src[i];
        if (!s->open) continue;
        if (devices) *devices |= s->dev;
        if (s->playing) s->last_play_us = now;
        if (!s->text[MF_TITLE][0]) continue;
        if (!best || (s->playing && !best->playing) ||
            (s->playing == best->playing &&
             (s->playing ? s->play_start_us > best->play_start_us : s->last_play_us > best->last_play_us))) {
            best = s;
        }
    }
    return best;
}

void media_get(media_t *out)
{
    memset(out, 0, sizeof *out);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    int64_t now = esp_timer_get_time();
    const src_t *best = best_source(&out->devices);
    if (best) {
        out->has_track = true;
        strlcpy(out->app, best->text[MF_APP], sizeof out->app);
        strlcpy(out->title, best->text[MF_TITLE], sizeof out->title);
        strlcpy(out->artist, best->text[MF_ARTIST], sizeof out->artist);
        out->playing = best->playing;
        out->rate = best->rate;
        out->elapsed = best->elapsed;
        out->elapsed_us = best->elapsed_us;
        out->duration = best->duration;
        out->style = best->style;
        out->bpm = best->bpm > 0 ? best->bpm : DEFAULT_BPM[best->style];
        out->first_beat = best->first_beat;
        out->seq = best->seq;
        out->last_play_us = best->last_play_us;
    }
    if (s_live.last_us && now - s_live.last_us < LIVE_TIMEOUT_US) {
        out->live = true;
        out->bpm = s_live.bpm;
        out->live_beat = (float)(s_live.count + (now - s_live.anchor_us) / 1e6 * s_live.bpm / 60.0);
    }
    xSemaphoreGive(s_lock);
}

uint32_t media_track_version(void) { return s_track_ver; }

// Copies a field into buf at *n with a 0 after it, cut (on a character boundary) to max bytes.
static void put_field(uint8_t *buf, size_t *n, const char *text, size_t max)
{
    char tmp[192];
    utf8_copy(tmp, max + 1 < sizeof tmp ? max + 1 : sizeof tmp, (const uint8_t *)text, strlen(text));
    size_t len = strlen(tmp);
    memcpy(buf + *n, tmp, len + 1);
    *n += len + 1;
}

size_t media_track_info(uint8_t *buf, size_t cap)
{
    if (cap < 64) return 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    const src_t *b = best_source(NULL);
    uint32_t seq = b ? b->seq : 0;
    size_t n = 0;
    buf[n++] = (uint8_t)seq;
    buf[n++] = (uint8_t)(seq >> 8);
    buf[n++] = (uint8_t)(seq >> 16);
    buf[n++] = (uint8_t)(seq >> 24);
    buf[n++] = b && b->playing;
    size_t room = cap - n - 4;   // four terminating zeros
    size_t t = room / 2, a = room / 4, al = room / 8;
    put_field(buf, &n, b ? b->text[MF_TITLE] : "", t);
    put_field(buf, &n, b ? b->text[MF_ARTIST] : "", a);
    put_field(buf, &n, b ? b->text[MF_ALBUM] : "", al);
    put_field(buf, &n, b ? b->text[MF_APP] : "", room - t - a - al);
    xSemaphoreGive(s_lock);
    return n;
}
