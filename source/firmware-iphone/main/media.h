// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

#pragma once
// What is playing, merged from every connected device.
//
// Up to MEDIA_SOURCES devices are connected at once (ble.c), each one a "source":
//   - an iPhone, through Apple Media Service (no app needed)
//   - a PC or an Android phone (Galaxy), through the clock's own GATT service and a small app
// When several play at once, the one that most recently started playing is shown.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define MEDIA_SOURCES 2

// Kinds of device, also a bitmask in media_t.devices
enum { DEV_IPHONE = 1, DEV_PHONE = 2, DEV_PC = 4 };

// How the face moves to what is playing (face.c). Internal only: never sent over the air.
enum {
    STYLE_POP, STYLE_ROCK, STYLE_HIPHOP, STYLE_EDM, STYLE_BALLAD, STYLE_JAZZ, STYLE_CLASSICAL,
    STYLE_GROOVE,                // genre unknown: a gentle nod to the beat
    STYLE_VIDEO,                 // a video app: the face watches instead of dancing
    STYLE_COUNT
};

// Text fields a source can set (also the field ids of the app protocol, see README)
enum { MF_APP, MF_TITLE, MF_ARTIST, MF_ALBUM, MF_GENRE, MF_COUNT };

typedef struct {
    uint8_t devices;        // DEV_* bits of the devices connected right now
    bool has_track;         // false: nothing to show
    char app[48];           // e.g. "Music", "Spotify", "YouTube"
    char title[192];
    char artist[160];
    bool playing;
    float rate;             // playback speed, 1.0 = normal
    float elapsed;          // seconds, as of elapsed_us
    int64_t elapsed_us;     // esp_timer time of the last playback update
    float duration;         // seconds, 0 if unknown
    uint8_t style;          // STYLE_*
    float bpm;              // tempo the face dances to
    float first_beat;       // s into the track where the beat grid starts
    uint32_t seq;           // changes every time a track starts playing
    int64_t last_play_us;   // esp_timer time this track was last seen playing
    bool live;              // an app is sending live beats (it listens to the music)
    float live_beat;        // live: the running beat count right now
} media_t;

void media_init(void);
void media_get(media_t *out);

// ---- for ble.c: one source per connection slot (0 .. MEDIA_SOURCES-1)
void media_open(int src, uint8_t dev);       // device identified: counts as connected
void media_close(int src);                   // disconnected: forget its track
void media_set_text(int src, int field, const uint8_t *utf8, size_t len);
// Seconds. duration < 0: leave it as it is (0 = unknown).
void media_set_playback(int src, bool playing, float rate, float elapsed, float duration);
void media_set_duration(int src, float duration);
// Optional extras an app can send: video flag, tempo (0 = unknown), first beat (s)
void media_set_extras(int src, bool video, float bpm, float first_beat);

// ---- from the phone app, whichever device plays
// Genre / tempo the app looked up for the track media_track_info() called seq
// (genre "" or bpm 0: unknown).
void media_hint(uint32_t seq, const char *genre, float bpm);
// A beat the app just heard (microphone), at this tempo: the face dances on the real beat.
void media_beat(float bpm);

// The shown track for the app: [u32 seq][u8 playing][title\0 artist\0 album\0 app\0], fits cap.
size_t media_track_info(uint8_t *buf, size_t cap);
// Changes whenever media_track_info() would say something new.
uint32_t media_track_version(void);
