// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

#pragma once
#include <stdbool.h>
#include <stdint.h>

// Font ids, in the order tools/make_font.py writes them
enum { FONT_SMALL = 0, FONT_TITLE = 1, FONT_TIME = 2, FONT_SEC = 3, FONT_MID = 4, FONT_COUNT };

typedef struct {
    uint8_t w, h;           // bitmap size
    int8_t x, y;            // bitmap offset from the pen position / line top
    uint8_t adv;            // pen advance
    uint8_t bpp;            // bits per pixel (2 or 4)
    const uint8_t *bits;    // valid until the next font_glyph() call
} glyph_t;

// Opens the "font" flash partition. Returns false if it is missing or not a font pack.
bool font_init(void);

int font_line_h(int font);

// Looks up a code point. Returns false if the font has no such glyph.
bool font_glyph(int font, uint32_t cp, glyph_t *g);
