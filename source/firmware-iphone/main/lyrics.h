// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

#pragma once
// Time-synced lyrics of the track on screen. The clock cannot look lyrics up itself (no internet):
// the phone app finds them (LRCLIB) when the track changes and writes them line by line to the
// LYRICS characteristic (ble.c). The screen picks the line for the playback position.
//
// LYRICS writes: [0][title UTF-8]        begin lyrics for this title (the old ones are dropped)
//                [1][u32 ms][text UTF-8] one line, starting ms into the track, in order
//                [2]                     all lines sent
//                [3][title UTF-8]        this title has no synced lyrics

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

void lyrics_init(void);
bool lyrics_write(const uint8_t *buf, size_t len);   // false: malformed

// The lines around pos (s) of the track called title. Returns false when there are no lyrics for
// it. cur / next get "" before the first line or after the last one.
bool lyrics_at(const char *title, float pos, char *cur, size_t cur_cap, char *next, size_t next_cap);
