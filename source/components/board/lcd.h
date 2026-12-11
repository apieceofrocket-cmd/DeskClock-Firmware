// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

#pragma once
#include <stdint.h>

#define RGB565(r, g, b) ((uint16_t)((((r) & 0xF8) << 8) | (((g) & 0xFC) << 3) | ((b) >> 3)))

void lcd_init(void);

// All drawing calls must be made between lcd_lock() and lcd_unlock().
void lcd_lock(void);
void lcd_unlock(void);

// px: w*h pixels, RGB565 big-endian (byte-swapped), in DMA-capable memory. Returns when sent.
void lcd_blit(int x, int y, int w, int h, const uint16_t *px);

// color: normal RGB565 value from RGB565()
void lcd_fill(int x, int y, int w, int h, uint16_t color);

void lcd_set_brightness(int percent);
