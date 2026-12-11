// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

#pragma once
#include <stdbool.h>

// Draws the screen at about 20 fps: the face on top, the clock or what is playing below.
// Never returns. If the font pack is missing (font_ok false) the screen turns red.
void ui_run(bool font_ok);
