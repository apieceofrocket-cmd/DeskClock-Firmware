# SPDX-License-Identifier: GPL-3.0-only
# DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
# Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
# this attribution must be kept unchanged in every copy and modified version.

"""Mirror of main/beatfx.h (the show of upbeat music), for the previews."""
import math

SP_NONE, SP_LAUNCH, SP_ZOOM, SP_BOUNCES, SP_PEEK, SP_QUAKE = range(6)
(BG_RINGS, BG_SPARKS, BG_CONFETTI, BG_RAYS, BG_SQUARES, BG_STARS, BG_BEAMS, BG_EQ, BG_NOTES, BG_HEARTS,
 BG_FRAME) = range(11)
FX_SECTION, FX_LEAD, FX_SPECIAL = 16, 3.0, 5.0
STYLE_POP, STYLE_ROCK, STYLE_HIPHOP, STYLE_EDM, STYLE_BALLAD, STYLE_JAZZ, STYLE_CLASSICAL, STYLE_GROOVE = range(8)
M = 0xFFFFFFFF


def fx_hash(x):
    x &= M
    x ^= x >> 16
    x = (x * 0x7FEB352D) & M
    x ^= x >> 15
    x = (x * 0x846CA68B) & M
    x ^= x >> 16
    return x


def fx_level(style):
    return 2 if style in (STYLE_POP, STYLE_ROCK, STYLE_EDM) else 1 if style in (STYLE_HIPHOP, STYLE_GROOVE) else 0


def fx_special(beat, seq, style):
    """(move, u) or (SP_NONE, 0). Genre unknown (groove) gets a move every section, hip-hop every other."""
    pools = {
        STYLE_POP: [SP_LAUNCH, SP_ZOOM, SP_BOUNCES, SP_PEEK],
        STYLE_ROCK: [SP_LAUNCH, SP_ZOOM, SP_BOUNCES, SP_PEEK, SP_QUAKE],
        STYLE_EDM: [SP_LAUNCH, SP_ZOOM, SP_BOUNCES, SP_PEEK, SP_QUAKE],
        STYLE_HIPHOP: [SP_BOUNCES, SP_ZOOM],
        STYLE_GROOVE: [SP_BOUNCES, SP_ZOOM, SP_LAUNCH],
    }
    pool = pools.get(style)
    if not pool:
        return SP_NONE, 0.0
    every = 2 if style == STYLE_HIPHOP else 1
    sec = math.floor((beat + FX_LEAD) / FX_SECTION)
    q = beat + FX_LEAD - sec * FX_SECTION
    if sec < 1 or q >= FX_SPECIAL or sec % every:
        return SP_NONE, 0.0
    n = len(pool)
    h = fx_hash(seq * 2654435761 + 12345)
    step = (1 if (h >> 8) & 1 else 3) if n == 4 else 1 + (h >> 8) % (n - 1)
    i = (h + (sec // every) * step) % n
    return pool[i], q


POOLS = {
    STYLE_POP: [BG_RINGS, BG_SPARKS, BG_CONFETTI, BG_STARS, BG_NOTES, BG_HEARTS, BG_SQUARES, BG_RAYS],
    STYLE_ROCK: [BG_RINGS, BG_SPARKS, BG_RAYS, BG_BEAMS, BG_EQ, BG_SQUARES, BG_STARS],
    STYLE_EDM: [BG_RAYS, BG_SQUARES, BG_BEAMS, BG_EQ, BG_RINGS, BG_CONFETTI, BG_STARS],
    STYLE_HIPHOP: [BG_RINGS, BG_EQ, BG_STARS, BG_BEAMS],
    STYLE_GROOVE: [BG_RINGS, BG_STARS, BG_NOTES, BG_EQ, BG_SPARKS, BG_HEARTS],   # drawn faint (ui.c)
}


def fx_backgrounds(beat, seq, style):
    pool = POOLS.get(style)
    if not pool:
        return []
    n = len(pool)
    sec = math.floor(beat / FX_SECTION)
    h = fx_hash(seq * 40503 + sec * 7919 + 1)
    a = pool[h % n]
    if style in (STYLE_HIPHOP, STYLE_GROOVE):
        return [a]
    b = pool[(h // n) % n]
    if b == a:
        b = pool[(h % n + 1 + (h >> 20) % (n - 1)) % n]
    if style == STYLE_EDM and sec & 1:   # BG_FRAME is in no pool: EDM flashes it every other section
        b = BG_FRAME
    return [a, b]
