// SPDX-License-Identifier: GPL-3.0-only
// DeskClock by apieceofrocket - https://github.com/apieceofrocket-cmd/DeskClock-Firmware
// Copyright (C) 2026 apieceofrocket. GPL-3.0 with additional terms (NOTICE.md):
// this attribution must be kept unchanged in every copy and modified version.

#pragma once
#include <stdbool.h>

// Starts Bluetooth LE: advertises as "DeskClock" for iPhones (AMS/CTS, no app) and for the
// PC / Android apps (the clock's own service). Feeds media.h. Call after nvs_flash_init()
// and media_init().
void ble_start(void);

// True once a phone or PC has set the clock (stays true after it disconnects: the clock keeps time).
bool ble_time_synced(void);
