// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

#pragma once
// What the phone app sets: screen layout, face choices, clock options, notifications, lyrics,
// decorations, D-day and memo (kept in flash), and the latest weather (kept in RAM). Written from
// the Bluetooth task, read by the screen.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Widgets. Each one is placed in its own box (x, y, w, h) by the phone app and adapts to the
// size it gets (full, compact or one-line forms).
enum {
    W_NONE, W_FACE, W_CLOCK, W_MEDIA, W_WEATHER,
    W_LYRICS,       // the line being sung (and the next one)
    W_NOTIFY,       // the latest message notification
    W_ANALOG,       // analog clock with hands
    W_DDAY,         // days until / since a date
    W_MEMO,         // a short text from the app
    W_CALENDAR,     // this month (tall) or this week (short)
    W_EQ,           // decorative bars that bounce to the beat
    W_COUNT
};
#define MAX_BOXES 6

// Two screens: the normal one, and the one shown while music plays (and a little after it pauses)
enum { LAYOUT_NORMAL, LAYOUT_MUSIC, LAYOUTS };
typedef struct {
    uint8_t n;
    struct { uint8_t widget, x, y, w, h; } box[MAX_BOXES];   // on the 240 x 240 screen, no overlaps
} layout_t;

// Background decorations (drawn behind everything)
enum { DECO_NONE, DECO_STARS, DECO_SNOW, DECO_BUBBLES, DECO_PETALS, DECO_WEATHER, DECO_COUNT };

// Messenger apps a notification can come from (also the app protocol's ids, see ble.c NOTIFY)
enum {
    APP_SMS, APP_KAKAO, APP_MESSENGER, APP_INSTAGRAM, APP_DISCORD, APP_TELEGRAM, APP_LINE,
    APP_WHATSAPP, APP_FACEBOOK, APP_X, APP_SLACK, APP_PHONE, APP_MAIL, APP_OTHER, APP_COUNT
};

#define STYLES 9            // media.h STYLE_COUNT
#define DANCE_AUTO 0        // dance_map: the style's own dance
#define DANCE_COUNT 16      // dance ids 0 .. 15 (see face.c dance_motion)
#define DDAY_LABEL_MAX 32
#define MEMO_MAX 100

typedef struct {
    uint8_t face_fixed;      // FACE_RANDOM (255) or an idle expression to keep
    uint32_t face_enabled;   // idle expressions the random pick may use (bit i = expression i)
    bool dance;              // the face dances while music plays
    bool cheer;              // ... and cheers when a track starts
    bool clock_24h;
    bool seconds;
    bool ampm_en;            // 12 h clock: "AM / PM" (else "오전 / 오후")
    bool korean;             // the screen's own texts in Korean (else English, the default)
    uint8_t brightness;      // backlight, 5..100 %
    layout_t layout[LAYOUTS];

    bool notify_on;          // show message notifications
    bool notify_body;        // ... with the message text (else only app and sender)
    bool notify_react;       // the face reacts to a new notification
    uint8_t notify_secs;     // how long the pop-up stays, 3..60 s
    uint16_t notify_apps;    // bit APP_*: apps whose notifications are shown
    bool lyrics_on;          // show lyrics the app sends (in the music view and the lyrics row)
    uint8_t deco;            // DECO_*
    bool deco_beat;          // decorations pulse on the beat
    bool beat_fx;            // upbeat music: effects burst over the screen on the beat
    uint8_t dance_map[STYLES];   // per style of music: DANCE_AUTO or a dance id
    uint16_t dday_year;      // 0: no D-day
    uint8_t dday_month, dday_day;
    char dday_label[DDAY_LABEL_MAX];
    char memo[MEMO_MAX + 1];
} settings_t;

// Weather conditions (also the app protocol's codes)
enum { WX_CLEAR, WX_PARTLY, WX_CLOUDY, WX_FOG, WX_RAIN, WX_SNOW, WX_THUNDER, WX_COUNT };

typedef struct {
    bool valid;
    int16_t temp10, hi10, lo10;   // tenths of a degree, in the unit below
    uint8_t cond;                 // WX_*
    uint8_t humidity;             // %
    bool fahrenheit, night;
    char place[48];
    int64_t at_us;                // esp_timer time it arrived
} weather_t;

void settings_init(void);         // after nvs_flash_init()
void settings_get(settings_t *out);
uint32_t settings_version(void);  // changes on every settings_set_blob()
// Quick check for the Bluetooth task (no copy of everything)
bool settings_notify_wanted(uint8_t app, bool *body);

// App protocol (CONFIG characteristic, little endian), version 4:
//   [0] 4  [1] flags: bit0 dance, bit1 cheer, bit2 24h, bit3 seconds, bit4 Korean texts,
//              bit5 AM/PM in English, bit6 notifications, bit7 lyrics
//   [2] fixed face (255 = random)  [3] brightness %  [4..7] u32 enabled faces
//   [8] bit0 notification text, bit1 face reacts, bit2 decorations on the beat, bit3 beat effects OFF
//   [9] pop-up seconds  [10] decoration (DECO_*)  [11..12] u16 apps (bit APP_*)
//   [13..21] dance per style of music (0 = its own)  [22..23] u16 D-day year  [24] month  [25] day
//   [26] normal screen: widget count (1..6)  [27..56] boxes: widget, x, y, w, h (pixels)
//   [57] music screen: widget count  [58..87] boxes  [88..95] 0
//   [96..] D-day label, 0, memo, 0 (UTF-8)
#define SETTINGS_BLOB_LEN 96
#define SETTINGS_BLOB_MAX (SETTINGS_BLOB_LEN + DDAY_LABEL_MAX + MEMO_MAX + 2)
size_t settings_to_blob(uint8_t *buf);                    // buf: SETTINGS_BLOB_MAX bytes
bool settings_set_blob(const uint8_t *buf, size_t len);   // false: invalid, nothing changed

// WEATHER characteristic: [i16 temp x10][i16 high x10][i16 low x10][u8 condition][u8 humidity]
//   [u8 flags: bit0 Fahrenheit, bit1 night][UTF-8 place name...]
bool weather_set_blob(const uint8_t *buf, size_t len);
void weather_get(weather_t *out);
