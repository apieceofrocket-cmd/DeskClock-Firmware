// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

#pragma once
// The "show" that goes with upbeat music, shared by the face (face.c: special moves) and the
// screen (ui.c: background effects), so both change together.
//
// A track is cut into sections of 4 bars (16 beats). Every section picks its own pair of
// background effects from a pool, so the screen keeps changing. Around the first beat of each
// new section (the "drop") the face does a special move: it starts 3 beats before the downbeat,
// hits its climax exactly on it, and settles over the 2 beats after.
// Calm music (ballad, classical, jazz, video) gets none of this; genre unknown gets a fainter show.

#include <stdint.h>
#include <math.h>
#include "media.h"

enum {  // special moves of the face
    SP_NONE,
    SP_LAUNCH,   // crouch, jump out of the top of its row, fall back on the downbeat, "띠용띠용"
    SP_ZOOM,     // zooms in a step on each beat, snaps far out on the downbeat, springs back
    SP_BOUNCES,  // a ball bouncing to rest: hops getting smaller, then quick little bounces
    SP_PEEK,     // whooshes off to one side, comes back in from the other on the downbeat
    SP_QUAKE,    // shudders harder and harder, then a big zoom punch on the downbeat
    SP_COUNT
};

enum {  // background effects
    BG_RINGS,    // a ring spreading from the face on each beat
    BG_SPARKS,   // a burst of sparks on each bar
    BG_CONFETTI, // confetti falling, faster on the beat
    BG_RAYS,     // rays turning round the face, longer on the beat
    BG_SQUARES,  // a square outline spreading on each beat, turned on every other beat
    BG_STARS,    // stars popping up here and there on each beat
    BG_BEAMS,    // two spotlight beams sweeping from side to side, beat by beat
    BG_EQ,       // bars along the bottom of the face row, jumping on each beat
    BG_NOTES,    // notes floating up beside the face
    BG_HEARTS,   // little hearts floating up, swelling on the beat
    BG_FRAME,    // the frame of the screen flashes on each beat
    BG_COUNT
};

#define FX_SECTION 16      // beats per section
#define FX_LEAD    3.0f    // a special move starts this many beats before the section's downbeat
#define FX_SPECIAL 5.0f    // and lasts this long

static inline uint32_t fx_hash(uint32_t x)
{
    x ^= x >> 16;
    x *= 0x7feb352dU;
    x ^= x >> 15;
    x *= 0x846ca68bU;
    x ^= x >> 16;
    return x;
}

// 2 = full show (pop, rock, EDM), 1 = light (hip-hop, genre unknown), 0 = none
static inline int fx_level(int style)
{
    switch (style) {
    case STYLE_POP: case STYLE_ROCK: case STYLE_EDM: return 2;
    case STYLE_HIPHOP: case STYLE_GROOVE: return 1;
    default: return 0;
    }
}

// The special move at this beat, and how far into it (u: 0 .. FX_SPECIAL beats; the downbeat is
// at u = FX_LEAD). Pop, rock, EDM and genre unknown: before every section; hip-hop: every other
// section, gentle moves only. Never during the first section of a track.
// (Genre unknown is most music from an iPhone without the app, so it gets a move every section too.)
static inline int fx_special(float beat, uint32_t seq, int style, float *u)
{
    // Each track goes round the moves of its style in its own order, so none comes twice in a row.
    static const uint8_t POP[] = {SP_LAUNCH, SP_ZOOM, SP_BOUNCES, SP_PEEK};
    static const uint8_t FULL[] = {SP_LAUNCH, SP_ZOOM, SP_BOUNCES, SP_PEEK, SP_QUAKE};
    static const uint8_t LIGHT[] = {SP_BOUNCES, SP_ZOOM};
    static const uint8_t GROOVE[] = {SP_BOUNCES, SP_ZOOM, SP_LAUNCH};
    const uint8_t *pool;
    uint32_t n;
    int every = 1;                        // a move every this many sections
    switch (style) {
    case STYLE_POP: pool = POP; n = sizeof POP; break;
    case STYLE_ROCK: case STYLE_EDM: pool = FULL; n = sizeof FULL; break;
    case STYLE_HIPHOP: pool = LIGHT; n = sizeof LIGHT; every = 2; break;
    case STYLE_GROOVE: pool = GROOVE; n = sizeof GROOVE; break;
    default: return SP_NONE;              // calm music
    }
    int sec = (int)floorf((beat + FX_LEAD) / FX_SECTION);   // the section whose downbeat is next
    float q = beat + FX_LEAD - sec * FX_SECTION;
    if (sec < 1 || q >= FX_SPECIAL || sec % every) return SP_NONE;
    *u = q;
    uint32_t h = fx_hash(seq * 2654435761u + 12345u);
    uint32_t step = n == 4 ? ((h >> 8) & 1 ? 1 : 3) : 1 + (h >> 8) % (n - 1);   // coprime with n
    uint32_t i = (h + (uint32_t)(sec / every) * step) % n;
    return pool[i];
}

// The background effects of the section at this beat: up to two, from the style's pool.
static inline int fx_backgrounds(float beat, uint32_t seq, int style, int out[2])
{
    static const uint8_t POP[] = {BG_RINGS, BG_SPARKS, BG_CONFETTI, BG_STARS, BG_NOTES, BG_HEARTS, BG_SQUARES, BG_RAYS};
    static const uint8_t ROCK[] = {BG_RINGS, BG_SPARKS, BG_RAYS, BG_BEAMS, BG_EQ, BG_SQUARES, BG_STARS};
    static const uint8_t EDM[] = {BG_RAYS, BG_SQUARES, BG_BEAMS, BG_EQ, BG_RINGS, BG_CONFETTI, BG_STARS};
    static const uint8_t LIGHT[] = {BG_RINGS, BG_EQ, BG_STARS, BG_BEAMS};
    static const uint8_t GROOVE[] = {BG_RINGS, BG_STARS, BG_NOTES, BG_EQ, BG_SPARKS, BG_HEARTS};
    const uint8_t *pool;
    int n;
    switch (style) {
    case STYLE_POP: pool = POP; n = sizeof POP; break;
    case STYLE_ROCK: pool = ROCK; n = sizeof ROCK; break;
    case STYLE_EDM: pool = EDM; n = sizeof EDM; break;
    case STYLE_HIPHOP: pool = LIGHT; n = sizeof LIGHT; break;
    case STYLE_GROOVE: pool = GROOVE; n = sizeof GROOVE; break;   // genre unknown: one, drawn faint (ui.c)
    default: return 0;   // calm: no background show
    }
    int sec = (int)floorf(beat / FX_SECTION);
    uint32_t h = fx_hash(seq * 40503u + (uint32_t)sec * 7919u + 1);
    out[0] = pool[h % n];
    if (style == STYLE_HIPHOP || style == STYLE_GROOVE) return 1;
    int b = pool[(h / n) % n];
    if (b == out[0]) b = pool[(h % n + 1 + (h >> 20) % (n - 1)) % n];
    out[1] = b;
    if (style == STYLE_EDM && (sec & 1)) out[1] = BG_FRAME;   // not in any pool: EDM flashes it every other section
    return 2;
}
