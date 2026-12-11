// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

#pragma once
// Animated robot face. Idle: it changes expression now and then (or keeps one the user chose).
// When a track starts playing it cheers for a moment, then dances to the beat in a way that
// depends on the music's style (media.h STYLE_*), or watches along for a video.
// The face is designed for a 240 x FACE_DESIGN_H panel; face_place() moves and scales it to the
// box the layout gives it.

#include <stdbool.h>
#include <stdint.h>

#define FACE_DESIGN_H  132
#define FACE_IDLE_COUNT 15      // idle expressions, numbered as in the app (see face.c EXPR)
#define FACE_RANDOM    255

#define FACE_STYLES 9           // media.h STYLE_COUNT

typedef struct {
    uint8_t fixed;      // an idle expression to keep showing, or FACE_RANDOM
    uint32_t enabled;   // FACE_RANDOM: bit i = idle expression i may be picked
    bool dance;         // dance while music plays
    bool cheer;         // cheer when a track starts
    bool react;         // look curious, then pleased, when a notification comes in
    uint8_t dance_map[FACE_STYLES];   // per style: 0 = its own dance, else a dance id (face.c)
} face_prefs_t;

typedef struct {
    bool playing;
    uint8_t style;      // STYLE_*
    float beat;         // beats since the track's first beat (fractional part = phase)
    float bpm;          // tempo (0 = unknown): faster music moves a little more
    uint32_t seq;       // changes when a track starts playing: the face cheers
} face_music_t;

void face_set_prefs(const face_prefs_t *p);

// The box the face occupies (w or h = 0: no face on screen). The face is drawn only inside it.
void face_place(int x0, int y0, int w, int h);

// Advances the animation to time t (seconds) and prepares the shapes of this frame.
// hour: local hour (0-23) for the night-time mood, or -1 if the time is not known yet.
// music: NULL or not playing = idle. notify_seq: changes when a notification comes in (0 = none).
void face_step(double t, int hour, const face_music_t *music, uint32_t notify_seq);

// Draws the face into a band of the screen (rows y0 .. y0+band_h-1, LCD_W wide, RGB565).
void face_render(uint16_t *band, int y0, int band_h);
